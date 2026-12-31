// numpad_test.cpp - the number pad a frequency is typed on (lib/recon_shell/src/numpad_core.h):
// its keys in a phone's order on the right of the screen above the bottom bar, each cell's every
// pixel its own key and nothing else's, the left side CANCEL in the bottom row and nothing above it,
// nothing on the bottom bar; the number it opens with picked (the first digit replaces it, DEL keeps
// the rest), a full number taking no more, DEL down to nothing, OK and CANCEL; and long random runs
// against a plain model of what the screen shows, the number always digits within its length.
//
//   test/host/run_tests.sh
#include "numpad_core.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>

static int checks, fails;
#define CHECK(cond, ...)                                                   \
    do {                                                                   \
        ++checks;                                                          \
        if (!(cond)) {                                                     \
            ++fails;                                                       \
            printf("FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond);         \
            printf(__VA_ARGS__);                                           \
            printf("\n");                                                  \
        }                                                                  \
    } while (0)

/* The keys pressed in turn ('0'..'9', 'D' DEL, 'K' OK, 'C' CANCEL) on a pad opened on `initial`:
 * what each press did (t typed, . nothing, K ok, C cancel), and the number after. */
static std::string run(const char *initial, int max, const char *keys, std::string *text = nullptr)
{
    np_t p;
    np_open(&p, initial, max);
    std::string out;
    for (const char *k = keys; *k; ++k) {
        int key = *k >= '0' && *k <= '9' ? *k - '0' : *k == 'D' ? NP_K_DEL : *k == 'K' ? NP_K_OK : NP_K_CANCEL;
        int r = np_press(&p, key);
        out += r == NP_R_TYPED ? 't' : r == NP_R_OK ? 'K' : r == NP_R_CANCEL ? 'C' : '.';
    }
    if (text) *text = p.text;
    return out;
}

int main(void)
{
    /* 1. the pad: a phone's order, 1 2 3 / 4 5 6 / 7 8 9 / DEL 0 OK */
    static const int k_order[NP_ROWS][NP_COLS] = { { 1, 2, 3 }, { 4, 5, 6 }, { 7, 8, 9 }, { NP_K_DEL, 0, NP_K_OK } };
    for (int r = 0; r < NP_ROWS; ++r)
        for (int c = 0; c < NP_COLS; ++c)
            CHECK(np_key_rc(r, c) == k_order[r][c], "row %d column %d is %d", r, c, np_key_rc(r, c));

    /* 2. the cells: on the right, above the bottom bar, side by side with no gap or overlap, the
     * last column to the screen's edge, the last row to the bar */
    CHECK(NP_X == 134 && NP_Y == 3 && NP_LAST_Y == 111, "the pad at %d,%d, its bottom row at %d", NP_X, NP_Y, NP_LAST_Y);
    CHECK(NP_X + NP_COLS * NP_KEY_W == NP_SCREEN_W, "the pad ends at %d", NP_X + NP_COLS * NP_KEY_W);
    CHECK(NP_Y + NP_ROWS * NP_KEY_H == NP_BODY_H, "the rows end at %d, the bar at %d", NP_Y + NP_ROWS * NP_KEY_H, NP_BODY_H);
    int keys[] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, NP_K_DEL, NP_K_OK };
    static int owner[NP_BODY_H][NP_SCREEN_W];
    memset(owner, -1, sizeof owner);
    int overlap = 0;
    for (int k : keys) {
        int x, y;
        CHECK(np_key_rect(k, &x, &y), "key %d has no cell", k);
        CHECK(x >= NP_X && x + NP_KEY_W <= NP_SCREEN_W && y >= 0 && y + NP_KEY_H <= NP_BODY_H,
              "key %d's cell %d,%d off the pad", k, x, y);
        for (int yy = y; yy < y + NP_KEY_H; ++yy)
            for (int xx = x; xx < x + NP_KEY_W; ++xx) {
                if (owner[yy][xx] != -1) ++overlap;
                owner[yy][xx] = k;
            }
    }
    CHECK(!overlap, "%d pixels in two cells", overlap);
    int x, y, w, h;
    CHECK(!np_key_rect(NP_K_CANCEL, &x, &y), "CANCEL is not on the pad");
    np_cancel_rect(&x, &y, &w, &h);
    CHECK(x == 0 && y == NP_LAST_Y && w == NP_X && h == NP_KEY_H, "CANCEL's cell %d,%d %dx%d", x, y, w, h);

    /* 3. a tap: each cell's every pixel its key; on the pad's side above its top row the top row's;
     * on the left CANCEL in the bottom row, nothing above; nothing on the bar or off the screen */
    int wrong = 0;
    for (int yy = 0; yy < NP_BODY_H; ++yy)
        for (int xx = 0; xx < NP_SCREEN_W; ++xx) {
            int k = np_key_at(xx, yy), want;
            if (xx < NP_X) want = yy >= NP_LAST_Y ? NP_K_CANCEL : NP_K_NONE;
            else if (yy < NP_Y) want = np_key_rc(0, (xx - NP_X) / NP_KEY_W);
            else want = owner[yy][xx];
            if (k != want && ++wrong <= 5) printf("FAIL a tap at %d,%d: key %d, not %d\n", xx, yy, k, want);
        }
    CHECK(!wrong, "%d pixels tap the wrong key", wrong);
    int off = 0;
    for (int xx = -5; xx < NP_SCREEN_W + 5; ++xx)
        for (int yy = NP_BODY_H; yy < 180; ++yy) off += np_key_at(xx, yy) != NP_K_NONE;
    for (int yy = -5; yy < NP_BODY_H; ++yy) off += np_key_at(-1, yy) != NP_K_NONE || np_key_at(NP_SCREEN_W, yy) != NP_K_NONE;
    off += np_key_at(200, -1) != NP_K_NONE;
    CHECK(!off, "%d taps on the bottom bar or off the screen took a key", off);

    /* 4. the number it opens with is picked: the first digit takes its place */
    std::string t;
    CHECK(run("5800", 4, "2412", &t) == "tttt" && t == "2412", "a new frequency over 5800: %s", t.c_str());
    CHECK(run("5800", 4, "24123", &t) == "tttt." && t == "2412", "a fifth digit: %s", t.c_str());
    CHECK(run("5800", 4, "K", &t) == "K" && t == "5800", "OK at once keeps it: %s", t.c_str());
    CHECK(run("5800", 4, "C", &t) == "C" && t == "5800", "CANCEL keeps it: %s", t.c_str());
    /* DEL takes its last digit off and keeps the rest, which then takes more */
    CHECK(run("5800", 4, "D5", &t) == "tt" && t == "5805", "DEL then 5 on 5800: %s", t.c_str());
    CHECK(run("5800", 4, "DDDDD", &t) == "tttt." && t.empty(), "DEL five times: '%s'", t.c_str());
    CHECK(run("5800", 4, "DDDD24", &t) == "tttttt" && t == "24", "cleared, then 24: %s", t.c_str());

    /* 5. opening: digits only, at most max of them, max kept in 1 .. NP_MAX */
    np_t p;
    np_open(&p, "58a0x0", 4);
    CHECK(!strcmp(p.text, "5800") && p.fresh, "58a0x0: '%s'", p.text);
    np_open(&p, "123456", 4);
    CHECK(!strcmp(p.text, "1234") && p.max == 4, "123456 in 4: '%s'", p.text);
    np_open(&p, NULL, 4);
    CHECK(!p.text[0] && !p.fresh, "NULL: '%s' fresh %d", p.text, p.fresh);
    np_open(&p, "", 4);
    CHECK(!p.text[0] && !p.fresh, "empty: fresh %d", p.fresh);
    np_open(&p, "abc", 4);
    CHECK(!p.text[0] && !p.fresh, "no digits: '%s' fresh %d", p.text, p.fresh);
    np_open(&p, "9", 0);
    CHECK(p.max == 1 && !strcmp(p.text, "9"), "max 0: max %d", p.max);
    np_open(&p, "", 99);
    CHECK(p.max == NP_MAX, "max 99: max %d", p.max);
    CHECK(run("", 99, "1234567890123456", &t) == std::string(NP_MAX, 't') + "...." && (int)t.size() == NP_MAX,
          "the longest: %s", t.c_str());
    CHECK(run("", 4, "D", &t) == "." && t.empty(), "DEL on nothing: '%s'", t.c_str());
    CHECK(run("", 4, "K", &t) == "K" && t.empty(), "OK on nothing: '%s'", t.c_str());
    np_open(&p, "12", 4);
    CHECK(np_press(&p, NP_K_NONE) == NP_R_NONE && np_press(&p, 42) == NP_R_NONE && p.fresh && !strcmp(p.text, "12"),
          "a tap between the keys changed it: '%s' fresh %d", p.text, p.fresh);

    /* 6. long random runs against a plain model: the number as the screen shows it */
    srand(11);
    int bad = 0, typed = 0;
    for (int r = 0; r < 2000; ++r) {
        int max = 1 + rand() % NP_MAX;
        char init[NP_MAX + 4];
        int ni = rand() % (max + 2);
        for (int i = 0; i < ni; ++i) init[i] = (char)('0' + rand() % 10);
        init[ni] = 0;
        np_t q;
        np_open(&q, init, max);
        std::string model(init, ni < max ? ni : max);
        bool fresh = !model.empty();
        for (int s = 0; s < 60; ++s) {
            int k = rand() % 13 - (rand() % 9 == 0);              /* now and then a tap between the keys */
            if (k == NP_K_OK || k == NP_K_CANCEL) continue;        /* (those close the pad: run 4 has them) */
            int got = np_press(&q, k), want = NP_R_NONE;
            if (k >= 0 && k <= 9) {
                if (fresh) model.clear();
                if ((int)model.size() < max) {
                    model += (char)('0' + k);
                    want = NP_R_TYPED;
                    fresh = false;
                }
            } else if (k == NP_K_DEL && !model.empty()) {
                model.pop_back();
                want = NP_R_TYPED;
                fresh = false;
            }
            typed += got == NP_R_TYPED;
            bool digits = true;
            for (const char *c = q.text; *c; ++c) digits &= *c >= '0' && *c <= '9';
            if (got != want || model != q.text || q.fresh != fresh || !digits || (int)strlen(q.text) > max) {
                if (++bad <= 5) printf("FAIL run %d step %d key %d: '%s' (fresh %d), the model '%s' (%d)\n", r, s, k, q.text,
                                       q.fresh, model.c_str(), fresh);
                break;
            }
        }
    }
    CHECK(!bad, "%d of 2000 random runs differ from the model", bad);
    CHECK(typed > 30000, "only %d presses typed in the random runs", typed);

    printf("numpad_test: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
