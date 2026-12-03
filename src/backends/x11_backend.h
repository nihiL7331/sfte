#pragma once
#if SFTE_X11

#include "src/mux.h"
#include "src/types.h"
#include <stdbool.h>
#include <unistd.h>
#include <xcb/xcb.h>

struct sfte_x11_app {
    sfte_ctx *ctx;
    xcb_connection_t *conn;
    xcb_atom_t wm_protocols;
    xcb_atom_t wm_delete_window;

    int32_t width, height;

    uint32_t win_id;
    sfte_posix_pty ptys[SFTE_MUX_MAX_WINDOWS];
};

/*
    Returns the currently active shells file descriptor and process ID.
*/
static inline void _sfte_x11_get_pty(sfte_x11_app *app, int32_t **out_fd, pid_t **out_pid) {
    sfte_ctx *ctx = app->ctx;
    sfte_mux *mux = &ctx->mux;
    sfte_posix_pty *pty = &app->ptys[mux->active_idx];
    if (out_fd) *out_fd = &pty->fd;
    if (out_pid) *out_pid = &pty->pid;
}

/*
    Callback triggered by the emulator core to send bytes back to the shell (PTY).
*/
static inline void _sfte_x11_write_cb(void *user_data, const char *data, size_t len) {
    sfte_x11_app *app = (sfte_x11_app *)user_data;
    int32_t *fd;
    _sfte_x11_get_pty(app, &fd, NULL);
    if (*fd >= 0) (void)write(*fd, data, len);
}

static inline void _sfte_x11_pty_spawn(sfte_x11_app *app) {
    sfte_ctx *ctx = app->ctx;
#if SFTE_MUX
    sfte_mux *mux = &ctx->mux;
#endif  // SFTE_MUX
    const sfte_config *cfg = &ctx->cfg;

    sfte_term *new_term = sfte_term_spawn(ctx);
    if (!new_term) return;  // Mux is full

    sfte_get_ideal_size(ctx, cfg->window.init_cols, cfg->window.init_rows, &app->width,
                        &app->height);

#if SFTE_MUX
    int8_t idx = sfte_term_get_idx(ctx, new_term);
    uint8_t prev_idx = mux->active_idx;
    _SFTE_MUX_SWITCH_FOCUS(ctx, prev_idx, idx);
#endif  // SFTE_MUX

    int32_t *fd;
    pid_t *pid;
    _sfte_x11_get_pty(app, &fd, &pid);

    const sfte_viewport_state *vp = &new_term->viewport;
    *pid = sfte_posix_pty_spawn(ctx, fd, vp->cols, vp->rows, app->width, app->height);

    if (*pid == -1) {
        sfte_term_close(ctx, new_term);
#if SFTE_MUX
        mux->active_idx = prev_idx;
#endif  // SFTE_MUX
        return;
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

static inline uint8_t _sfte_x11_load(sfte_x11_app *app) {
    if (app == NULL) return 0;

    int screen_num;
    app->conn = xcb_connect(NULL, &screen_num);
    if (xcb_connection_has_error(app->conn)) return 0;

    xcb_screen_iterator_t screens = xcb_setup_roots_iterator(xcb_get_setup(app->conn));
    for (int i = 0; i < screen_num && screens.rem > 0; ++i) xcb_screen_next(&screens);

    if (screens.rem == 0) return 0;

    xcb_screen_t *screen = screens.data;

    app->win_id = xcb_generate_id(app->conn);
    if (app->win_id == UINT32_MAX) return 0;

    const uint32_t mask = XCB_CW_BACK_PIXEL | XCB_CW_EVENT_MASK;
    const uint32_t vals[] = {
        screen->black_pixel,
        XCB_EVENT_MASK_EXPOSURE | XCB_EVENT_MASK_STRUCTURE_NOTIFY,
    };

    xcb_void_cookie_t cookie = xcb_create_window_checked(
        app->conn, XCB_COPY_FROM_PARENT, app->win_id, screen->root, 0, 0, (uint16_t)app->width,
        (uint16_t)app->height, 0, XCB_WINDOW_CLASS_INPUT_OUTPUT, screen->root_visual, mask, vals);

    xcb_generic_error_t *err = xcb_request_check(app->conn, cookie);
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
    if (app->conn) xcb_disconnect(app->conn);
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

    for (uint8_t i = 0; i < SFTE_MUX_MAX_WINDOWS; ++i) {
        sfte_posix_pty *pty = &app->ptys[i];

        pty->fd = -1;
        pty->pid = -1;
    }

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

int sfte_x11_run(sfte_x11_app *app) {
    if (!app) return EXIT_FAILURE;

    int status = EXIT_FAILURE;
    xcb_generic_event_t *event;

    while ((event = xcb_wait_for_event(app->conn))) {
        uint8_t closing = 0;
        switch (event->response_type & 0x7f) {  // high bit marks events sent by other client
        case XCB_CLIENT_MESSAGE: {
            const xcb_client_message_event_t *message = (const xcb_client_message_event_t *)event;
            closing = message->window == app->win_id && message->type == app->wm_protocols &&
                      message->format == 32 && message->data.data32[0] == app->wm_delete_window;
            break;
        }
        case XCB_DESTROY_NOTIFY: {
            const xcb_destroy_notify_event_t *destroy = (const xcb_destroy_notify_event_t *)event;
            closing = destroy->window == app->win_id;
            break;
        }
        }
        free(event);
        if (closing) {
            status = EXIT_SUCCESS;
            break;
        }
    }

    _sfte_x11_free(app);
    return status;
}

#endif  // SFTE_X11
