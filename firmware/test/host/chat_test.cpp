/*
 * chat_test - CHAT's message and bookkeeping (lib/recon_shell/src/chat_core.c):
 *
 *   the message      built and read back, to everyone and to one node; the longest text fits a
 *                    sealed mesh frame (250 bytes); too long, or not UTF-8, is refused
 *   the copies       each message goes out three times: the first kept, the copies let go, the
 *                    same number from another sender a message of its own, the window rolling
 *   JSON             quotes, backslashes, newlines and control characters escaped, UTF-8 (accents,
 *                    emoji-range code points from other apps) kept, a broken sequence shown as ?
 *   pictures         a picture in pieces, each a sealed frame; pieces in any order, again and again,
 *                    make the picture whole once, byte for byte; a piece that is not one refused
 *   reports          a text's receipt and a picture's bitmap of pieces had, to the sender; the
 *                    pieces still wanted gathered from several reports; a report not as it must
 *                    be refused
 */
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

extern "C" {
#include "chat_core.h"
#include "chat_crypto.h"
}

static int g_pass = 0, g_fail = 0;
#define CHECK(c, ...) do { if (c) ++g_pass; else { ++g_fail; printf("FAIL %s:%d ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

/* the mesh's sealed frame: its 12-byte header, the 3-byte node id and the seal's 27 bytes */
static const int kMeshOverhead = 12 + 3 + 27;

static void test_message(void)
{
    const char *hi = "on my way, 5 min";
    chat_msg_t m = {};
    m.mid = 0xA1B2C3D4u;
    m.text = hi;
    m.textLen = (int)strlen(hi);
    uint8_t b[256];
    int n = chat_build(&m, b, sizeof b);
    CHECK(n == CHAT_HDR_LEN + (int)strlen(hi), "built %d", n);
    CHECK(b[0] == 0x10, "version 1, no flags: %02x", b[0]);
    chat_msg_t r = {};
    CHECK(chat_parse(b, n, &r), "parsed");
    CHECK(r.mid == 0xA1B2C3D4u && r.flags == 0, "mid %08x flags %u", (unsigned)r.mid, r.flags);
    CHECK(r.to[0] == 0 && r.to[1] == 0 && r.to[2] == 0, "to everyone");
    CHECK(r.textLen == (int)strlen(hi) && memcmp(r.text, hi, r.textLen) == 0, "the text back");

    m.flags = CHAT_F_DM;
    m.to[0] = 0xAD; m.to[1] = 0x54; m.to[2] = 0x84;
    n = chat_build(&m, b, sizeof b);
    CHECK(chat_parse(b, n, &r) && r.flags == CHAT_F_DM && r.to[0] == 0xAD && r.to[2] == 0x84, "a DM and to whom");

    std::string longest(CHAT_TEXT_MAX, 'x');
    m.text = longest.c_str();
    m.textLen = CHAT_TEXT_MAX;
    n = chat_build(&m, b, sizeof b);
    CHECK(n == CHAT_HDR_LEN + CHAT_TEXT_MAX, "the longest builds: %d", n);
    CHECK(n + kMeshOverhead <= 250, "and seals into the mesh's 250 bytes: %d", n + kMeshOverhead);
    std::string over(CHAT_TEXT_MAX + 1, 'x');
    m.text = over.c_str();
    m.textLen = CHAT_TEXT_MAX + 1;
    CHECK(chat_build(&m, b, sizeof b) == 0, "one byte more is refused");
    const char bad[] = { 'o', 'k', (char)0xC3 };   /* a sequence cut short */
    m.text = bad;
    m.textLen = 3;
    CHECK(chat_build(&m, b, sizeof b) == 0, "not UTF-8 is refused");
    CHECK(!chat_parse(b, 4, &r), "too short to be one");
    uint8_t v2[CHAT_HDR_LEN + 1] = { 0x20, 1, 2, 3, 4, 0, 0, 0, 'x' };
    CHECK(!chat_parse(v2, sizeof v2, &r), "another version is not read");
    uint8_t later[CHAT_HDR_LEN + 1] = { 0x19, 1, 2, 3, 4, 0xAD, 0x54, 0x84, 'x' };
    CHECK(!chat_parse(later, sizeof later, &r), "a flag version 1 does not know (a later kind) is not shown");
    later[0] = 0x11;
    CHECK(chat_parse(later, sizeof later, &r) && r.flags == CHAT_F_DM, "the DM flag alone is read");
    CHECK(!chat_parse(later, CHAT_HDR_LEN, &r), "a message with no text is not one");
    m.text = "";
    m.textLen = 0;
    CHECK(chat_build(&m, b, sizeof b) == 0, "nor is one built");
    printf("message: %d bytes of header, %d of text at most, %d sealed at the longest\n", CHAT_HDR_LEN, CHAT_TEXT_MAX,
           CHAT_HDR_LEN + CHAT_TEXT_MAX + kMeshOverhead);
}

static void test_copies(void)
{
    chat_seen_t s = {};
    const uint8_t a[3] = { 0x49, 0x70, 0x9C }, c[3] = { 0xAD, 0x54, 0x84 };
    CHECK(chat_seen_first(&s, a, 7, 0), "the first copy is kept");
    CHECK(!chat_seen_first(&s, a, 7, 0), "the second is a copy");
    CHECK(!chat_seen_first(&s, a, 7, 0), "the third too");
    CHECK(chat_seen_first(&s, c, 7, 0), "the same number from another sender is its own");
    CHECK(chat_seen_first(&s, a, 8, 0), "the next message");
    for (uint32_t k = 100; k < 100 + CHAT_SEEN_N; ++k) chat_seen_first(&s, a, k, 0);
    CHECK(chat_seen_first(&s, a, 7, 0), "rolled out of the window: new again");
    CHECK(chat_seen_first(&s, a, 500, 0) && chat_seen_first(&s, a, 500, 0x026A11F0u), "the same number in another conversation is its own");
    CHECK(!chat_seen_first(&s, a, 500, 0x026A11F0u), "and its copy a copy");
}

