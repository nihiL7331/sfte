#define SFTE_WAYLAND 0
#define SFTE_X11 0
#define SFTE_NO_POSIX 1
#define SFTE_IMPL

#include "core.h"
#include "src/core.h"
#include "src/parser.h"

int main(void) {
    TEST_CASE("mux", "switching tabs preserves their contents") {
        const uint8_t fst_txt[] = "A";
        const uint8_t snd_txt[] = "B";
        const size_t fst_len = sizeof(fst_txt) - 1;
        const size_t snd_len = sizeof(snd_txt) - 1;
        sfte_ctx *ctx = sfte_init(NULL, NULL, NULL);
        sfte_term *fst = sfte_term_spawn(ctx);
        sfte_term *snd = sfte_term_spawn(ctx);
        TEST_ASSERT(fst && snd && fst != snd, "expected two distinct terminals");
        if (fst && snd && fst != snd) {
            sfte_parse(ctx, fst, fst_txt, fst_len);
            sfte_parse(ctx, snd, snd_txt, snd_len);
            TEST_ASSERT(sfte_term_get_active(ctx) == fst, "expected the first tab to be active");

            TEST_ASSERT(sfte_input_shortcut(ctx, 'a', SFTE_MOD_CTRL), "expected Ctrl+A to arm mux");
            TEST_ASSERT(sfte_input_shortcut(ctx, 'n', SFTE_MOD_NONE), "expected next tab shortcut");
            TEST_ASSERT(sfte_term_get_active(ctx) == snd, "expected the second tab to be active");
            TEST_ASSERT(_sfte_grid_get_cell(snd, 0, 0, &ctx->cfg)->rune == 'B',
                        "expected B in the second tab");

            TEST_ASSERT(sfte_input_shortcut(ctx, 'a', SFTE_MOD_CTRL), "expected Ctrl+A to arm mux");
            TEST_ASSERT(sfte_input_shortcut(ctx, 'n', SFTE_MOD_NONE), "expected next tab shortcut");
            TEST_ASSERT(sfte_term_get_active(ctx) == fst, "expected next tab to wrap to the first");
            TEST_ASSERT(_sfte_grid_get_cell(fst, 0, 0, &ctx->cfg)->rune == 'A',
                        "expected A in the first tab after switching back");
        }
        sfte_free(ctx);
    }
    TEST_CASE_END();

    TEST_CASE("mux", "closing the active tab focuses the survivor") {
        const uint8_t txt[] = "B";
        const size_t txt_len = sizeof(txt) - 1;
        sfte_ctx *ctx = sfte_init(NULL, NULL, NULL);
        sfte_term *fst = sfte_term_spawn(ctx);
        sfte_term *snd = sfte_term_spawn(ctx);
        TEST_ASSERT(fst && snd && fst != snd, "expected two distinct terminals");
        if (fst && snd && fst != snd) {
            uint8_t fst_idx = (uint8_t)sfte_term_get_idx(ctx, fst);
            uint8_t snd_idx = (uint8_t)sfte_term_get_idx(ctx, snd);
            sfte_parse(ctx, snd, txt, txt_len);
            TEST_ASSERT(sfte_term_get_active(ctx) == fst, "expected to close the active tab");

            TEST_ASSERT(sfte_term_close(ctx, fst), "expected one tab to remain open");
            TEST_ASSERT(sfte_term_get_at(ctx, fst_idx) == NULL,
                        "expected the first slot to be free");
            TEST_ASSERT(sfte_term_get_at(ctx, snd_idx) == snd,
                        "expected the second slot to remain");
            TEST_ASSERT(sfte_term_get_active(ctx) == snd,
                        "expected focus to move to the second tab");
            TEST_ASSERT(_sfte_grid_get_cell(snd, 0, 0, &ctx->cfg)->rune == 'B',
                        "expected the surviving tab to retain B");

            TEST_ASSERT(!sfte_term_close(ctx, snd), "expected closing the last tab to return zero");
            TEST_ASSERT(sfte_term_get_at(ctx, snd_idx) == NULL,
                        "expected the last slot to be free");
        }
        sfte_free(ctx);
    }
    TEST_CASE_END();

    TEST_CASE("mux", "partial reads stay isolated between tabs") {
        const uint8_t fst_read[] = "A\x1b[2;";
        const uint8_t bg_read[] = "BC";
        const uint8_t final_read[] = "3HD";
        const size_t fst_len = sizeof(fst_read) - 1;
        const size_t bg_len = sizeof(bg_read) - 1;
        const size_t final_len = sizeof(final_read) - 1;
        sfte_ctx *ctx = sfte_init(NULL, NULL, NULL);
        sfte_term *fst = sfte_term_spawn(ctx);
        sfte_term *snd = sfte_term_spawn(ctx);
        TEST_ASSERT(fst && snd && fst != snd, "expected two distinct terminals");
        if (fst && snd && fst != snd) {
            sfte_parse(ctx, fst, fst_read, fst_len);
            sfte_parse(ctx, snd, bg_read, bg_len);
            sfte_parse(ctx, fst, final_read, final_len);

            TEST_ASSERT(_sfte_grid_get_cell(fst, 0, 0, &ctx->cfg)->rune == 'A',
                        "expected A in the first tab at row 1, column 1");
            TEST_ASSERT(_sfte_grid_get_cell(fst, 2, 1, &ctx->cfg)->rune == 'D',
                        "expected D in the first tab at row 2, column 3");
            TEST_ASSERT(fst->cursor.row == 1 && fst->cursor.col == 3,
                        "expected the first cursor at row 2, column 4");
            TEST_ASSERT(_sfte_grid_get_cell(snd, 0, 0, &ctx->cfg)->rune == 'B' &&
                            _sfte_grid_get_cell(snd, 1, 0, &ctx->cfg)->rune == 'C',
                        "expected BC at the start of the second tab");
            TEST_ASSERT(snd->cursor.row == 0 && snd->cursor.col == 2,
                        "expected the second cursor at row 1, column 3");
        }
        sfte_free(ctx);
    }
    TEST_CASE_END();

    TEST_CASE("mux", "reusing a background slot at capacity") {
        const uint8_t txt[] = "B";
        const size_t txt_len = sizeof(txt) - 1;
        sfte_term *tabs[SFTE_MUX_MAX_WINDOWS] = {0};
        sfte_ctx *ctx = sfte_init(NULL, NULL, NULL);
        size_t cnt = 0;
        for (; cnt < SFTE_MUX_MAX_WINDOWS; ++cnt) {
            tabs[cnt] = sfte_term_spawn(ctx);
            if (!tabs[cnt]) break;
        }
        TEST_ASSERT(cnt == SFTE_MUX_MAX_WINDOWS, "expected to fill the mux, spawned %zu", cnt);
        if (cnt == SFTE_MUX_MAX_WINDOWS) {
            TEST_ASSERT(sfte_term_spawn(ctx) == NULL, "expected a full mux to reject another tab");
            sfte_term *act = sfte_term_get_active(ctx);
            sfte_term *bg = tabs[1];
            uint8_t slot = (uint8_t)sfte_term_get_idx(ctx, bg);
            TEST_ASSERT(act == tabs[0], "expected the first tab to be active");
            sfte_parse(ctx, bg, txt, txt_len);
            TEST_ASSERT(_sfte_grid_get_cell(bg, 0, 0, &ctx->cfg)->rune == 'B',
                        "expected B in the background tab before closing");
            TEST_ASSERT(sfte_term_close(ctx, bg), "expected other tabs to remain open");
            TEST_ASSERT(sfte_term_get_active(ctx) == act,
                        "expected focus to stay on the active tab");
            TEST_ASSERT(sfte_term_get_at(ctx, slot) == NULL,
                        "expected the background slot to be free");

            sfte_term *replace = sfte_term_spawn(ctx);
            TEST_ASSERT(replace != NULL, "expected a replacement tab to spawn");
            if (replace) {
                TEST_ASSERT(sfte_term_get_at(ctx, slot) == replace,
                            "expected the replacement to reuse the freed slot");
                sfte_rune rune = _sfte_grid_get_cell(replace, 0, 0, &ctx->cfg)->rune;
                TEST_ASSERT(rune == 0 || rune == ' ',
                            "expected a blank first cell in the replacement tab");
                TEST_ASSERT(replace->cursor.row == 0 && replace->cursor.col == 0,
                            "expected the replacement cursor at row 1, column 1");

                TEST_ASSERT(sfte_input_shortcut(ctx, 'a', SFTE_MOD_CTRL),
                            "expected Ctrl+A to arm mux");
                TEST_ASSERT(sfte_input_shortcut(ctx, 'b', SFTE_MOD_NONE),
                            "expected previous tab shortcut");
                TEST_ASSERT(sfte_term_get_active(ctx) == replace,
                            "expected previous from the first tab to reach the new last tab");
            }
        }
        sfte_free(ctx);
    }
    TEST_CASE_END();

    TEST_CASE("mux", "prefix gates pending spawn and close requests") {
        sfte_ctx *ctx = sfte_init(NULL, NULL, NULL);
        sfte_mux *mux = &ctx->mux;

        TEST_ASSERT(!sfte_input_shortcut(ctx, 'c', SFTE_MOD_NONE),
                    "expected plain c to pass through");
        TEST_ASSERT(!sfte_input_shortcut(ctx, 'x', SFTE_MOD_NONE),
                    "expected plain x to pass through");
        TEST_ASSERT(!mux->pending_spawn && !mux->pending_close,
                    "expected no pending actions without the prefix");

        TEST_ASSERT(sfte_input_shortcut(ctx, 'a', SFTE_MOD_CTRL), "expected Ctrl+A to arm mux");
        TEST_ASSERT(mux->is_prefix_active, "expected the prefix to stay active for the next key");
        TEST_ASSERT(sfte_input_shortcut(ctx, 'z', SFTE_MOD_NONE),
                    "expected mux to consume unbound z");
        TEST_ASSERT(!mux->is_prefix_active, "expected unbound z to clear the prefix");
        TEST_ASSERT(!mux->pending_spawn && !mux->pending_close,
                    "expected no pending actions after an unbound key");

        TEST_ASSERT(sfte_input_shortcut(ctx, 'a', SFTE_MOD_CTRL), "expected Ctrl+A to arm mux");
        TEST_ASSERT(sfte_input_shortcut(ctx, 'c', SFTE_MOD_NONE),
                    "expected mux to consume spawn key");
        TEST_ASSERT(mux->pending_spawn && !mux->pending_close, "expected only a spawn request");
        TEST_ASSERT(!mux->is_prefix_active, "expected the spawn key to clear the prefix");

        mux->pending_spawn = 0;  // acknowledge the request as the backend would
        TEST_ASSERT(sfte_input_shortcut(ctx, 'a', SFTE_MOD_CTRL), "expected Ctrl+A to arm mux");
        TEST_ASSERT(sfte_input_shortcut(ctx, 'x', SFTE_MOD_NONE),
                    "expected mux to consume close key");
        TEST_ASSERT(mux->pending_close && !mux->pending_spawn, "expected only a close request");
        TEST_ASSERT(!mux->is_prefix_active, "expected the close key to clear the prefix");

        sfte_free(ctx);
    }
    TEST_CASE_END();

    TEST_END();
}
