#pragma once
#if SFTE_X11

#include "src/mux.h"
#include "src/types.h"
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#include <xcb/xcb.h>
#include <xcb/xkb.h>
#include <xkbcommon/xkbcommon-x11.h>

struct sfte_x11_app {
    sfte_ctx *ctx;
    xcb_connection_t *conn;
    xcb_atom_t wm_protocols;
    xcb_atom_t wm_delete_window;
    struct xkb_context *xkb_context;
    struct xkb_state *xkb_state;
    int32_t xkb_device_id;
    uint8_t xkb_event;

    int32_t width, height;
    uint32_t *pxs;
    xcb_gcontext_t gc;
    uint32_t max_up_bytes;
    uint8_t depth;
    uint8_t needs_render;
    uint8_t needs_upload;

    uint32_t win_id;
    sfte_posix_pty pty;
};

static inline void _sfte_x11_write_cb(void *user_data, const char *data, size_t len) {
    sfte_x11_app *app = user_data;
    if (app->pty.fd >= 0) (void)write(app->pty.fd, data, len);
}

static void _sfte_x11_close_pty(sfte_posix_pty *pty) {
    if (pty->fd >= 0) close(pty->fd);
    if (pty->pid <= 0) return;

    // closing the master sends SIGHUP
    // give shell time to exit before forcing it
    pid_t res = 0;
    for (unsigned int att = 0; att < 10 && res == 0; ++att) {
        res = TEMP_FAILURE_RETRY(waitpid(pty->pid, NULL, WNOHANG));
        if (res == 0) poll(NULL, 0, 10);
    }

    if (res == 0) {
        kill(pty->pid, SIGKILL);
        res = TEMP_FAILURE_RETRY(waitpid(pty->pid, NULL, 0));
    }
}

static xcb_atom_t _sfte_x11_intern_atom(xcb_connection_t *conn, const char *name) {
    xcb_intern_atom_cookie_t cookie = xcb_intern_atom(conn, 0, (uint16_t)strlen(name), name);
    xcb_intern_atom_reply_t *reply = xcb_intern_atom_reply(conn, cookie, NULL);
    if (!reply) return XCB_ATOM_NONE;

    xcb_atom_t atom = reply->atom;
    free(reply);
    return atom;
}

static uint8_t _sfte_x11_check_format(const xcb_setup_t *setup, const xcb_screen_t *screen) {
    const uint32_t one = 1;
    uint8_t byte_order = *(const uint8_t *)&one ? XCB_IMAGE_ORDER_LSB_FIRST
                                                : XCB_IMAGE_ORDER_MSB_FIRST;

    if (screen->root_depth != 24 || setup->image_byte_order != byte_order) return 0;

    xcb_format_iterator_t formats = xcb_setup_pixmap_formats_iterator(setup);
    for (; formats.rem; xcb_format_next(&formats)) {
        if (formats.data->depth == screen->root_depth) break;
    }

    if (!formats.rem || formats.data->bits_per_pixel != 32 || formats.data->scanline_pad != 32)
        return 0;

    xcb_depth_iterator_t depths = xcb_screen_allowed_depths_iterator(screen);
    for (; depths.rem; xcb_depth_next(&depths)) {
        if (depths.data->depth != screen->root_depth) continue;

        xcb_visualtype_iterator_t visuals = xcb_depth_visuals_iterator(depths.data);

        for (; visuals.rem; xcb_visualtype_next(&visuals)) {
            const xcb_visualtype_t *visual = visuals.data;

            if (visual->visual_id == screen->root_visual)
                return visual->_class == XCB_VISUAL_CLASS_TRUE_COLOR &&
                       visual->red_mask == 0xff0000 && visual->green_mask == 0x00ff00 &&
                       visual->blue_mask == 0x0000ff;
        }
    }

    return 0;
}

