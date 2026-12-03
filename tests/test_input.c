#define SFTE_WAYLAND 0
#define SFTE_X11 0
#define SFTE_NO_POSIX 1
#define SFTE_IMPL

#include "core.h"
#include "src/core.h"
#include "src/parser.h"

typedef struct captured_input {
    char bytes[32];
    size_t len;
    unsigned int shortcut_calls;
} captured_input;

static void capture_input(void *user_data, const char *data, size_t len) {
    captured_input *in = user_data;
    if (in->len < sizeof(in->bytes)) {
        size_t left = sizeof(in->bytes) - in->len;
        size_t copy_len = len < left ? len : left;
        memcpy(in->bytes + in->len, data, copy_len);
    }
    in->len += len;
}

static uint8_t count_shortcut(sfte_ctx *ctx, const sfte_arg *arg) {
    (void)arg;
    captured_input *out = ctx->cb.user_data;
    ++out->shortcut_calls;
    return 1;
}

int main(void) {
    TEST_CASE("input", "Up arrow in normal cursor mode") {
        const char exp[] = "\x1b[A";
        const size_t exp_len = sizeof(exp) - 1;
        captured_input out = {0};
        sfte_ctx *ctx = sfte_init(capture_input, &out, NULL);
        sfte_term *term = sfte_term_spawn(ctx);
        TEST_ASSERT(term != NULL, "expected a terminal to spawn");
        if (term) {
            sfte_input_key(ctx, SFTE_KEY_UP, SFTE_MOD_NONE);

            TEST_ASSERT(out.len == exp_len, "expected %zu output bytes, got %zu", exp_len, out.len);
            TEST_ASSERT(!memcmp(out.bytes, exp, exp_len), "expected ESC [ A in normal cursor mode");
        }
        sfte_free(ctx);
    }
    TEST_CASE_END();

    TEST_CASE("input", "Ctrl+Up arrow") {
        const char exp[] = "\x1b[1;5A";
        const size_t exp_len = sizeof(exp) - 1;
        captured_input out = {0};
        sfte_ctx *ctx = sfte_init(capture_input, &out, NULL);
        sfte_term *term = sfte_term_spawn(ctx);
        TEST_ASSERT(term != NULL, "expected a terminal to spawn");
        if (term) {
            sfte_input_key(ctx, SFTE_KEY_UP, SFTE_MOD_CTRL);

            TEST_ASSERT(out.len == exp_len, "expected %zu output bytes, got %zu", exp_len, out.len);
            TEST_ASSERT(!memcmp(out.bytes, exp, exp_len), "expected ESC [ 1 ; 5 A for Ctrl+Up");
        }
        sfte_free(ctx);
    }
    TEST_CASE_END();

    TEST_CASE("input", "multiline paste with bracketed mode on and off") {
        const uint8_t on_mode[] = "\x1b[?2004h";
        const uint8_t off_mode[] = "\x1b[?2004l";
        const char payload[] = "one\ntwo";
        const char bracket[] = "\x1b[200~one\ntwo\x1b[201~";
        const size_t on_len = sizeof(on_mode) - 1;
        const size_t off_len = sizeof(off_mode) - 1;
        const size_t payload_len = sizeof(payload) - 1;
        const size_t bracket_len = sizeof(bracket) - 1;
        captured_input out = {0};
        sfte_ctx *ctx = sfte_init(capture_input, &out, NULL);
        sfte_term *term = sfte_term_spawn(ctx);
        TEST_ASSERT(term != NULL, "expected a terminal to spawn");
        if (term) {
            sfte_parse(ctx, term, on_mode, on_len);
            sfte_input_paste_begin(term);
            sfte_input_text(ctx, payload, payload_len);
            sfte_input_paste_end(term);

            TEST_ASSERT(out.len == bracket_len, "expected %zu bracketed paste bytes, got %zu",
                        bracket_len, out.len);
            TEST_ASSERT(!memcmp(out.bytes, bracket, bracket_len),
                        "expected the multiline payload between the paste markers");

            out = (captured_input){0};
            sfte_parse(ctx, term, off_mode, off_len);
            sfte_input_paste_begin(term);
            sfte_input_text(ctx, payload, payload_len);
            sfte_input_paste_end(term);

            TEST_ASSERT(out.len == payload_len, "expected %zu plain paste bytes, got %zu",
                        payload_len, out.len);
            TEST_ASSERT(!memcmp(out.bytes, payload, payload_len),
                        "expected only the multiline payload with bracketed paste disabled");
        }
        sfte_free(ctx);
    }
    TEST_CASE_END();

    TEST_CASE("input", "handled shortcut consumes the key") {
        const sfte_shortcut shortcuts[] = {
            {SFTE_MOD_CTRL, SFTE_KEY_UP, count_shortcut, {0}},
            {0},
        };
        captured_input out = {0};
        sfte_ctx *ctx = sfte_init(capture_input, &out, NULL);
        ctx->cfg.shortcuts.custom = shortcuts;
        sfte_term *term = sfte_term_spawn(ctx);
        TEST_ASSERT(term != NULL, "expected a terminal to spawn");
        if (term) {
            uint8_t handled = sfte_input_shortcut(ctx, SFTE_KEY_UP, SFTE_MOD_CTRL);
            TEST_ASSERT(handled == 1, "expected Ctrl+Up to be handled");
            TEST_ASSERT(out.shortcut_calls == 1, "expected the shortcut action once, got %u calls",
                        out.shortcut_calls);
            TEST_ASSERT(out.len == 0, "expected no terminal output, got %zu bytes", out.len);
        }
        sfte_free(ctx);
    }
    TEST_CASE_END();

    TEST_END();
}
