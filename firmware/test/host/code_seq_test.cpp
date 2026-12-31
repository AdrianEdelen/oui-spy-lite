// code_seq_test.cpp - the CODE pad's presses in order (lib/recon_shell/src/code_seq.c): each key
// of the blood code pressed in turn is RIGHT (it lights red on the pad) and its last is DONE; any
// other press is WRONG (nothing lights) and the code starts again from its first key, that press
// not counted, even when it is the code's first key; the code entered again counts again; and
// long random runs agree with a plain model of what the user sees.
//
//   test/host/run_tests.sh
#include "code_seq.h"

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

/* The keys pressed in turn on a fresh pad: each press as R (right: lit red), D (done: the code
 * entered) or . (wrong: nothing lit). */
static std::string run(const char *keys, const char *code = CODE_BLOOD)
{
    code_seq_t s;
    code_seq_reset(&s);
    std::string out;
    for (const char *k = keys; *k; ++k) {
        code_seq_res_t r = code_seq_press(&s, *k, code);
        out += r == CODE_SEQ_DONE ? 'D' : r == CODE_SEQ_RIGHT ? 'R' : '.';
    }
    return out;
}

/* The same, the plain way: count the keys pressed in order since the last slip or match. */
static std::string model(const char *keys, const char *code = CODE_BLOOD)
{
    std::string out;
    size_t n = strlen(code), got = 0;
    for (const char *k = keys; *k; ++k) {
        if (n && got < n && *k == code[got]) {
            ++got;
            out += got == n ? 'D' : 'R';
            if (got == n) got = 0;
        } else {
            got = 0;
            out += '.';
        }
    }
    return out;
}

#define EXPECT(keys, want, ...)                                                                  \
    do {                                                                                         \
        std::string got_ = run(keys, ##__VA_ARGS__);                                             \
        CHECK(got_ == (want), "%s: %s, wanted %s", keys, got_.c_str(), std::string(want).c_str()); \
    } while (0)

int main()
{
    /* 1. the code in order: every key lights, the last enters it, and it starts again */
    EXPECT("ABACABB", "RRRRRRD");
    code_seq_t s;
    code_seq_reset(&s);
    for (const char *k = CODE_BLOOD; *k; ++k) code_seq_press(&s, *k, CODE_BLOOD);
    CHECK(s.n == 0, "%d keys counted after the code", s.n);

    /* 2. wrong presses light nothing; the code entered after them counts */
    EXPECT("CCBBC" "ABACABB", "....." "RRRRRRD");
    EXPECT("BBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBB" "ABACABB",
           "........................................" "RRRRRRD");

    /* 3. a slip in the middle: nothing lit, and the code starts again from its first key */
    EXPECT("ABAB" "ABACABB", "RRR." "RRRRRRD");
    EXPECT("ABACAC" "ABACABB", "RRRRR." "RRRRRRD");
    /* the slip is the code's own first key: still a slip, not a new start (what lit is what
     * counts), so the next A lights and starts it */
    EXPECT("ABAA" "ABACABB", "RRR." "RRRRRRD");
    EXPECT("AA", "R.");
    EXPECT("AAB", "R..");
    /* a code left half entered goes on from where it was, as the keys lit say: entered again
     * from the start it slips (nothing lit) and needs one more start */
    EXPECT("ABAC" "ABACABB", "RRRR" "RR..RR.");
    EXPECT("ABAC" "ABA" "ABACABB", "RRRR" "RR." "RRRRRRD");

    /* 4. entered twice: two matches (unlock, then lock again) */
    EXPECT("ABACABB" "ABACABB", "RRRRRRD" "RRRRRRD");
    /* a code whose end is its own start (ABAB): the match's last presses do not begin the next */
    EXPECT("ABABAB", "RRRDRR", "ABAB");

    /* 5. near misses never enter it */
    const char *near[] = { "ABACAB", "BACABB", "ABACABC", "ABCABB", "ABACBB", "AABACAB", "abacabb", "CBACABB" };
    for (const char *k : near) CHECK(run(k).find('D') == std::string::npos, "%s entered it: %s", k, run(k).c_str());

    /* 6. codes that cannot match: empty, NULL, too long; every press wrong */
    EXPECT("AAAA", "....", "");
    code_seq_reset(&s);
    CHECK(code_seq_press(&s, 'A', NULL) == CODE_SEQ_WRONG, "a NULL code: not WRONG");
    std::string longer(256, 'A');
    CHECK(run(std::string(300, 'A').c_str(), longer.c_str()).find_first_not_of('.') == std::string::npos,
          "a code longer than 255 keys lit something");
    std::string most(255, 'A');
    std::string r255 = run(std::string(255, 'A').c_str(), most.c_str());
    CHECK(r255.back() == 'D' && r255.find('.') == std::string::npos, "a 255-key code: not entered");

    /* 7. long random runs of A, B and C, the code typed in among them now and then: every
     * press as the model has it */
    srand(7);
    int done = 0, bad = 0;
    for (int r = 0; r < 200; ++r) {
        std::string keys;
        while (keys.size() < 3000) {
            if (rand() % 40 == 0) keys += CODE_BLOOD;
            else keys += (char)('A' + rand() % 3);
        }
        std::string got = run(keys.c_str()), want = model(keys.c_str());
        if (got != want) {
            ++bad;
            size_t i = 0;
            while (i < got.size() && got[i] == want[i]) ++i;
            printf("FAIL run %d: press %d got %c, the model %c\n", r, (int)i, got[i], want[i]);
        }
        for (char c : want) done += c == 'D';
    }
    CHECK(!bad, "%d of 200 random runs differ from the model", bad);
    CHECK(done > 1000, "the code was entered only %d times in the random runs", done);

    printf("code_seq_test: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