static void test_json(void)
{
    char out[512];
    const char *t = "say \"hi\"\\ok\nnext\ttab\x01";
    int n = chat_json_escape(t, (int)strlen(t), out, sizeof out);
    CHECK(strcmp(out, "say \\\"hi\\\"\\\\ok\\nnext\\ttab\\u0001") == 0, "escaped: %s", out);
    CHECK(n == (int)strlen(out), "its length");
    const char *u = "caf\xC3\xA9 \xE2\x9C\x93 \xF0\x9F\x93\xA1";   /* an accent, a 3-byte and a 4-byte code point */
    chat_json_escape(u, (int)strlen(u), out, sizeof out);
    CHECK(strcmp(out, u) == 0, "UTF-8 kept as it is");
    const char broken[] = { 'a', (char)0xFF, 'b', (char)0xE2, (char)0x9C, 0 };
    chat_json_escape(broken, 5, out, sizeof out);
    CHECK(strcmp(out, "a?b??") == 0, "broken bytes as ?: %s", out);
    char small[8];
    chat_json_escape("abcdefghij", 10, small, sizeof small);
    CHECK(strlen(small) == 7, "held to its room, terminated: %zu", strlen(small));
    chat_json_escape("ab\"cd", 5, small, 4);
    CHECK(strcmp(small, "ab") == 0, "an escape that does not fit is not cut in half: %s", small);
}

static void test_pictures(void)
{
    static uint8_t pic[1000], buf[CHAT_PIC_MAX];
    for (int i = 0; i < (int)sizeof pic; ++i) pic[i] = (uint8_t)(i * 7 + 3);
    const int n = ((int)sizeof pic + CHAT_PIECE - 1) / CHAT_PIECE;
    CHECK(n == 6, "1000 bytes in %d pieces", n);
    const uint8_t car[3] = { 0xAD, 0x54, 0x84 }, recon[3] = { 0x49, 0x70, 0x9C };
    const int PH = CHAT_HDR_LEN + CHAT_EXT_LEN + 2;   /* a piece's bytes before its data */
    uint8_t f[n][PH + CHAT_PIECE];
    int fl[n];
    chat_msg_t head = {};
    head.mid = 0x5150u;
    memcpy(head.to, car, 3);   /* (to everyone: not carried) */
    for (int i = 0; i < n; ++i) {
        int len = i < n - 1 ? CHAT_PIECE : (int)sizeof pic - (n - 1) * CHAT_PIECE;
        fl[i] = chat_build_piece(&head, i, n, pic + i * CHAT_PIECE, len, f[i], sizeof f[i]);
    }
    CHECK(fl[0] == PH + CHAT_PIECE && fl[0] + kMeshOverhead <= 250, "a whole piece seals into 250 bytes: %d", fl[0] + kMeshOverhead);
    CHECK(fl[n - 1] == PH + 120, "the last piece its own length: %d", fl[n - 1]);
    CHECK(f[0][0] == 0x1A && f[0][5] == 0 && f[0][7] == 0, "to everyone: PIC and EXT, no node: %02x", f[0][0]);
    chat_msg_t m;
    CHECK(chat_parse(f[2], fl[2], &m) && m.kind == CHAT_K_PIECE && m.idx == 2 && m.n == n && m.textLen == CHAT_PIECE,
          "a piece read back");
    // in any order, each piece again and again: whole once, byte for byte
    chat_pic_t r = {};
    r.buf = buf;
    const int order[] = { 3, 0, 3, 5, 1, 0, 2, 5, 4 };
    int fresh = 0;
    bool doneEarly = false;
    for (int k = 0; k < (int)(sizeof order / sizeof order[0]); ++k) {
        chat_parse(f[order[k]], fl[order[k]], &m);
        if (k == 0) chat_pic_start(&r, recon, &m);
        CHECK(chat_pic_of(&r, recon, &m), "piece %d is of the picture", order[k]);
        if (chat_pic_put(&r, &m)) ++fresh;
        if (k < 8 && chat_pic_done(&r)) doneEarly = true;
    }
    CHECK(fresh == n && !doneEarly && chat_pic_done(&r), "each piece kept once (%d), whole only with the last", fresh);
    CHECK(chat_pic_size(&r) == (int)sizeof pic && memcmp(buf, pic, sizeof pic) == 0, "the picture byte for byte: %d bytes",
          chat_pic_size(&r));
    CHECK(!r.dm && !r.grp && r.timer == 0, "to everyone, no timer");
    const uint8_t other[3] = { 1, 2, 3 };
    CHECK(!chat_pic_of(&r, other, &m), "the same number from another sender is another picture");
    {
        chat_msg_t g = m;   /* (a piece's flags keep EXT: the group's bit is in it) */
        g.xk = CHAT_X_GRP;
        g.to[0] = 0x6A;
        CHECK(!chat_pic_of(&r, recon, &g), "the same number and sender in another conversation is another picture");
    }
    // to one node; to a group, timed
    uint8_t d[PH + CHAT_PIECE];
    head.flags = CHAT_F_DM;
    int dl = chat_build_piece(&head, 0, 1, pic, 5, d, sizeof d);
    CHECK(dl && d[0] == 0x1B && chat_parse(d, dl, &m) && (m.flags & CHAT_F_DM) && memcmp(m.to, car, 3) == 0,
          "a picture for one node: DM and to whom");
    const uint8_t grp[3] = { 0x6A, 0x11, 0xF0 };
    head.flags = 0;
    head.xk = CHAT_X_GRP;
    head.timer = 2;
    memcpy(head.to, grp, 3);
    dl = chat_build_piece(&head, 0, 1, pic, 5, d, sizeof d);
    CHECK(dl && chat_parse(d, dl, &m) && chat_is_grp(&m) && memcmp(m.to, grp, 3) == 0 && m.timer == 2,
          "a group's picture, timed: the group and the timer read back");
    chat_pic_start(&r, recon, &m);
    CHECK(r.grp && !r.dm && r.timer == 2 && memcmp(r.to, grp, 3) == 0, "and kept with the picture coming in");
    head.flags = CHAT_F_DM;
    CHECK(!chat_build_piece(&head, 0, 1, pic, 5, d, sizeof d), "a node's and a group's at once is refused");
    head.flags = 0;
    head.xk = 0;
    head.timer = 0;
    // not pieces
    CHECK(!chat_build_piece(&head, 6, 6, pic, 10, d, sizeof d), "a piece past n is refused");
    CHECK(!chat_build_piece(&head, 0, 0, pic, 10, d, sizeof d), "no pieces at all is refused");
    CHECK(!chat_build_piece(&head, 0, CHAT_PIECES_MAX + 1, pic, CHAT_PIECE, d, sizeof d), "over 128 pieces is refused");
    CHECK(!chat_build_piece(&head, 0, 2, pic, 100, d, sizeof d), "a short piece but the last is refused");
    CHECK(!chat_build_piece(&head, 1, 2, pic, CHAT_PIECE + 1, d, sizeof d), "a piece over its size is refused");
    uint8_t bad[PH + 100];
    memcpy(bad, f[0], PH);
    CHECK(!chat_parse(bad, sizeof bad, &m), "nor read: a short piece but the last");
    bad[PH - 2] = 9;
    CHECK(!chat_parse(bad, PH + 1, &m), "nor a piece past its count");
    CHECK(!chat_parse(f[0], PH, &m), "nor a piece with no data");
    uint8_t noext[CHAT_HDR_LEN + 3] = { 0x12, 0, 0, 0, 0, 0, 0, 0, 0, 1, 'x' };
    CHECK(!chat_parse(noext, sizeof noext, &m), "nor a piece without its ext");
    uint8_t both[CHAT_HDR_LEN + 3] = { 0x17, 0, 0, 0, 0, 0xAD, 0x54, 0x84, 0, 1, 'x' };
    CHECK(!chat_parse(both, sizeof both, &m), "a piece and a report at once is neither");
    CHECK(CHAT_PIC_MAX == 22528 && CHAT_PIECES_MAX * CHAT_PIECE == CHAT_PIC_MAX, "a picture's most: %d bytes", CHAT_PIC_MAX);
}

