#define SFTE_WAYLAND 0
#define SFTE_X11 0
#define SFTE_NO_POSIX 1
#define SFTE_IMPL

#include "core.h"
#include "src/core.h"
#include "src/parser.h"

typedef struct captured_reply {
    uint8_t bytes[32];
    size_t len;
} captured_reply;

static void capture_reply(void *user_data, const char *data, size_t len) {
    captured_reply *reply = user_data;
    if (reply->len < sizeof(reply->bytes)) {
        size_t left = sizeof(reply->bytes) - reply->len;
        size_t copy_len = len < left ? len : left;
        memcpy(reply->bytes + reply->len, data, copy_len);
    }
    reply->len += len;
}

int main(void) {
    TEST_CASE("parser", "cursor positioning in one read") {
        const uint8_t in[] = "A\x1b[2;3HB";
        const size_t in_len = sizeof(in) - 1;
        sfte_ctx *ctx = sfte_init(NULL, NULL, NULL);
        sfte_term *term = sfte_term_spawn(ctx);
        TEST_ASSERT(term != NULL, "expected a terminal to spawn");
        if (term) {
            sfte_parse(ctx, term, in, in_len);

            TEST_ASSERT(_sfte_grid_get_cell(term, 0, 0, &ctx->cfg)->rune == 'A',
                        "expected A at row 1, column 1");
            TEST_ASSERT(_sfte_grid_get_cell(term, 2, 1, &ctx->cfg)->rune == 'B',
                        "expected B at row 2, column 3");
            TEST_ASSERT(term->cursor.row == 1 && term->cursor.col == 3,
                        "expected cursor at row 2, column 4, got row %d, column %d",
                        term->cursor.row + 1, term->cursor.col + 1);
        }
        sfte_free(ctx);
    }
    TEST_CASE_END();

    TEST_CASE("parser", "cursor positioning split across reads") {
        const uint8_t in[] = "A\x1b[2;3HB";
        const size_t in_len = sizeof(in) - 1;
        sfte_ctx *ctx = sfte_init(NULL, NULL, NULL);
        /* split after ESC and after each byte through the final param */
        for (size_t split = 2; split < in_len - 1; ++split) {
            sfte_term *term = sfte_term_spawn(ctx);
            TEST_ASSERT(term != NULL, "expected a terminal to spawn for split at byte %zu", split);
            if (!term) break;

            sfte_parse(ctx, term, in, split);
            sfte_parse(ctx, term, in + split, in_len - split);

            TEST_ASSERT(_sfte_grid_get_cell(term, 0, 0, &ctx->cfg)->rune == 'A',
                        "split at byte %zu: expected A at row 1, column 1", split);
            TEST_ASSERT(_sfte_grid_get_cell(term, 2, 1, &ctx->cfg)->rune == 'B',
                        "split at byte %zu: expected B at row 2, column 3", split);
            TEST_ASSERT(
                term->cursor.row == 1 && term->cursor.col == 3,
                "split at byte %zu: expected cursor at row 2, column 4, got row %d, column %d",
                split, term->cursor.row + 1, term->cursor.col + 1);
            sfte_term_close(ctx, term);
        }
        sfte_free(ctx);
    }
    TEST_CASE_END();

    TEST_CASE("parser", "UTF-8 character split across reads") {
        const uint8_t in[] = {0xe2, 0x82, 0xac};  // U+20AC €
        sfte_ctx *ctx = sfte_init(NULL, NULL, NULL);
        for (size_t split = 1; split < sizeof(in); ++split) {
            sfte_term *term = sfte_term_spawn(ctx);
            TEST_ASSERT(term != NULL, "expected a terminal to spawn for split at byte %zu", split);
            if (!term) break;

            sfte_parse(ctx, term, in, split);
            TEST_ASSERT(term->cursor.row == 0 && term->cursor.col == 0,
                        "split at byte %zu: incomplete UTF-8 moved the cursor", split);

            sfte_parse(ctx, term, in + split, sizeof(in) - split);
            TEST_ASSERT(_sfte_grid_get_cell(term, 0, 0, &ctx->cfg)->rune == 0x20AC,
                        "split at byte %zu: expected U+20AC in the first cell", split);
            TEST_ASSERT(term->cursor.row == 0 && term->cursor.col == 1,
                        "split at byte %zu: expected the cursor to advance one cell", split);
            sfte_term_close(ctx, term);
        }
        sfte_free(ctx);
    }
    TEST_CASE_END();

    TEST_CASE("parser", "OSC title terminator split across reads") {
        const uint8_t fst_read[] = "\x1b]2;Split title\x1b";
        const uint8_t snd_read[] = "\\A";
        const size_t fst_len = sizeof(fst_read) - 1;
        const size_t snd_len = sizeof(snd_read) - 1;
        sfte_ctx *ctx = sfte_init(NULL, NULL, NULL);
        sfte_term *term = sfte_term_spawn(ctx);
        TEST_ASSERT(term != NULL, "expected a terminal to spawn");
        if (term) {
            sfte_parse(ctx, term, fst_read, fst_len);
            sfte_parse(ctx, term, snd_read, snd_len);
            TEST_ASSERT(strcmp(term->title, "Split title") == 0,
                        "expected title Split title, got %s", term->title);
            TEST_ASSERT(_sfte_grid_get_cell(term, 0, 0, &ctx->cfg)->rune == 'A',
                        "expected A in the first cell after the OSC terminator");
        }
        sfte_free(ctx);
    }
    TEST_CASE_END();

    TEST_CASE("parser", "cursor position query split across reads") {
        const uint8_t fst_read[] = "\x1b[2;3H\x1b[6";
        const uint8_t snd_read[] = "n";
        const char exp[] = "\x1b[2;3R";
        const size_t fst_len = sizeof(fst_read) - 1;
        const size_t snd_len = sizeof(snd_read) - 1;
        const size_t exp_len = sizeof(exp) - 1;
        struct captured_reply reply = {0};
        sfte_ctx *ctx = sfte_init(capture_reply, &reply, NULL);
        sfte_term *term = sfte_term_spawn(ctx);
        TEST_ASSERT(term != NULL, "expected a terminal to spawn");
        if (term) {
            sfte_parse(ctx, term, fst_read, fst_len);
            TEST_ASSERT(reply.len == 0, "partial query emitted %zu bytes", reply.len);

            sfte_parse(ctx, term, snd_read, snd_len);
            TEST_ASSERT(reply.len == exp_len, "expected %zu reply bytes, got %zu", exp_len,
                        reply.len);
            TEST_ASSERT(memcmp(reply.bytes, exp, exp_len) == 0,
                        "expected the reply to report row 2, column 3");
        }
        sfte_free(ctx);
    }
    TEST_CASE_END();

    TEST_END();
}
