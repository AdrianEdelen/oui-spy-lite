// Host test of btle_ll.h: a Bluetooth advertising packet as a capture file keeps it (link type
// 256), put back together from a scan's report. The checksums below are Wireshark's own: it finds
// no fault in these records with the radio's word for them taken out (tshark 4, 2026-12-11).
//
//   c++ -std=gnu++17 -I lib/oui_mesh/src test/host/btle_ll_test.cpp (test/host/run_tests.sh)
#include <stdio.h>
#include <string.h>

#include <vector>

#include "btle_ll.h"

static int fails, checks;
#define CHECK(c)                                                         \
    do {                                                                 \
        checks++;                                                        \
        if (!(c)) {                                                      \
            fails++;                                                     \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);          \
        }                                                                \
    } while (0)

static const uint8_t kAddr[6] = { 0x55, 0x44, 0x33, 0x22, 0x11, 0xC0 };   /* C0:11:22:33:44:55, as it goes out */

/* The whole record, as rb_capture.cpp writes it. */
static std::vector<uint8_t> whole(const btle_rec_t &r, const uint8_t *d)
{
    std::vector<uint8_t> v(r.pre, r.pre + BTLE_PRE);
    v.insert(v.end(), d, d + (r.cap - BTLE_PRE - r.ncrc));
    v.insert(v.end(), r.crc, r.crc + r.ncrc);
    return v;
}

/* The checksum as Wireshark shows it: its first bit on the air the highest. */
static uint32_t crcOf(const btle_rec_t &r)
{
    uint32_t v = 0;
    for (int i = 0; i < 24; i++) v = v << 1 | (r.crc[i / 8] >> i % 8 & 1);
    return v;
}

int main()
{
    const uint8_t adv[] = { 2, 1, 6, 5, 9, 'T', 'E', 'S', 'T' }, rsp[] = { 7, 9, 'M', 'A', 'D', 'E', 'U', 'P' };
    uint8_t full[31];
    for (int i = 0; i < 31; i++) full[i] = (uint8_t)(i * 37);
    full[0] = 30, full[1] = 0xFF;
    btle_rec_t r;

    /* an advert of a random address: the signal, the access address twice, the kind with the
     * random bit, the length, the sender, the data, the checksum */
    btle_rec(&r, kAddr, true, 0, -41, adv, sizeof adv);
    auto v = whole(r, adv);
    const uint8_t want[] = { 0, (uint8_t)-41, 0, 0, 0xD6, 0xBE, 0x89, 0x8E, 0x13, 0x0C, 0xD6, 0xBE, 0x89, 0x8E, 0x40, 15,
                             0x55, 0x44, 0x33, 0x22, 0x11, 0xC0, 2, 1, 6, 5, 9, 'T', 'E', 'S', 'T', 0x29, 0xD5, 0x06 };
    CHECK(v.size() == sizeof want && !memcmp(v.data(), want, sizeof want));
    CHECK(r.cap == sizeof want && r.orig == r.cap);
    CHECK(crcOf(r) == 0x94AB60);

    /* the other kinds, as the air has them, and their checksums */
    btle_rec(&r, kAddr, true, 2, -63, adv, sizeof adv);
    CHECK(r.pre[14] == 0x46 && crcOf(r) == 0xA0BA31);          /* ADV_SCAN_IND */
    btle_rec(&r, kAddr, false, 3, -74, full, 31);
    CHECK(r.pre[14] == 0x02 && r.pre[15] == 37 && crcOf(r) == 0x1B37C2);   /* ADV_NONCONN_IND, a public address, 31 bytes */
    CHECK(r.cap == BTLE_PRE + 31 + 3);
    btle_rec(&r, kAddr, true, 4, -85, rsp, sizeof rsp);
    CHECK(r.pre[14] == 0x44 && crcOf(r) == 0xE5EFC7);          /* SCAN_RSP */
    CHECK(r.pre[1] == (uint8_t)-85);
    btle_rec(&r, kAddr, true, 0, -96, nullptr, 0);             /* no data at all */
    CHECK(r.pre[15] == 6 && crcOf(r) == 0xA6FB56 && r.cap == BTLE_PRE + 3 && r.orig == r.cap);

    /* a directed advert: the report doesn't say whom it is for, so the record stops after its
     * sender and says the packet was longer; any data a report came with is not the packet's */
    for (uint8_t n : { (uint8_t)0, (uint8_t)9 }) {
        btle_rec(&r, kAddr, false, BTLE_EVT_DIRECT, -52, n ? adv : nullptr, n);
        CHECK(r.pre[14] == 0x01 && r.pre[15] == 12);
        CHECK(r.cap == BTLE_PRE && r.orig == BTLE_PRE + 6 + 3 && r.ncrc == 0);
    }

    /* a kind no report has: an advert */
    CHECK(btle_kind(5) == 0 && btle_kind(255) == 0);
    CHECK(!strcmp(btle_name(0), "adv") && !strcmp(btle_name(3), "adv") && !strcmp(btle_name(4), "scan-rsp"));

    /* the longest a length byte holds */
    std::vector<uint8_t> big(249, 0x5A);
    btle_rec(&r, kAddr, true, 3, -90, big.data(), 249);
    CHECK(r.pre[15] == 255 && r.cap == BTLE_PRE + 249 + 3);

    /* the checksum taken in pieces is the whole one's; one changed bit anywhere changes it */
    uint32_t all = btle_crc24(BTLE_CRC_START, full, 31);
    CHECK(btle_crc24(btle_crc24(BTLE_CRC_START, full, 11), full + 11, 20) == all && all <= 0xFFFFFF);
    for (int i = 0; i < 31 * 8; i++) {
        full[i / 8] ^= (uint8_t)(1 << i % 8);
        CHECK(btle_crc24(BTLE_CRC_START, full, 31) != all);
        full[i / 8] ^= (uint8_t)(1 << i % 8);
    }

    printf("%d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