static uint8_t _sfte_x11_resize(sfte_x11_app *app, int32_t wid, int32_t hei) {
    // PutImage uses signed coords for start of each upload
    if (wid <= 0 || wid > INT16_MAX || hei <= 0 || hei > INT16_MAX ||
        (uint32_t)wid * sizeof(*app->pxs) > app->max_up_bytes)
        return 0;
    if (app->pxs && wid == app->width && hei == app->height) return 1;

    uint32_t *pxs = SFTE_CALLOC((size_t)wid * hei, sizeof(*pxs));
    if (!pxs) return 0;

    SFTE_FREE(app->pxs);
    app->pxs = pxs;
    app->width = wid;
    app->height = hei;

    sfte_resize(app->ctx, wid, hei);

    sfte_term *term = sfte_term_get_active(app->ctx);
    sfte_posix_pty_resize(term, app->pty.fd, (uint16_t)wid, (uint16_t)hei);

    app->needs_render = 1;
    app->needs_upload = 1;

    return 1;
}

static uint8_t _sfte_x11_present(sfte_x11_app *app) {
    if (app->needs_render) {
        sfte_damage_rect dmg = {0};

        sfte_render(app->ctx, app->pxs, app->width, app->height, &dmg);
        if (dmg.w > 0 && dmg.h > 0) app->needs_upload = 1;

        app->needs_render = 0;
    }

    if (!app->needs_upload) return 1;

    uint32_t row_bytes = (uint32_t)app->width * sizeof(*app->pxs);
    int32_t rows_per_req = (int32_t)(app->max_up_bytes / row_bytes);

    for (int32_t y = 0; y < app->height; y += rows_per_req) {
        int32_t rows = app->height - y;
        if (rows > rows_per_req) rows = rows_per_req;

        xcb_put_image(app->conn, XCB_IMAGE_FORMAT_Z_PIXMAP, app->win_id, app->gc,
                      (uint16_t)app->width, (uint16_t)rows, 0, (int16_t)y, 0, app->depth,
                      row_bytes * (uint32_t)rows,
                      (const uint8_t *)(app->pxs + (size_t)y * app->width));
    }

    app->needs_upload = 0;

    return xcb_flush(app->conn) > 0;
}

static uint8_t _sfte_x11_update_keymap(sfte_x11_app *app) {
    int32_t device_id = xkb_x11_get_core_keyboard_device_id(app->conn);
    if (device_id < 0) return 0;

    if (device_id != app->xkb_device_id) {
        const uint16_t events = XCB_XKB_EVENT_TYPE_NEW_KEYBOARD_NOTIFY |
                                XCB_XKB_EVENT_TYPE_MAP_NOTIFY | XCB_XKB_EVENT_TYPE_STATE_NOTIFY;
        const uint16_t map_parts = XCB_XKB_MAP_PART_KEY_TYPES | XCB_XKB_MAP_PART_KEY_SYMS |
                                   XCB_XKB_MAP_PART_MODIFIER_MAP |
                                   XCB_XKB_MAP_PART_EXPLICIT_COMPONENTS |
                                   XCB_XKB_MAP_PART_KEY_ACTIONS | XCB_XKB_MAP_PART_VIRTUAL_MODS |
                                   XCB_XKB_MAP_PART_VIRTUAL_MOD_MAP;
        xcb_void_cookie_t cookie = xcb_xkb_select_events_checked(
            app->conn, device_id, events, 0, events, map_parts, map_parts, NULL);
        xcb_generic_error_t *err = xcb_request_check(app->conn, cookie);
        if (err) {
            free(err);
            return 0;
        }
    }

    struct xkb_keymap *keymap = xkb_x11_keymap_new_from_device(
        app->xkb_context, app->conn, device_id, XKB_KEYMAP_COMPILE_NO_FLAGS);
    if (!keymap) return 0;
    struct xkb_state *state = xkb_x11_state_new_from_device(keymap, app->conn, device_id);
    xkb_keymap_unref(keymap);
    if (!state) return 0;

    xkb_state_unref(app->xkb_state);
    app->xkb_state = state;
    app->xkb_device_id = device_id;
    return 1;
}