static void test_conversations(void)
{
    const uint8_t car[3] = { 0xAD, 0x54, 0x84 }, grp[3] = { 0x6A, 0x11, 0xF0 };
    uint8_t b[CHAT_HDR_LEN + CHAT_EXT_LEN + CHAT_TEXT_MAX];
    chat_msg_t m = {}, r;
    m.mid = 77;
    m.text = "hi";
    m.textLen = 2;
    // the fleet's and a node's with no timer: no ext, as boards from before read them
    int n = chat_build(&m, b, sizeof b);
    CHECK(n == CHAT_HDR_LEN + 2 && b[0] == 0x10, "to the fleet, no timer: no ext (%02x)", b[0]);
    // a group's
    m.xk = CHAT_X_GRP;
    memcpy(m.to, grp, 3);
    n = chat_build(&m, b, sizeof b);
    CHECK(n == CHAT_HDR_LEN + CHAT_EXT_LEN + 2 && b[0] == 0x18 && b[CHAT_HDR_LEN] == CHAT_X_GRP, "a group's: EXT, GRP");
    CHECK(chat_parse(b, n, &r) && r.kind == CHAT_K_TEXT && chat_is_grp(&r) && memcmp(r.to, grp, 3) == 0 && r.textLen == 2 &&
              memcmp(r.text, "hi", 2) == 0,
          "read back: the group and the text");
    // a node's, timed
    m.xk = 0;
    m.flags = CHAT_F_DM;
    m.timer = 3;
    memcpy(m.to, car, 3);
    n = chat_build(&m, b, sizeof b);
    CHECK(chat_parse(b, n, &r) && (r.flags & CHAT_F_DM) && !chat_is_grp(&r) && r.timer == 3, "a node's, timed: read back");
    CHECK(chat_timer_s(3) == 3600 && chat_timer_s(1) == 30 && chat_timer_s(5) == 604800 && chat_timer_s(0) == 0 &&
              chat_timer_s(6) == 0,
          "the timers in seconds");
    // the longest text with ext still seals into the mesh's 250 bytes
    static char longest[CHAT_TEXT_MAX];
    memset(longest, 'a', sizeof longest);
    m.text = longest;
    m.textLen = CHAT_TEXT_MAX;
    n = chat_build(&m, b, sizeof b);
    CHECK(n == CHAT_HDR_LEN + CHAT_EXT_LEN + CHAT_TEXT_MAX && n + kMeshOverhead <= 250, "the longest, timed: %d sealed",
          n + kMeshOverhead);
    // a conversation's info: any bytes, carried
    const uint8_t info[] = { 1, 0, 7, 2, 3, 0xAD, 0x54, 0x84, 'c', 'r', 'e', 'w' };
    m.kind = CHAT_K_INFO;
    m.flags = 0;
    m.timer = 0;
    m.xk = CHAT_X_GRP;
    memcpy(m.to, grp, 3);
    m.text = (const char *)info;
    m.textLen = (int)sizeof info;
    n = chat_build(&m, b, sizeof b);
    CHECK(n && b[CHAT_HDR_LEN] == (CHAT_X_GRP | CHAT_X_INFO), "a group's info: GRP and INFO");
    CHECK(chat_parse(b, n, &r) && r.kind == CHAT_K_INFO && chat_is_grp(&r) && r.textLen == (int)sizeof info &&
              memcmp(r.text, info, sizeof info) == 0,
          "read back byte for byte");
    // refused: a node's and a group's at once, a timer past the last, a later kind, a report with ext
    m.kind = CHAT_K_TEXT;
    m.text = "x";
    m.textLen = 1;
    m.flags = CHAT_F_DM;
    CHECK(!chat_build(&m, b, sizeof b), "a node's and a group's at once is not built");
    m.flags = 0;
    m.xk = 0;
    m.timer = CHAT_TIMER_MAX + 1;
    CHECK(!chat_build(&m, b, sizeof b), "nor a timer past the last");
    uint8_t later[CHAT_HDR_LEN + CHAT_EXT_LEN + 1] = { 0x18, 1, 0, 0, 0, 0, 0, 0, 0x04, 0, 'x' };
    CHECK(!chat_parse(later, sizeof later, &r), "an ext kind this version does not know: not read");
    later[CHAT_HDR_LEN] = 0;
    later[CHAT_HDR_LEN + 1] = CHAT_TIMER_MAX + 1;
    CHECK(!chat_parse(later, sizeof later, &r), "nor a timer it does not know");
    later[0] = 0x19;
    later[CHAT_HDR_LEN] = CHAT_X_GRP;
    later[CHAT_HDR_LEN + 1] = 0;
    CHECK(!chat_parse(later, sizeof later, &r), "nor a node's and a group's at once");
    uint8_t rep[CHAT_HDR_LEN + CHAT_EXT_LEN + 1] = { 0x1D, 1, 0, 0, 0, 0xAD, 0x54, 0x84, 0, 0, 0 };
    CHECK(!chat_parse(rep, sizeof rep, &r), "nor a report with ext");
    uint8_t bare[CHAT_HDR_LEN + CHAT_EXT_LEN] = { 0x18, 1, 0, 0, 0, 0, 0, 0, 0, 1 };
    CHECK(!chat_parse(bare, sizeof bare, &r), "nor ext with nothing after it");
}

static void test_reports(void)
{
    const uint8_t car[3] = { 0xAD, 0x54, 0x84 };
    uint8_t b[CHAT_HDR_LEN + 1 + CHAT_BITS];
    chat_msg_t m;
    int n = chat_build_report(0xDEADBEEFu, car, 0, nullptr, b, sizeof b);
    CHECK(n == CHAT_HDR_LEN + 1 && b[0] == 0x15, "a text's receipt: 9 bytes, ACK and DM: %d %02x", n, b[0]);
    CHECK(chat_parse(b, n, &m) && m.kind == CHAT_K_REPORT && m.n == 0 && m.mid == 0xDEADBEEFu && memcmp(m.to, car, 3) == 0,
          "read back: to the sender, no pieces");
    uint8_t have[CHAT_BITS] = {};
    chat_bit_set(have, 0);
    chat_bit_set(have, 1);
    chat_bit_set(have, 3);
    have[0] |= 0xC0;                                   /* bits past 6: not sent */
    n = chat_build_report(9, car, 6, have, b, sizeof b);
    CHECK(n == CHAT_HDR_LEN + 2 && b[CHAT_HDR_LEN + 1] == 0x0B, "six pieces, three had: %02x", b[CHAT_HDR_LEN + 1]);
    CHECK(chat_parse(b, n, &m) && m.n == 6 && chat_bits_count(m.have, 6) == 3 && chat_bit(m.have, 3) && !chat_bit(m.have, 2),
          "which pieces, read back");
    b[CHAT_HDR_LEN + 1] |= 0x40;
    CHECK(!chat_parse(b, n, &m), "a bit past n is not a report");
    b[CHAT_HDR_LEN + 1] = 0x0B;
    CHECK(!chat_parse(b, n - 1, &m), "nor one short of its bitmap");
    b[0] = 0x14;
    CHECK(!chat_parse(b, n, &m), "nor one to everyone (a report goes to the sender)");
    // the pieces wanted, gathered from two reports
    uint8_t want[CHAT_BITS] = {}, h2[CHAT_BITS] = {};
    for (int i = 0; i < 6; ++i)
        if (i != 4) chat_bit_set(h2, i);
    int lack1 = chat_bits_want(want, have, 6), lack2 = chat_bits_want(want, h2, 6);
    CHECK(lack1 == 3 && lack2 == 1, "the first lacks 3, the second 1");
    CHECK(chat_bits_count(want, 6) == 3 && chat_bit(want, 2) && chat_bit(want, 4) && chat_bit(want, 5) && !chat_bit(want, 0),
          "sent again: 2, 4 and 5");
    // the most pieces
    uint8_t all[CHAT_BITS];
    memset(all, 0xFF, sizeof all);
    n = chat_build_report(1, car, CHAT_PIECES_MAX, all, b, sizeof b);
    CHECK(n == CHAT_HDR_LEN + 1 + CHAT_BITS && chat_parse(b, n, &m) && chat_bits_count(m.have, m.n) == CHAT_PIECES_MAX,
          "128 pieces, all had: the picture's receipt, %d bytes", n);
}

static void test_info(void)
{
    chat_info_t i = {}, r;
    const uint8_t car[3] = { 0xAD, 0x54, 0x84 }, recon[3] = { 0x49, 0x70, 0x9C }, woods[3] = { 0x8D, 0x04, 0xA8 };
    i.ver = 0x0102;
    i.icon = 7;
    i.colour = 3;
    i.timer = 4;
    i.n = 2;
    memcpy(i.members[0], car, 3);
    memcpy(i.members[1], recon, 3);
    const char *name = "north lot \xc3\xa9quipe";   /* "équipe": UTF-8 */
    i.name = name;
    i.nameLen = (int)strlen(name);
    uint8_t b[CHAT_TEXT_MAX];
    int n = chat_info_build(&i, b, sizeof b);
    CHECK(n == CHAT_INFO_HDR + 6 + (int)strlen(name), "a group's info: %d bytes", n);
    CHECK(chat_info_parse(b, n, &r) && r.ver == 0x0102 && r.icon == 7 && r.colour == 3 && r.timer == 4 && r.n == 2 &&
              r.nameLen == (int)strlen(name) && memcmp(r.name, name, r.nameLen) == 0,
          "read back");
    CHECK(chat_info_has(&r, car) && chat_info_has(&r, recon) && !chat_info_has(&r, woods), "who is in it");
    // the most: 16 members and a 48-byte name fit a frame
    chat_info_t big = {};
    big.n = CHAT_MEMBERS_MAX;
    static char nm[CHAT_NAME_MAX + 1];
    memset(nm, 'n', CHAT_NAME_MAX);
    big.name = nm;
    big.nameLen = CHAT_NAME_MAX;
    n = chat_info_build(&big, b, sizeof b);
    CHECK(n == CHAT_INFO_HDR + 3 * CHAT_MEMBERS_MAX + CHAT_NAME_MAX && n <= CHAT_TEXT_MAX, "16 members, a 48-byte name: %d", n);
    big.n = CHAT_MEMBERS_MAX + 1;
    CHECK(!chat_info_build(&big, b, sizeof b), "17 members: refused");
    big.n = 1;
    big.nameLen = CHAT_NAME_MAX + 1;
    CHECK(!chat_info_build(&big, b, sizeof b), "a name too long: refused");
    big.nameLen = 3;
    big.name = "a\xc3";
    CHECK(!chat_info_build(&big, b, sizeof b), "a name that is not UTF-8: refused");
    // read: short, a count past the bytes, a timer it does not know
    n = chat_info_build(&i, b, sizeof b);
    CHECK(!chat_info_parse(b, CHAT_INFO_HDR - 1, &r), "too short: not info");
    CHECK(!chat_info_parse(b, CHAT_INFO_HDR + 5, &r), "its members cut short: not info");
    b[4] = CHAT_TIMER_MAX + 1;
    CHECK(!chat_info_parse(b, n, &r), "a timer it does not know: not info");
    // the fleet's or a node's: no members, no name
    chat_info_t f = {};
    f.timer = 2;
    n = chat_info_build(&f, b, sizeof b);
    CHECK(n == CHAT_INFO_HDR && chat_info_parse(b, n, &r) && r.n == 0 && r.nameLen == 0 && r.timer == 2, "a timer alone");
}