static uint8_t _sfte_x11_init_keyboard(sfte_x11_app *app) {
    if (!xkb_x11_setup_xkb_extension(
            app->conn, XKB_X11_MIN_MAJOR_XKB_VERSION, XKB_X11_MIN_MINOR_XKB_VERSION,
            XKB_X11_SETUP_XKB_EXTENSION_NO_FLAGS, NULL, NULL, &app->xkb_event, NULL))
        return 0;
    app->xkb_context = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    app->xkb_device_id = -1;
    return app->xkb_context && _sfte_x11_update_keymap(app);
}

static uint8_t _sfte_x11_process_xkb_event(sfte_x11_app *app, const xcb_generic_event_t *event) {
    // XKB notifs share one event code and carry subtype in second byte
    switch (((const uint8_t *)event)[1]) {
    case XCB_XKB_NEW_KEYBOARD_NOTIFY: {
        const xcb_xkb_new_keyboard_notify_event_t
            *kb = (const xcb_xkb_new_keyboard_notify_event_t *)event;

        if ((kb->deviceID == app->xkb_device_id || kb->oldDeviceID == app->xkb_device_id) &&
            (kb->changed & (XCB_XKB_NKN_DETAIL_KEYCODES | XCB_XKB_NKN_DETAIL_DEVICE_ID)))
            return _sfte_x11_update_keymap(app);
        break;
    }
    case XCB_XKB_MAP_NOTIFY: {
        const xcb_xkb_map_notify_event_t *map = (const xcb_xkb_map_notify_event_t *)event;

        if (map->deviceID == app->xkb_device_id) return _sfte_x11_update_keymap(app);
        break;
    }
    case XCB_XKB_STATE_NOTIFY: {
        const xcb_xkb_state_notify_event_t *state = (const xcb_xkb_state_notify_event_t *)event;

        if (state->deviceID == app->xkb_device_id)
            xkb_state_update_mask(app->xkb_state, state->baseMods, state->latchedMods,
                                  state->lockedMods, state->baseGroup, state->latchedGroup,
                                  state->lockedGroup);
        break;
    }
    }

    return 1;
}