static void say(const char *what, bool ok)
{
    CHECK(ok, "the vector %s", what);
}

static void test_keys(void)
{
    // the published vectors, as `chat selftest` runs them on a board
    CHECK(chat_crypto_selftest(say) == 0, "every vector");
    // two boards: each one's key pair, the same DM key at both ends, another pair's not it
    const uint8_t idA[3] = { 0x49, 0x70, 0x9C }, idB[3] = { 0xAD, 0x54, 0x84 }, idC[3] = { 0x8D, 0x04, 0xA8 };
    uint8_t skA[32], pkA[32], skB[32], pkB[32], skC[32], pkC[32], sAB[32], sBA[32], sCB[32], kA[32], kB[32], kC[32];
    chat_x25519_keygen(skA, pkA);
    chat_x25519_keygen(skB, pkB);
    chat_x25519_keygen(skC, pkC);
    CHECK(chat_x25519(sAB, skA, pkB) && chat_x25519(sBA, skB, pkA) && memcmp(sAB, sBA, 32) == 0, "the shared secret, both ends");
    chat_dm_key(kA, sAB, idA, idB);
    chat_dm_key(kB, sBA, idB, idA);
    CHECK(memcmp(kA, kB, 32) == 0, "the DM key, the ids either way round");
    chat_x25519(sCB, skC, pkB);
    chat_dm_key(kC, sCB, idC, idB);
    CHECK(memcmp(kC, kB, 32) != 0, "a third board's DM key with B is another");
    uint8_t zero[32] = {}, out[32];
    CHECK(!chat_x25519(out, skA, zero), "a public key of zeros is no key");
    // a DM sealed by A: B opens it; C (the fleet key alone) cannot; a changed byte or header refused
    chat_msg_t m = {}, r;
    m.flags = CHAT_F_DM;
    memcpy(m.to, idB, 3);
    m.mid = 0xC0FFEE01u;
    m.timer = 2;
    const char *text = "the gate code is 4471 \xf0\x9f\x91\x8d";   /* and an emoji: UTF-8, 4 bytes */
    m.text = text;
    m.textLen = (int)strlen(text);
    uint8_t f[CHAT_HDR_LEN + CHAT_EXT_LEN + 2 + CHAT_SALT_LEN + CHAT_TEXT_MAX + CHAT_TAG_LEN], plain[CHAT_TEXT_MAX];
    int n = chat_build_sealed(&m, kA, 0, idA, f, sizeof f);
    CHECK(n == CHAT_HDR_LEN + CHAT_EXT_LEN + CHAT_SALT_LEN + (int)strlen(text) + CHAT_TAG_LEN, "sealed: salt, text and tag (%d)", n);
    CHECK(memmem(f, n, "gate code", 9) == nullptr, "the text not to be read in the frame");
    CHECK(chat_parse(f, n, &r) && r.sealed && r.kind == CHAT_K_TEXT && (r.flags & CHAT_F_DM) && r.timer == 2, "read as a sealed DM");
    CHECK(chat_open(&r, kB, idA, plain) && r.textLen == (int)strlen(text) && memcmp(r.text, text, strlen(text)) == 0,
          "B opens it, byte for byte");
    chat_parse(f, n, &r);
    CHECK(!chat_open(&r, kC, idA, plain), "C cannot");
    chat_parse(f, n, &r);
    CHECK(!chat_open(&r, kB, idC, plain), "nor B when it claims to be from C");
    f[n - CHAT_TAG_LEN - 1] ^= 1;
    chat_parse(f, n, &r);
    CHECK(!chat_open(&r, kB, idA, plain), "a changed byte: refused");
    f[n - CHAT_TAG_LEN - 1] ^= 1;
    f[CHAT_HDR_LEN + 1] = 5;   /* the timer in the header changed on the way */
    chat_parse(f, n, &r);
    CHECK(!chat_open(&r, kB, idA, plain), "a changed header (its timer): refused");
    f[CHAT_HDR_LEN + 1] = 2;
    f[CHAT_HDR_LEN + CHAT_EXT_LEN] ^= 0x40;   /* the salt changed: another nonce */
    chat_parse(f, n, &r);
    CHECK(!chat_open(&r, kB, idA, plain), "a changed salt: refused");
    f[CHAT_HDR_LEN + CHAT_EXT_LEN] ^= 0x40;
    chat_parse(f, n, &r);
    CHECK(chat_open(&r, kB, idA, plain), "put back: opens again");
    // the same message sealed twice (a retry): a new salt each time, so never one nonce for two
    // ciphertexts, and both open
    uint8_t f2[sizeof f];
    int n2 = chat_build_sealed(&m, kA, 0, idA, f2, sizeof f2);
    CHECK(n2 == n && memcmp(f + CHAT_HDR_LEN + CHAT_EXT_LEN, f2 + CHAT_HDR_LEN + CHAT_EXT_LEN, CHAT_SALT_LEN) != 0 &&
              memcmp(f + CHAT_HDR_LEN + CHAT_EXT_LEN + CHAT_SALT_LEN, f2 + CHAT_HDR_LEN + CHAT_EXT_LEN + CHAT_SALT_LEN, n - 14) != 0,
          "sealed again: another salt, other bytes");
    CHECK(chat_parse(f2, n2, &r) && chat_open(&r, kB, idA, plain) && memcmp(r.text, text, strlen(text)) == 0, "and it opens too");
    // 100000 seals of one message: never the same salt twice (the generator's, not a counter's)
    {
        static uint32_t salts[100000];
        uint8_t fx[sizeof f];
        for (int i = 0; i < 100000; ++i) {
            chat_build_sealed(&m, kA, 0, idA, fx, sizeof fx);
            memcpy(&salts[i], fx + CHAT_HDR_LEN + CHAT_EXT_LEN, 4);
        }
        std::sort(salts, salts + 100000);
        int same = 0;
        for (int i = 1; i < 100000; ++i) same += salts[i] == salts[i - 1];
        // 32-bit salts: about 1.2 repeats are expected by chance (n*n / 2^33); 4 or more came about
        // one run in 30, 7 or more comes about one run in 4,000, while a stuck generator repeats thousands
        CHECK(same <= 6, "100000 salts: %d the same as another (about 1 by chance)", same);
    }
    // the longest text, sealed in a group with its epoch, still fits the mesh's 250 bytes
    static char longest[CHAT_TEXT_MAX];
    memset(longest, 'z', sizeof longest);
    const uint8_t grp[3] = { 0x6A, 0x11, 0xF0 };
    uint8_t gk[32];
    chat_random(gk, 32);
    chat_msg_t g = {};
    g.xk = CHAT_X_GRP;
    memcpy(g.to, grp, 3);
    g.mid = 7;
    g.text = longest;
    g.textLen = CHAT_TEXT_MAX;
    n = chat_build_sealed(&g, gk, 0x0102, idA, f, sizeof f);
    CHECK(n && n + kMeshOverhead <= 250, "the longest, sealed in a group: %d sealed again by the mesh", n + kMeshOverhead);
    CHECK(n + kMeshOverhead == 250, "exactly the mesh's 250 bytes: %d", n + kMeshOverhead);
    CHECK(chat_parse(f, n, &r) && chat_is_grp(&r) && r.epoch == 0x0102 && chat_open(&r, gk, idA, plain) && r.textLen == CHAT_TEXT_MAX,
          "read and opened: the group, its epoch");
    f[CHAT_HDR_LEN + CHAT_EXT_LEN] ^= 1;   /* the epoch changed on the way (it is in the AAD) */
    chat_parse(f, n, &r);
    CHECK(r.epoch == 0x0103 && !chat_open(&r, gk, idA, plain), "a changed epoch: refused");
    f[CHAT_HDR_LEN + CHAT_EXT_LEN] ^= 1;
    uint8_t gk2[32];
    chat_random(gk2, 32);
    chat_parse(f, n, &r);
    CHECK(!chat_open(&r, gk2, idA, plain), "another epoch's key: refused");
    // a picture's piece, sealed: its idx in the clear, its data not
    uint8_t data[CHAT_PIECE];
    for (int i = 0; i < CHAT_PIECE; ++i) data[i] = (uint8_t)(i * 3);
    chat_msg_t head = {};
    head.flags = CHAT_F_DM;
    memcpy(head.to, idB, 3);
    head.mid = 99;
    n = chat_build_piece_sealed(&head, kA, 0, idA, 3, 10, data, CHAT_PIECE, f, sizeof f);
    CHECK(n && n + kMeshOverhead <= 250, "a whole piece, sealed: %d", n + kMeshOverhead);
    CHECK(chat_parse(f, n, &r) && r.kind == CHAT_K_PIECE && r.sealed && r.idx == 3 && r.n == 10 && chat_open(&r, kB, idA, plain) &&
              memcmp(r.text, data, CHAT_PIECE) == 0,
          "a piece opened byte for byte");
    f[CHAT_HDR_LEN + CHAT_EXT_LEN + CHAT_SALT_LEN] = 4;   /* its idx changed: another piece's place */
    chat_parse(f, n, &r);
    CHECK(r.idx == 4 && !chat_open(&r, kB, idA, plain), "a piece moved to another place: refused");
    head.xk = CHAT_X_GRP;
    head.flags = 0;
    memcpy(head.to, grp, 3);
    n = chat_build_piece_sealed(&head, gk, 9, idA, 0, 1, data, CHAT_PIECE, f, sizeof f);
    CHECK(n && n + kMeshOverhead <= 250 && chat_parse(f, n, &r) && r.epoch == 9 && chat_open(&r, gk, idA, plain) &&
              memcmp(r.text, data, CHAT_PIECE) == 0,
          "a group's whole piece, sealed: %d", n + kMeshOverhead);
    // KEY frames: a board's keys (X25519 and its ML-KEM identity key's hash), a request; the X25519 key
    // alone (a board from before) still reads; a key with anything else is not one
    uint8_t khA[32], khB[32], khC[32];
    chat_random(khA, 32);
    chat_random(khB, 32);
    chat_random(khC, 32);
    n = chat_build_key(5, nullptr, pkA, khA, f, sizeof f);
    CHECK(n == CHAT_HDR_LEN + CHAT_EXT_LEN + CHAT_KEY_LEN && chat_parse(f, n, &r) && r.kind == CHAT_K_KEY && r.textLen == CHAT_KEY_LEN &&
              memcmp(r.text, pkA, 32) == 0 && memcmp(r.text + 32, khA, 32) == 0,
          "a board's keys, to all");
    CHECK(n + kMeshOverhead <= 250, "a KEY frame within a mesh frame: %d", n + kMeshOverhead);
    n = chat_build_key(5, nullptr, pkA, nullptr, f, sizeof f);
    CHECK(chat_parse(f, n, &r) && r.kind == CHAT_K_KEY && r.textLen == CHAT_KEY_OLD && memcmp(r.text, pkA, 32) == 0,
          "the X25519 key alone (as a board from before says it)");
    n = chat_build_key(6, idB, nullptr, nullptr, f, sizeof f);
    CHECK(chat_parse(f, n, &r) && r.kind == CHAT_K_KEY && r.textLen == 0 && (r.flags & CHAT_F_DM) && memcmp(r.to, idB, 3) == 0,
          "a request for B's key");
    f[CHAT_HDR_LEN] |= CHAT_X_GRP;
    CHECK(!chat_parse(f, n, &r), "a key with a group's bit: not one");
    n = chat_build_key(5, nullptr, pkA, khA, f, sizeof f);
    CHECK(!chat_parse(f, n - 1, &r) && !chat_parse(f, n - 31, &r), "a KEY of another length: not one");
    // trust on first use: the first keys kept, the same again nothing, different ones aside (not
    // used) until trusted
    static chat_peers_t t;
    memset(&t, 0, sizeof t);
    CHECK(chat_peer_heard(&t, idB, pkB, khB) == 1 && chat_peer_key(&t, idB) && memcmp(chat_peer_key(&t, idB), pkB, 32) == 0 &&
              chat_peer_find(&t, idB)->hasKh && memcmp(chat_peer_find(&t, idB)->kh, khB, 32) == 0 && !chat_peer_find(&t, idB)->saidOld,
          "B's keys kept");
    CHECK(chat_peer_heard(&t, idB, pkB, khB) == 0, "the same again: nothing new");
    CHECK(chat_peer_heard(&t, idB, pkB, nullptr) == 0 && chat_peer_find(&t, idB)->hasKh && !chat_peer_find(&t, idB)->saidOld,
          "its X25519 key alone (older firmware put back): the hash kept, nothing new");
    CHECK(chat_peer_heard(&t, idB, pkC, khC) == -1 && memcmp(chat_peer_key(&t, idB), pkB, 32) == 0,
          "different ones: a change kept aside, the keys first heard still used (a forged key cuts nothing off)");
    CHECK(chat_peer_heard(&t, idB, pkC, khC) == 0, "the same change again: nothing new (nothing to save)");
    CHECK(chat_peer_heard(&t, idB, pkB, khB) == 0 && chat_peer_find(&t, idB)->changed, "the kept keys said again: the change still waits");
    CHECK(chat_peer_heard(&t, idB, pkB, khC) == -1 && memcmp(chat_peer_find(&t, idB)->kh, khB, 32) == 0 &&
              memcmp(chat_peer_find(&t, idB)->nextKh, khC, 32) == 0,
          "the same X25519 key with another identity key: a change, the hash kept still used");
    chat_peer_heard(&t, idB, pkC, khC);
    uint8_t fpB[8], fpC[8], fpC0[8], skD[32], pkD[32];
    chat_key_fp(fpB, pkB, khB);
    chat_key_fp(fpC, pkC, khC);
    chat_key_fp(fpC0, pkC, nullptr);
    CHECK(memcmp(fpC, fpC0, 8) != 0, "the safety code covers the identity key's hash");
    CHECK(!chat_peer_trust(&t, idB, fpB), "trusting with another key's fingerprint: refused");
    CHECK(!chat_peer_trust(&t, idB, fpC0), "trusting with the X25519 key's alone: refused");
    chat_x25519_keygen(skD, pkD);
    CHECK(chat_peer_heard(&t, idB, pkD, khC) == -1, "another change heard after the code was shown");
    CHECK(!chat_peer_trust(&t, idB, fpC), "the code shown was C's: D's change is not trusted with it");
    chat_peer_heard(&t, idB, pkC, khC);
    CHECK(chat_peer_trust(&t, idB, fpC) && memcmp(chat_peer_key(&t, idB), pkC, 32) == 0 && memcmp(chat_peer_find(&t, idB)->kh, khC, 32) == 0,
          "trusted with its own fingerprint: the new ones kept");
    CHECK(!chat_peer_trust(&t, idB, fpC), "nothing more to trust");
    // a board from before (its KEY without the hash): kept, said to be from before; its hash heard
    // later (the board updated) kept with the X25519 key, nothing more to trust
    uint8_t idO[3] = { 0x0E, 0x0E, 0x01 };
    CHECK(chat_peer_heard(&t, idO, pkD, nullptr) == 1 && !chat_peer_find(&t, idO)->hasKh && chat_peer_find(&t, idO)->saidOld,
          "a board from before: kept, from before");
    CHECK(chat_peer_heard(&t, idO, pkD, nullptr) == 0 && chat_peer_find(&t, idO)->saidOld, "from before again: nothing new");
    CHECK(chat_peer_heard(&t, idO, pkD, khA) == 2 && chat_peer_find(&t, idO)->hasKh && !chat_peer_find(&t, idO)->saidOld &&
              !chat_peer_find(&t, idO)->changed && memcmp(chat_peer_find(&t, idO)->kh, khA, 32) == 0,
          "updated: its hash kept with its X25519 key");
    CHECK(chat_peer_heard(&t, idO, pkD, khA) == 0, "updated, said again: nothing new");
    CHECK(chat_peer_heard(&t, idO, pkD, nullptr) == 0 && !chat_peer_find(&t, idO)->saidOld, "rolled back after: the hash kept");
    // full: no new node, and a key kept never pushed out (a flood of made-up ids cannot have B's
    // key heard "first" again)
    for (int i = 0; i < CHAT_PEERS + 8; ++i) {
        uint8_t id[3] = { 0xEE, 0x00, (uint8_t)i }, k[32];
        chat_random(k, 32);
        chat_peer_heard(&t, id, k, khA);
    }
    CHECK(chat_peer_find(&t, idB) && memcmp(chat_peer_key(&t, idB), pkC, 32) == 0, "B's key kept through the flood");
    uint8_t idN[3] = { 0x12, 0x34, 0x56 };
    CHECK(chat_peer_heard(&t, idN, pkD, khA) == -2 && !chat_peer_find(&t, idN), "full: a new node is not kept");
    // a box: the group's key for B, sealed under A and B's DM key; only B opens it
    uint8_t g2[3], k2[32];
    uint16_t ep = 0;
    n = chat_build_box(11, idB, kA, idA, grp, 0x0203, gk, f, sizeof f);
    CHECK(n == CHAT_HDR_LEN + CHAT_EXT_LEN + CHAT_SALT_LEN + CHAT_BOX_LEN + CHAT_TAG_LEN && memmem(f, n, gk, 8) == nullptr,
          "a box: the key not in the clear");
    CHECK(chat_parse(f, n, &r) && r.kind == CHAT_K_BOX && chat_open_box(&r, kB, idA, g2, &ep, k2) && memcmp(g2, grp, 3) == 0 &&
              ep == 0x0203 && memcmp(k2, gk, 32) == 0,
          "B opens it: the group, its epoch, its key");
    chat_parse(f, n, &r);
    CHECK(!chat_open_box(&r, kC, idA, g2, &ep, k2), "C cannot");
    f[0] &= (uint8_t)~CHAT_F_DM;
    CHECK(!chat_parse(f, n, &r), "a box to everyone is not one");
    uint8_t fp1[8], fp2[8];
    chat_key_fp(fp1, pkA, khA);
    chat_key_fp(fp2, pkB, khA);
    CHECK(memcmp(fp1, fp2, 8) != 0, "two keys, two fingerprints");
    chat_key_fp(fp2, pkA, khB);
    CHECK(memcmp(fp1, fp2, 8) != 0, "two identity keys, two fingerprints");
}

/* TALK's voice in a conversation sealed (chat_voice_*): the header and a group's epoch in the
 * clear and bound in, the voice sealed, a tag of 96 bits; under the conversation key's own voice key */
static void test_voice(void)
{
    uint8_t key[32], key2[32], vk[32], vk2[32], plain[200], out[256], back[256];
    const uint8_t A[3] = { 0xAA, 0x00, 0x01 }, B[3] = { 0xBB, 0x00, 0x02 }, G[3] = { 0x6A, 0x11, 0xF0 };
    for (int i = 0; i < 32; ++i) key[i] = (uint8_t)(i + 1), key2[i] = (uint8_t)(255 - i);
    chat_voice_key(key, vk);
    chat_voice_key(key2, vk2);
    CHECK(memcmp(vk, key, 32) && memcmp(vk, vk2, 32), "a voice key: not the conversation's key, and one for each key");
    uint8_t vkAgain[32];
    chat_voice_key(key, vkAgain);
    CHECK(!memcmp(vk, vkAgain, 32), "the same key, the same voice key (both ends work it out)");
    /* a whole frame: the 9-byte header, the ADPCM state 3, 160 bytes of samples */
    plain[0] = 2 << 4 | 1;
    plain[1] = 0x41;
    plain[2] = 0x03;
    plain[3] = 0x02;
    plain[4] = 0;
    plain[5] = CHAT_VOICE_DM;
    memcpy(plain + 6, B, 3);
    for (int i = 9; i < 172; ++i) plain[i] = (uint8_t)(i * 31);
    const uint8_t salt[4] = { 1, 2, 3, 4 };
    int n = chat_voice_seal(vk, A, plain, 172, 0, salt, out, sizeof out);
    CHECK(n == 172 + 4 + 12 && n == 188, "a direct message's whole frame sealed: %d bytes", n);
    CHECK(!memcmp(out, plain, 9) && !memcmp(out + 9, salt, 4), "its header and salt in the clear, in that order");
    CHECK(memcmp(out + 13, plain + 9, 163) != 0, "the voice is not");
    int m = chat_voice_open(vk, A, out, n, back, sizeof back);
    CHECK(m == 172 && !memcmp(back, plain, 172), "opened by the other end: the plain body back");
    uint8_t ck = 0, to[3] = { 0, 0, 0 };
    uint16_t ep = 9;
    CHECK(chat_voice_peek(out, n, &ck, to, &ep) && ck == CHAT_VOICE_DM && !memcmp(to, B, 3) && ep == 0, "its header read without the key");
    CHECK(chat_voice_open(vk2, A, out, n, back, sizeof back) == 0, "another conversation's key: not opened");
    CHECK(chat_voice_open(key, A, out, n, back, sizeof back) == 0, "the conversation key itself: not opened");
    CHECK(chat_voice_open(vk, B, out, n, back, sizeof back) == 0, "claimed by another sender: not opened");
    for (int at : { 1, 2, 5, 7, 10, 20, n - 1 }) {
        uint8_t t[256];
        memcpy(t, out, (size_t)n);
        t[at] ^= 0x10;
        CHECK(chat_voice_open(vk, A, t, n, back, sizeof back) == 0, "byte %d changed: not opened", at);
    }
    CHECK(chat_voice_open(vk, A, out, n, back, 171) == 0, "nor into too small a buffer");
    CHECK(chat_voice_open(vk, A, out, 9 + 4 + 11, back, sizeof back) == 0, "cut short: not one");
    uint8_t out2[256];
    int n2 = chat_voice_seal(vk, A, plain, 172, 0, nullptr, out2, sizeof out2);
    CHECK(n2 == n && memcmp(out2 + 9, out + 9, n - 9) != 0, "its own random salt: the same frame sealed twice is not the same bytes");
    /* a group's: its key's epoch after the header */
    plain[5] = CHAT_VOICE_GRP;
    memcpy(plain + 6, G, 3);
    n = chat_voice_seal(vk, A, plain, 172, 0x0102, salt, out, sizeof out);
    CHECK(n == 190 && out[9] == 0x02 && out[10] == 0x01, "a group's whole frame: %d bytes, its epoch after the header", n);
    CHECK(n + 42 <= 250, "sealed again by the mesh: %d bytes on the air (ESP-NOW's 250)", n + 42);
    CHECK(chat_voice_peek(out, n, &ck, to, &ep) && ck == CHAT_VOICE_GRP && !memcmp(to, G, 3) && ep == 0x0102, "a group's header read");
    CHECK(chat_voice_open(vk, A, out, n, back, sizeof back) == 172 && !memcmp(back, plain, 172), "opened");
    out[9] ^= 1;
    CHECK(chat_voice_open(vk, A, out, n, back, sizeof back) == 0, "its epoch changed: not opened (bound in)");
    /* what is not one */
    plain[0] = 1 << 4 | 1;
    CHECK(chat_voice_seal(vk, A, plain, 172, 0, salt, out, sizeof out) == 0, "a version 1 body is not sealed so");
    plain[0] = 2 << 4 | 1;
    plain[5] = 0;
    CHECK(chat_voice_seal(vk, A, plain, 172, 0, salt, out, sizeof out) == 0, "nor a conversation of no kind");
    plain[5] = CHAT_VOICE_DM;
    CHECK(chat_voice_seal(vk, A, plain, 172, 0, salt, out, 187) == 0, "nor into too small a buffer");
    CHECK(!chat_voice_peek(out, 8, &ck, to, &ep), "a header cut short");
    /* an END alone: the ADPCM state and nothing more */
    n = chat_voice_seal(vk, A, plain, 12, 0, salt, out, sizeof out);
    CHECK(n == 12 + 4 + 12 && chat_voice_open(vk, A, out, n, back, sizeof back) == 12, "an END alone: %d bytes", n);
}

int main(void)
{
    test_message();
    test_copies();
    test_json();
    test_pictures();
    test_reports();
    test_conversations();
    test_info();
    test_keys();
    test_voice();
    printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