static inline uint8_t _sfte_x11_load(sfte_x11_app *app) {
    if (app == NULL) return 0;

    int screen_num;
    app->conn = xcb_connect(NULL, &screen_num);
    if (xcb_connection_has_error(app->conn)) return 0;

    const xcb_setup_t *setup = xcb_get_setup(app->conn);
    xcb_screen_iterator_t screens = xcb_setup_roots_iterator(setup);
    for (int i = 0; i < screen_num && screens.rem > 0; ++i) xcb_screen_next(&screens);

    if (screens.rem == 0) return 0;

    xcb_screen_t *screen = screens.data;
    if (!_sfte_x11_check_format(setup, screen)) return 0;
    app->depth = screen->root_depth;
    // use setup limit so these requests work w/o BIG-REQUESTS
    uint32_t request_bytes = (uint32_t)setup->maximum_request_length * 4;
    if (request_bytes <= sizeof(xcb_put_image_request_t)) return 0;

    app->max_up_bytes = request_bytes - sizeof(xcb_put_image_request_t);

    if (!_sfte_x11_resize(app, app->width, app->height)) return 0;

    app->win_id = xcb_generate_id(app->conn);
    if (app->win_id == UINT32_MAX) return 0;

    const uint32_t mask = XCB_CW_BACK_PIXEL | XCB_CW_EVENT_MASK;
    const uint32_t vals[] = {
        screen->black_pixel,
        XCB_EVENT_MASK_EXPOSURE | XCB_EVENT_MASK_STRUCTURE_NOTIFY | XCB_EVENT_MASK_KEY_PRESS,
    };

    xcb_void_cookie_t cookie = xcb_create_window_checked(
        app->conn, XCB_COPY_FROM_PARENT, app->win_id, screen->root, 0, 0, (uint16_t)app->width,
        (uint16_t)app->height, 0, XCB_WINDOW_CLASS_INPUT_OUTPUT, screen->root_visual, mask, vals);

    xcb_generic_error_t *err = xcb_request_check(app->conn, cookie);
    if (err) {
        free(err);
        return 0;
    }

    app->gc = xcb_generate_id(app->conn);
    if (app->gc == UINT32_MAX) return 0;

    cookie = xcb_create_gc_checked(app->conn, app->gc, app->win_id, 0, NULL);
    err = xcb_request_check(app->conn, cookie);
    if (err) {
        free(err);
        return 0;
    }

    app->wm_protocols = _sfte_x11_intern_atom(app->conn, "WM_PROTOCOLS");
    app->wm_delete_window = _sfte_x11_intern_atom(app->conn, "WM_DELETE_WINDOW");
    if (app->wm_protocols == XCB_ATOM_NONE || app->wm_delete_window == XCB_ATOM_NONE) return 0;

    cookie = xcb_change_property_checked(app->conn, XCB_PROP_MODE_REPLACE, app->win_id,
                                         app->wm_protocols, XCB_ATOM_ATOM, 32, 1,
                                         &app->wm_delete_window);
    err = xcb_request_check(app->conn, cookie);
    if (err) {
        free(err);
        return 0;
    }

    if (!_sfte_x11_init_keyboard(app)) return 0;

    cookie = xcb_map_window_checked(app->conn, app->win_id);
    err = xcb_request_check(app->conn, cookie);
    if (err) {
        free(err);
        return 0;
    }

    if (xcb_connection_has_error(app->conn)) return 0;

    return 1;
}

static void _sfte_x11_free(sfte_x11_app *app) {
    _sfte_x11_close_pty(&app->pty);
    xkb_state_unref(app->xkb_state);
    xkb_context_unref(app->xkb_context);
    if (app->conn) xcb_disconnect(app->conn);
    SFTE_FREE(app->pxs);
    sfte_free(app->ctx);
    SFTE_FREE(app);
}

// =================================================================================================
// >>public api
// =================================================================================================

sfte_x11_app *sfte_x11_init(const sfte_config *cfg) {
    sfte_x11_app *app = (sfte_x11_app *)SFTE_CALLOC(1, sizeof(sfte_x11_app));
    if (!app) return NULL;

    app->ctx = sfte_init(_sfte_x11_write_cb, app, cfg);

    app->pty.fd = -1;
    app->pty.pid = -1;

    sfte_term *term = sfte_term_spawn(app->ctx);
    if (!term || term->viewport.cell_width <= 0 || term->viewport.cell_height <= 0) {
        _sfte_x11_free(app);
        return NULL;
    }

    const sfte_config *resolved = &app->ctx->cfg;
    sfte_get_ideal_size(app->ctx, resolved->window.init_cols, resolved->window.init_rows,
                        &app->width, &app->height);
    if (app->width <= 0 || app->width > UINT16_MAX || app->height <= 0 ||
        app->height > UINT16_MAX) {
        _sfte_x11_free(app);
        return NULL;
    }

    if (!_sfte_x11_load(app)) {
        _sfte_x11_free(app);
        return NULL;
    }

    return app;
}

sfte_ctx *sfte_x11_get_ctx(sfte_x11_app *app) {
    return app ? app->ctx : NULL;
}

static int _sfte_x11_process_events(sfte_x11_app *app) {
    xcb_generic_event_t *event;
    while ((event = xcb_poll_for_event(app->conn))) {
        int status = 0;
        uint8_t type = event->response_type & 0x7f;  // High bit marks synthetic events.
        switch (type) {
        case XCB_KEY_PRESS: {
            const xcb_key_press_event_t *key = (const xcb_key_press_event_t *)event;
            if (key->event == app->win_id) {
                sfte_xkb_process_key(app->ctx, app->xkb_state, key->detail);
                app->needs_render = 1;
            }
            break;
        }
        case XCB_CLIENT_MESSAGE: {
            const xcb_client_message_event_t *message = (const xcb_client_message_event_t *)event;
            status = message->window == app->win_id && message->type == app->wm_protocols &&
                     message->format == 32 && message->data.data32[0] == app->wm_delete_window;
            break;
        }
        case XCB_DESTROY_NOTIFY: {
            const xcb_destroy_notify_event_t *destroy = (const xcb_destroy_notify_event_t *)event;
            status = destroy->window == app->win_id;
            break;
        }
        case XCB_EXPOSE: {
            const xcb_expose_event_t *expose = (const xcb_expose_event_t *)event;
            if (expose->window == app->win_id) app->needs_upload = 1;
            break;
        }
        case XCB_CONFIGURE_NOTIFY: {
            const xcb_configure_notify_event_t *configure = (const xcb_configure_notify_event_t *)
                event;
            if (configure->window == app->win_id &&
                !_sfte_x11_resize(app, configure->width, configure->height))
                status = -1;
            break;
        }
        case 0: status = -1; break;
        default:
            if (type == app->xkb_event && !_sfte_x11_process_xkb_event(app, event)) status = -1;
            break;
        }
        free(event);
        if (status) return status;
    }
    return 0;
}

static int _sfte_x11_loop(sfte_x11_app *app, sfte_term *term) {
    struct pollfd fds[] = {
        {.fd = xcb_get_file_descriptor(app->conn), .events = POLLIN},
        {.fd = app->pty.fd, .events = POLLIN},
    };
    uint8_t buf[SFTE_TERM_PTY_BUF_SIZE];

    while (1) {
        int events = _sfte_x11_process_events(app);
        if (events > 0) return EXIT_SUCCESS;
        if (events < 0 || xcb_connection_has_error(app->conn) || !_sfte_x11_present(app))
            return EXIT_FAILURE;

        if (poll(fds, 2, sfte_get_timeout_ms(app->ctx)) < 0) {
            if (errno == EINTR) continue;
            return EXIT_FAILURE;
        }
        if (sfte_tick(app->ctx)) app->needs_render = 1;

        if (fds[0].revents & (POLLERR | POLLHUP | POLLNVAL)) return EXIT_FAILURE;

        if (fds[1].revents & POLLNVAL) return EXIT_FAILURE;
        if (!(fds[1].revents & (POLLIN | POLLHUP | POLLERR))) continue;

        // drain output on hup, linux PTY masters can report EOF as EIO
        for (unsigned int read_cnt = 0; read_cnt < SFTE_TERM_PTY_BURST_SIZE; ++read_cnt) {
            ssize_t len = read(app->pty.fd, buf, sizeof(buf));
            if (len > 0) {
                sfte_parse(app->ctx, term, buf, (size_t)len);
                app->needs_render = 1;
                continue;
            }
            if (len == 0 || errno == EIO) return EXIT_SUCCESS;
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) break;
            return EXIT_FAILURE;
        }
    }
}

int sfte_x11_run(sfte_x11_app *app) {
    if (!app) return EXIT_FAILURE;

    sfte_term *term = sfte_term_get_active(app->ctx);
    int status = EXIT_FAILURE;
    if (term->is_allocated) {
        const sfte_viewport_state *vp = &term->viewport;
        app->pty.pid = sfte_posix_pty_spawn(app->ctx, &app->pty.fd, vp->cols, vp->rows,
                                            (uint16_t)app->width, (uint16_t)app->height);
        if (app->pty.pid > 0) status = _sfte_x11_loop(app, term);
    }

    _sfte_x11_free(app);
    return status;
}

#endif  // SFTE_X11
