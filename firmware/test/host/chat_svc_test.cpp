/* chat_svc_test.cpp - CHAT's service on the host: chat.cpp as it is, built over small stand-ins
 * for the Arduino core, NVS, SPIFFS and the mesh (test/host/chat_stub), as board B. The other
 * boards are played with chat_core and chat_pq.c: their frames built and sealed as a board's would
 * be, their DMs' post-quantum keys made with B over the mesh as chat.cpp makes them (ahead of time,
 * the lower id first); a board "from before" has no ML-KEM and never answers an exchange. Each
 * scenario runs in a process of its own (a board's state from its start).
 *
 *   happy        keys made ahead of time; DMs both ways at once, under them (never X25519 alone); a
 *                group made by B's app (its boxes at once, its info after them), a message in it; a
 *                member's leave makes the key stale: B's next message a new key
 *   oldapp       an app from before keys (no "!", never asks `chat keys`): every DM and group message
 *                sealed all the same, a DM to a board whose key is not here refused (asked for), a
 *                group's info makes a key; the fleet's room as before
 *   identity     made once, kept in NVS and SPIFFS; with NVS full, SPIFFS keeps it; read back the same; the
 *                ML-KEM identity's seed kept in NVS, SPIFFS and the keys' trailer, B's KEY says its hash
 *   pqid         the seed and the boards' identity hashes read back from the trailer (a seed lost put back);
 *                a board's hash not kept: its KEY asked for, then a key of their own
 *   upgrade      a copy of the keys from firmware before identity keys: an identity made and kept, each
 *                board's hash asked for over the mesh
 *   unpack       the newer copy cut short: the older one read; both cut: the identity kept; a save cut
 *                between its new file and the rename: the new file read
 *   evict        a flood of made-up ids never pushes a kept key out; a forged key for a node is a
 *                change, said, never boxed to; its board makes no key of their own with B
 *   forged       a forged key cuts no DM off; the same change again writes nothing; trusted only
 *                with the fingerprint its safety code showed; then a new key of their own over it
 *   removed      one taken out of a group: its info under the old key never applied, its box never
 *                taken, B's next message out of its reach
 *   preempt      a box from a board for a group B is not in: a candidate only; the real invitation
 *                (its sender's box and info) taken
 *   oldkey       a member taken out, B missed the new key: B makes one before it seals again
 *   race         a removal and an addition crossing: B makes a new key, never boxes it to the one out
 *   rejoin       after a leave, a box is only a candidate
 *   grpevict     boxes for made-up groups push none of B's groups out, write nothing
 *   picmerge     a group's piece claiming a DM picture's sender and number is not of that picture
 *   replay       unsealed frames cannot push a sealed message out of the copies' cache
 *   pendflush    sealed frames of others' groups cannot push B's waiting message out
 *   pendage      a waiting message keeps its own time: gone after 20 s, kicks or not
 *   keyq         key requests from made-up ids never take the frames B's own message needs
 *   receipt      a receipt from a node the message was not for ends nothing
 *   copies       a text's copies against a board that scans (it hears the mesh only on its visits,
 *                radio_share.h): one lands in its next visit at every phase of them, within 1.3 s
 *                (the copies at 0, 0.5 and 1.5 s missed on about half the phases); the receipt of
 *                the one it is for ends them; the fleet's, everyone's heard now
 *   x25519       two X25519s a pass at most for what comes in, once a node; none for retries
 *                while the frames are full
 *   voice        overs in a DM under the voice key of its post-quantum key (never X25519's alone),
 *                in a group under its key's; a board from before: refused (-2)
 *   pq           keys made ahead of time: a picture's pieces, texts and overs at once, under them; the
 *                app told (CHATKEY "pq", `chat pq`); B keeps that P has ML-KEM; P's restart heard on
 *                the mesh: B's keys gone at once, new ones made with nothing waiting; one not heard:
 *                B's message read on its retry under a new key
 *   pqknown      B restarted knowing a board has ML-KEM, that board away: nothing for it (a text
 *                given up after 45 s with a CHATNOTE "late", overs refused, its group box never
 *                sent), exchanges rationed, a new group's info held 10 s at most for its box;
 *                `chat pq forget`: asked, no answer, given up at once ("noanswer")
 *   old          a board from before ML-KEM: asked once ahead of time, nothing ever goes to it
 *                (CHATNOTE "noanswer" for a text and a picture, an over refused), what it sends
 *                under X25519 alone not taken (CHATNOTE "old", once in a while), asked again after
 *                it restarts; updated, a key of their own and its DMs go
 *   oldgroup     group keys kept from before post-quantum keys: never seal or open; a new key, boxed
 *                under post-quantum keys, before B's next message or over; a leave under one: nothing
 *                sent, B out of it alone
 *   unsealed     unsealed DMs and invitations: never taken (said as a board from before); the
 *                fleet's room as always
 *   fuzz         mutated and random frames (address and UB sanitizers on)
 */
#include <Arduino.h>
#include <Preferences.h>
#include <SPIFFS.h>
#include <mbedtls/base64.h>

#include <algorithm>
#include <functional>
#include <map>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

#include "chat.h"
#include "chat_core.h"
#include "chat_crypto.h"
#include "chat_pq.h"
#include "mesh.h"
#include "../../lib/oui_mesh/src/radio_share.h"   /* a scanning board's visits to the mesh's channel */

std::map<std::string, std::vector<uint8_t>> g_nvs, g_fs;
int g_nvsWrites, g_fsWrites;
bool g_nvsFull;
SPIFFSFS SPIFFS;
HostSerial Serial;
extern "C" int g_chat_x25519_calls;

static int g_pass, g_fail;
#define CHECK(c, ...)                                                                                                                      \
    do {                                                                                                                                   \
        if (c) {                                                                                                                           \
            g_pass++;                                                                                                                      \
        } else {                                                                                                                           \
            g_fail++;                                                                                                                      \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                                                                                    \
            printf(__VA_ARGS__);                                                                                                           \
            printf("\n");                                                                                                                  \
        }                                                                                                                                  \
    } while (0)

static uint32_t g_now = 1000;
uint32_t millis() { return g_now; }
uint32_t micros() { return g_now * 1000u; }
static uint8_t g_self[3] = { 0xB0, 0xB0, 0x01 };
static std::vector<std::vector<uint8_t>> g_sent;
static std::vector<uint32_t> g_sentAt;   /* when each of g_sent went */
static std::vector<std::string> g_lines;
static bool g_sendOk = true;

size_t HostSerial::printf(const char *fmt, ...)
{
    char b[4096];
    va_list a;
    va_start(a, fmt);
    int n = vsnprintf(b, sizeof b, fmt, a);
    va_end(a);
    g_lines.push_back(std::string(b, n > 0 ? (size_t)n : 0));
    return (size_t)n;
}
size_t HostSerial::println(const char *s)
{
    g_lines.push_back(std::string(s) + "\n");
    return strlen(s);
}
size_t HostSerial::write(const uint8_t *b, size_t n)
{
    g_lines.push_back(std::string((const char *)b, n));
    return n;
}
void meshHoldRadio(uint32_t) {}
void meshSelfId(uint8_t out[3]) { memcpy(out, g_self, 3); }
int8_t meshRxRssi() { return -50; }
bool meshSendChat(const uint8_t *body, uint8_t len, uint8_t)
{
    if (!g_sendOk) return false;
    g_sent.emplace_back(body, body + len);
    g_sentAt.push_back(g_now);
    return true;
}
bool meshDirectRange(const uint8_t *, uint32_t) { return true; }
static uint8_t g_nodes = 1;   /* the mesh's nodes heard now (meshNodeCount) */
uint8_t meshNodeCount() { return g_nodes; }
void rb_out_usb_line(const char *p, const char *t, size_t n) { g_lines.push_back(std::string(p) + std::string(t, n) + "\n"); }
size_t rb_out_usb_room(void) { return 100000; }
bool rb_pace_up(uint8_t) { return false; }
bool rb_pace_room(uint8_t, size_t) { return true; }
bool talk_mesh_up(void) { return true; }
void talk_chirp_chat(void) {}
bool talk_voice_air(void) { return false; }

/* ---- the other boards: each with ML-KEM (chat_pq.c run as chat.cpp runs it: its exchange frames
 * to and from B every pass, its own keys made ahead of time), unless made as a board from before
 * (no ML-KEM: it never answers an exchange) ---- */
struct Sim {
    uint8_t id[3], sk[32], pk[32];
    uint8_t seed[MLKEM768_SEED], kh[32];     /* its ML-KEM identity (kept in its flash), its key's hash */
    chat_pq_t *t;                            /* null: a board from before ML-KEM */
    std::vector<std::vector<uint8_t>> out;   /* its exchange frames for B, heard on the next pass */
    size_t seen;                             /* B's frames looked at so far */
    bool away, knowsB, heard;                /* knowsB: what its host keeps (B answered once); heard: B's
                                              * mesh hears it (it said its key) */
    bool haveK0;
    uint8_t k0[32];
    bool answers;                            /* it answers B's requests for its KEY (as a board does) */
};
struct Board {
    uint8_t id[3], sk[32], pk[32];
    Sim *s;
};
static std::vector<Sim *> g_sims;
static uint8_t g_pkB[32], g_khB[32];
static bool g_khBHave;
static bool is_kex(const std::vector<uint8_t> &f)
{
    return f.size() > CHAT_HDR_LEN && (f[0] >> 4) == CHAT_WIRE_VER && (f[0] & CHAT_F_EXT) && (f[CHAT_HDR_LEN] & CHAT_X_KEX);
}
/* me's X25519 DM key with B (as the id myId: another board claiming it), K0 */
static void k0key(const Board &me, const uint8_t *myId, uint8_t key[32])
{
    uint8_t s[32];
    chat_x25519(s, me.sk, g_pkB);
    chat_dm_key(key, s, myId, g_self);
}
static int sim_k0(void *ctx, const uint8_t peer[3], uint8_t key[32], bool)
{
    Sim *s = (Sim *)ctx;
    if (memcmp(peer, g_self, 3) != 0) return 0;
    if (!s->haveK0) {   /* (worked out once, as chat.cpp keeps it: the X25519s counted are B's) */
        uint8_t sh[32];
        chat_x25519(sh, s->sk, g_pkB);
        chat_dm_key(s->k0, sh, s->id, g_self);
        s->haveK0 = true;
    }
    memcpy(key, s->k0, 32);
    return 1;
}
static int sim_kh(void *, const uint8_t peer[3], uint8_t kh[32])
{
    if (memcmp(peer, g_self, 3) != 0 || !g_khBHave) return 0;   /* (B's KEY, with its hash, heard) */
    memcpy(kh, g_khB, 32);
    return 1;
}
static bool sim_send(void *ctx, const uint8_t *, const uint8_t *f, int len)
{
    ((Sim *)ctx)->out.emplace_back(f, f + len);
    return true;
}
static void sim_changed(void *ctx, const uint8_t *, int, bool capable)
{
    Sim *s = (Sim *)ctx;
    s->knowsB = s->knowsB || capable;
}
static bool sim_known(void *ctx, const uint8_t *) { return ((Sim *)ctx)->knowsB; }
/* s starts (again: its keys of conversations' own gone, what its host keeps in flash kept), with
 * ML-KEM from then on (a board from before: updated) */
static void sim_boot(Sim *s)
{
    free(s->t);
    s->t = (chat_pq_t *)calloc(1, sizeof(chat_pq_t));
    chat_pq_io_t io = { s, sim_k0, sim_kh, sim_send, sim_changed, sim_known, nullptr };
    chat_pq_init(s->t, &io, s->id);
    chat_pq_set_identity(s->t, s->seed);
    memcpy(s->kh, chat_pq_identity_hash(s->t), 32);
    s->out.clear();
    s->seen = g_sent.size();
}
static Board board_of(Sim *s)
{
    Board x;
    memcpy(x.id, s->id, 3);
    memcpy(x.sk, s->sk, 32);
    memcpy(x.pk, s->pk, 32);
    x.s = s;
    return x;
}
/* a board (mlkem false: one from before ML-KEM) */
static Board mk(uint8_t a, uint8_t b, uint8_t c, bool mlkem = true)
{
    Sim *s = new Sim();
    s->id[0] = a, s->id[1] = b, s->id[2] = c;
    chat_x25519_keygen(s->sk, s->pk);
    chat_random(s->seed, sizeof s->seed);
    if (mlkem) sim_boot(s);
    g_sims.push_back(s);
    return board_of(s);
}
/* another board claiming id with its own key (k's), heard on B's mesh as id */
static Board mk_as(const uint8_t id[3], const Board &k)
{
    Sim *s = new Sim();
    memcpy(s->id, id, 3);
    memcpy(s->sk, k.sk, 32);
    memcpy(s->pk, k.pk, 32);
    memcpy(s->seed, k.s->seed, sizeof s->seed);   /* (k's keys, both) */
    sim_boot(s);
    s->heard = true;
    g_sims.push_back(s);
    return board_of(s);
}
/* x's board with a new identity key (k's): everything of its own made again */
static Board sim_rekey(const Board &x, const Board &k)
{
    Sim *s = x.s;
    memcpy(s->sk, k.sk, 32);
    memcpy(s->pk, k.pk, 32);
    memcpy(s->seed, k.s->seed, sizeof s->seed);
    s->haveK0 = false;
    s->knowsB = false;
    sim_boot(s);
    return board_of(s);
}
bool meshNodeHeard(const uint8_t *id, uint32_t)
{
    for (Sim *s : g_sims)
        if (s->heard && !s->away && !memcmp(s->id, id, 3)) return true;
    return false;
}
/* the other boards' own work every pass: B's exchange frames for each, its service, its keys with B
 * made ahead of time (as chat.cpp's prekey_service), its frames to B */
static void send_key(const uint8_t from[3], const uint8_t pk[32]);
static size_t g_keySeen;
static void sims_tick(void)
{
    for (; g_keySeen < g_sent.size(); ++g_keySeen) {   /* B's KEY, heard on the air: its keys (as each board's host keeps them) */
        chat_msg_t m;
        const auto &f = g_sent[g_keySeen];
        if (chat_parse(f.data(), (int)f.size(), &m) && m.kind == CHAT_K_KEY && m.textLen == CHAT_KEY_LEN) {
            memcpy(g_pkB, m.text, 32);
            memcpy(g_khB, m.text + 32, 32);
            g_khBHave = true;
        }
    }
    for (Sim *s : g_sims) {
        if (s->away) {   /* (away: B's frames go unanswered) */
            s->seen = g_sent.size();
            s->out.clear();
            continue;
        }
        bool ask = false;
        for (; s->seen < g_sent.size(); ++s->seen) {
            const auto &f = g_sent[s->seen];
            chat_msg_t m;
            if (is_kex(f)) {
                if (s->t) chat_pq_in(s->t, g_self, f.data(), (int)f.size(), g_now);
            } else if (s->answers && chat_parse(f.data(), (int)f.size(), &m) && m.kind == CHAT_K_KEY && m.textLen == 0 &&
                       (!(m.flags & CHAT_F_DM) || !memcmp(m.to, s->id, 3))) {
                ask = true;
            }
        }
        if (ask) send_key(s->id, s->pk);   /* (from before: its X25519 key alone) */
        if (!s->t) {                       /* (from before: no exchange) */
            s->out.clear();
            continue;
        }
        chat_pq_service(s->t, g_now);
        if (s->heard && !chat_pq_busy(s->t)) chat_pq_prekey(s->t, g_self, g_now);
        std::vector<std::vector<uint8_t>> out;
        out.swap(s->out);
        for (auto &f : out) meshOnChat(s->id, f.data(), (uint8_t)f.size());
    }
}
static void run(uint32_t ms)
{
    for (uint32_t t = 0; t < ms; t += 20) {
        g_now += 20;
        chat_service();
        sims_tick();
    }
}
static bool run_until(const std::function<bool()> &done, uint32_t ms)
{
    for (uint32_t t = 0; t < ms && !done(); t += 20) run(20);
    return done();
}
static void console(const std::string &rest) { chat_console(String("chat"), String(rest.c_str())); }
static std::string hex3(const uint8_t id[3])
{
    char b[8];
    snprintf(b, sizeof b, "%02X%02X%02X", id[0], id[1], id[2]);
    return b;
}
/* a board's safety code: its X25519 key's and its identity key's hash (kh null: a board from before) */
static std::string fphex(const uint8_t pk[32], const uint8_t *kh)
{
    uint8_t fp[8];
    chat_key_fp(fp, pk, kh);
    char b[20];
    for (int i = 0; i < 8; ++i) snprintf(b + 2 * i, 3, "%02x", fp[i]);
    return b;
}
static std::string fphex(const Board &x) { return fphex(x.pk, x.s && x.s->t ? x.s->kh : nullptr); }
/* the hash of the identity key seed makes (as chat_pq_set_identity) */
static void seed_kh(const uint8_t seed[MLKEM768_SEED], uint8_t kh[32])
{
    static uint8_t ek[MLKEM768_EK], dk[MLKEM768_DK];
    static mlkem768_work_t w;
    mlkem768_keypair(ek, dk, seed, &w);
    chat_sha256(kh, ek, sizeof ek);
}
/* B's identity seed, as its NVS would have it at its start (the unpack tests' B): its hash */
static void b_seed(uint8_t kh[32])
{
    std::vector<uint8_t> seed(MLKEM768_SEED);
    chat_random(seed.data(), seed.size());
    g_nvs["chat/pqs"] = seed;
    seed_kh(seed.data(), kh);
}
static std::string b64(const uint8_t *d, size_t n)
{
    unsigned char o[1024];
    size_t w = 0;
    mbedtls_base64_encode(o, sizeof o, &w, d, n);
    return std::string((const char *)o, w);
}
static std::string b64s(const char *t) { return b64((const uint8_t *)t, strlen(t)); }
static int count_lines(const std::string &needle, size_t from = 0)
{
    int c = 0;
    for (size_t i = from; i < g_lines.size(); ++i)
        if (g_lines[i].find(needle) != std::string::npos) c++;
    return c;
}
/* whether a line since `from` has both */
static bool line_has(const std::string &a, const std::string &b, size_t from = 0)
{
    for (size_t i = from; i < g_lines.size(); ++i)
        if (g_lines[i].find(a) != std::string::npos && g_lines[i].find(b) != std::string::npos) return true;
    return false;
}
/* B's frames of a key exchange to id since frame s0 */
static int kex_to(const uint8_t id[3], size_t s0)
{
    int n = 0;
    for (size_t i = s0; i < g_sent.size(); ++i)
        if (is_kex(g_sent[i]) && !memcmp(g_sent[i].data() + 5, id, 3)) n++;
    return n;
}
/* B's frames since s0 of its DM mid to `to` (a text's copies, a picture's pieces) */
static std::vector<size_t> dm_frames(const uint8_t to[3], uint32_t mid, size_t s0, uint8_t kind = CHAT_K_TEXT)
{
    std::vector<size_t> v;
    for (size_t i = s0; i < g_sent.size(); ++i) {
        chat_msg_t m;
        if (chat_parse(g_sent[i].data(), (int)g_sent[i].size(), &m) && (m.flags & CHAT_F_DM) && !memcmp(m.to, to, 3) && m.mid == mid &&
            m.kind == kind)
            v.push_back(i);
    }
    return v;
}
static bool in_groups(const uint8_t g[3])
{
    size_t l0 = g_lines.size();
    console("groups");
    for (size_t i = l0; i < g_lines.size(); ++i)
        if (g_lines[i].rfind("OK chat groups", 0) == 0) return g_lines[i].find(hex3(g)) != std::string::npos;
    return false;
}
static void boot_B(bool app = true)
{
    if (app) console("keys");   /* an app that knows keys is here (it asks at every refresh) */
    run(40);
    for (auto &f : g_sent) {
        chat_msg_t m;
        if (chat_parse(f.data(), (int)f.size(), &m) && m.kind == CHAT_K_KEY && m.textLen == CHAT_KEY_LEN) {
            memcpy(g_pkB, m.text, 32);
            memcpy(g_khB, m.text + 32, 32);
            g_khBHave = true;
            return;
        }
    }
    printf("FAIL: no KEY frame from B at its start\n");
    exit(2);
}
/* from's KEY: pk with the identity key's hash of the board whose key it is (none: a board from before;
 * a made-up key's: SHA-256 of it) */
static void send_key(const uint8_t from[3], const uint8_t pk[32])
{
    const Sim *own = nullptr, *any = nullptr;
    for (Sim *s : g_sims) {   /* (its own: B's mesh hears that board from then on) */
        if (!memcmp(s->id, from, 3) && !memcmp(s->pk, pk, 32)) s->heard = true, own = s;
        if (!memcmp(s->pk, pk, 32) && !any) any = s;
    }
    const Sim *k = own ? own : any;
    uint8_t b[CHAT_HDR_LEN + CHAT_EXT_LEN + CHAT_KEY_LEN], made[32];
    const uint8_t *kh = made;
    if (k) kh = k->t ? k->kh : nullptr;
    else chat_sha256(made, pk, 32);
    int n = chat_build_key(arc4random(), nullptr, pk, kh, b, sizeof b);
    meshOnChat(from, b, (uint8_t)n);
}
/* whether B asked for node id's key since frame s0 */
static bool asked_key(const uint8_t id[3], size_t s0)
{
    for (size_t i = s0; i < g_sent.size(); ++i) {
        chat_msg_t m;
        if (chat_parse(g_sent[i].data(), (int)g_sent[i].size(), &m) && m.kind == CHAT_K_KEY && m.textLen == 0 && !memcmp(m.to, id, 3)) return true;
    }
    return false;
}
/* whether B asked for node id's key since frame s0, by name or of every node (its start's) */
static bool asked_key_any(const uint8_t id[3], size_t s0)
{
    for (size_t i = s0; i < g_sent.size(); ++i) {
        chat_msg_t m;
        if (chat_parse(g_sent[i].data(), (int)g_sent[i].size(), &m) && m.kind == CHAT_K_KEY && m.textLen == 0 &&
            (!(m.flags & CHAT_F_DM) || !memcmp(m.to, id, 3)))
            return true;
    }
    return false;
}
/* B's state of id's DM key (`chat pq`: up, making, silent, none; "" when id's key is not here) */
static std::string b_pq(const uint8_t id[3])
{
    size_t l0 = g_lines.size();
    console("pq");
    std::string want = "CHATPQ {\"id\":\"" + hex3(id) + "\",\"pq\":\"", st;
    for (size_t i = l0; i < g_lines.size(); ++i)
        if (g_lines[i].rfind(want, 0) == 0) st = g_lines[i].substr(want.size(), g_lines[i].find('"', want.size()) - want.size());
    g_lines.resize(l0);   /* (the test's own question: its lines not kept) */
    return st;
}
/* s's DM key with B now (its current one): false when it has none */
static bool sim_key(const Sim *s, uint8_t key[32])
{
    uint8_t keys[4][32], kinds[4];
    int n = s->t ? chat_pq_open_keys(s->t, g_self, g_now, false, keys, kinds) : 0;
    for (int i = 0; i < n; ++i)
        if (kinds[i] == CHAT_PQ_K_CUR) {
            memcpy(key, keys[i], 32);
            return true;
        }
    return false;
}
/* B and x with a DM key of their own, both */
static bool paired(const Board &x) { return x.s->t && chat_pq_state(x.s->t, g_self, g_now) == CHAT_PQ_UP && b_pq(x.id) == "up"; }
/* x says its key and B's mesh hears it: the two make a key of their own ahead of time (nothing
 * waiting for it) */
static void join(const Board &x)
{
    send_key(x.id, x.pk);
    uint32_t t0 = g_now;
    bool ok = run_until([&] { return paired(x); }, 30000);
    CHECK(ok, "%s and B made a key of their own ahead of time (%u ms)", hex3(x.id).c_str(), g_now - t0);
}
/* me's DM key with B as me seals: their post-quantum key (join), or K0 for a board from before
 * ML-KEM, or for another board claiming myId */
static void dmkey(const Board &me, const uint8_t *myId, uint8_t key[32])
{
    if (me.s->t && !memcmp(myId, me.id, 3)) {
        if (!sim_key(me.s, key)) {
            CHECK(false, "%s has a key of its own with B", hex3(me.id).c_str());
            memset(key, 0, 32);
        }
        return;
    }
    k0key(me, myId, key);
}
/* x opens B's frame i with the keys it has, as chat.cpp's open_in would (never under K0 alone): the
 * kind that did (CHAT_PQ_K_*), 0 none (and then x does what chat.cpp does with one it cannot open) */
static int sim_open(const Board &x, size_t i, std::string *text = nullptr)
{
    chat_msg_t m;
    if (!x.s->t || !chat_parse(g_sent[i].data(), (int)g_sent[i].size(), &m) || !m.sealed) return 0;
    uint8_t keys[4][32], kinds[4], plain[256];
    int n = chat_pq_open_keys(x.s->t, g_self, g_now, false, keys, kinds);
    for (int k = 0; k < n; ++k) {
        chat_msg_t c = m;
        if (kinds[k] != CHAT_PQ_K_ZERO && chat_open(&c, keys[k], g_self, plain)) {
            chat_pq_opened(x.s->t, g_self, kinds[k], g_now);
            if (text) *text = std::string(c.text, (size_t)c.textLen);
            return kinds[k];
        }
    }
    chat_pq_unopened(x.s->t, g_self, g_now);
    return 0;
}
static void send_box(const Board &by, const uint8_t grp[3], uint16_t epoch, const uint8_t key[32])
{
    uint8_t dk[32], b[CHAT_TEXT_MAX + 64];
    dmkey(by, by.id, dk);
    int n = chat_build_box(arc4random(), g_self, dk, by.id, grp, epoch, key, b, sizeof b);
    meshOnChat(by.id, b, (uint8_t)n);
}
static int info_bytes(uint8_t *out, uint16_t ver, std::vector<const uint8_t *> members)
{
    chat_info_t i = {};
    i.ver = ver;
    i.n = (uint8_t)members.size();
    for (size_t k = 0; k < members.size(); ++k) memcpy(i.members[k], members[k], 3);
    i.name = "grp";
    i.nameLen = 3;
    return chat_info_build(&i, out, CHAT_TEXT_MAX);
}
/* a group frame sealed under key by sender claim (any id: a group's key is shared) */
static std::vector<uint8_t> grp_frame(const uint8_t claim[3], const uint8_t grp[3], const uint8_t key[32], uint16_t epoch, uint8_t kind,
                                      const uint8_t *data, int n, uint32_t mid)
{
    chat_msg_t m = {};
    m.xk = CHAT_X_GRP;
    memcpy(m.to, grp, 3);
    m.mid = mid;
    m.kind = kind;
    m.text = (const char *)data;
    m.textLen = n;
    uint8_t b[256];
    int l = chat_build_sealed(&m, key, epoch, claim, b, sizeof b);
    return std::vector<uint8_t>(b, b + l);
}
static void send_info(const Board &by, const uint8_t grp[3], const uint8_t key[32], uint16_t epoch, uint16_t ver,
                      std::vector<const uint8_t *> members)
{
    uint8_t info[CHAT_TEXT_MAX];
    int n = info_bytes(info, ver, members);
    auto f = grp_frame(by.id, grp, key, epoch, CHAT_K_INFO, info, n, arc4random());
    meshOnChat(by.id, f.data(), (uint8_t)f.size());
}
/* A invites B to grp: its box, then its info (A and the others listed) */
static void invite(const Board &A, const uint8_t grp[3], const uint8_t key[32], uint16_t epoch, std::vector<const uint8_t *> members)
{
    send_box(A, grp, epoch, key);
    send_info(A, grp, key, epoch, 1, members);
}
/* whether one of B's sealed group texts for grp since frame s0 carries text and opens with key
 * (its epoch into ep) */
static bool grp_has(const uint8_t grp[3], const uint8_t key[32], const char *text, size_t s0 = 0, uint16_t *ep = nullptr)
{
    for (size_t i = g_sent.size(); i-- > s0;) {
        chat_msg_t m;
        if (!chat_parse(g_sent[i].data(), (int)g_sent[i].size(), &m) || !m.sealed || !chat_is_grp(&m) || memcmp(m.to, grp, 3) ||
            m.kind != CHAT_K_TEXT)
            continue;
        uint8_t plain[CHAT_TEXT_MAX];
        uint16_t e = m.epoch;
        if (chat_open(&m, key, g_self, plain) && std::string(m.text, (size_t)m.textLen) == text) {
            if (ep) *ep = e;
            return true;
        }
    }
    return false;
}
/* whether any of B's sealed group texts for grp since s0 opens with key */
static bool grp_any(const uint8_t grp[3], const uint8_t key[32], size_t s0 = 0)
{
    for (size_t i = g_sent.size(); i-- > s0;) {
        chat_msg_t m;
        if (!chat_parse(g_sent[i].data(), (int)g_sent[i].size(), &m) || !m.sealed || !chat_is_grp(&m) || memcmp(m.to, grp, 3) ||
            m.kind != CHAT_K_TEXT)
            continue;
        uint8_t plain[CHAT_TEXT_MAX];
        if (chat_open(&m, key, g_self, plain)) return true;
    }
    return false;
}
/* the epoch of B's newest sealed group text for grp since s0 (0: none) */
/* the number of the message B's console took last (its OK chat line): a text's copies go 120 ms
 * apart until its receipts, so the one before's may follow the last one's first */
static uint32_t last_mid(void)
{
    for (size_t i = g_lines.size(); i-- > 0;) {
        unsigned mid = 0;
        if (sscanf(g_lines[i].c_str(), "OK chat %u", &mid) == 1) return mid;
    }
    return 0;
}
static uint16_t grp_epoch(const uint8_t grp[3], size_t s0 = 0)
{
    uint32_t mid = last_mid();
    for (size_t i = g_sent.size(); i-- > s0;) {
        chat_msg_t m;
        if (chat_parse(g_sent[i].data(), (int)g_sent[i].size(), &m) && m.sealed && chat_is_grp(&m) && !memcmp(m.to, grp, 3) &&
            m.kind == CHAT_K_TEXT && m.mid == mid)
            return m.epoch;
    }
    return 0;
}
/* the newest box B sent to `to` that opens with dk: its group, epoch and key */
static bool open_box_to(const uint8_t to[3], const uint8_t dk[32], uint8_t g[3], uint16_t *ep, uint8_t key[32], size_t from = 0)
{
    for (size_t i = g_sent.size(); i-- > from;) {
        chat_msg_t m;
        if (!chat_parse(g_sent[i].data(), (int)g_sent[i].size(), &m) || m.kind != CHAT_K_BOX || memcmp(m.to, to, 3)) continue;
        if (chat_open_box(&m, dk, g_self, g, ep, key)) return true;
    }
    return false;
}
/* the newest sealed DM text B sent to `to`, opened with dk */
static std::string open_last_dm(const uint8_t to[3], const uint8_t dk[32])
{
    uint32_t mid = last_mid();
    for (auto it = g_sent.rbegin(); it != g_sent.rend(); ++it) {
        chat_msg_t m;
        if (!chat_parse(it->data(), (int)it->size(), &m) || !m.sealed || !(m.flags & CHAT_F_DM) || memcmp(m.to, to, 3) || m.kind != CHAT_K_TEXT ||
            m.mid != mid)
            continue;
        uint8_t plain[CHAT_TEXT_MAX];
        if (chat_open(&m, dk, g_self, plain)) return std::string(m.text, (size_t)m.textLen);
        return "";
    }
    return "";
}
static void b_text(const std::string &to, const char *text)
{
    console(to + " " + b64s(text));
    run(100);
}
static void b_text_to_group(const uint8_t grp[3], const char *text) { b_text("g" + hex3(grp), text); }
static std::vector<uint8_t> dm_frame(const Board &from, const uint8_t dk[32], const char *text, uint32_t mid)
{
    chat_msg_t m = {};
    m.flags = CHAT_F_DM;
    memcpy(m.to, g_self, 3);
    m.mid = mid;
    m.kind = CHAT_K_TEXT;
    m.text = text;
    m.textLen = (int)strlen(text);
    uint8_t b[256];
    int n = chat_build_sealed(&m, dk, 0, from.id, b, sizeof b);
    return std::vector<uint8_t>(b, b + n);
}
static void junk_dm(const uint8_t id[3])
{
    uint8_t junk[32] = {}, f[256];
    chat_msg_t m = {};
    m.flags = CHAT_F_DM;
    memcpy(m.to, g_self, 3);
    m.mid = arc4random();
    m.kind = CHAT_K_TEXT;
    m.text = "x";
    m.textLen = 1;
    int n = chat_build_sealed(&m, junk, 0, id, f, sizeof f);
    meshOnChat(id, f, (uint8_t)n);
}

/* ---- the scenarios ---- */

static void s_happy(void)
{
    boot_B();
    Board A = mk(0xAA, 0x00, 0x01), C = mk(0xCC, 0x00, 0x01);
    send_key(A.id, A.pk);
    send_key(C.id, C.pk);
    CHECK(count_lines("\"id\":\"AA0001\"") && count_lines("\"state\":\"new\""), "A's key heard: CHATKEY new");
    // keys of their own made ahead of time, nothing waiting: A (the lower id) begins, B with C
    uint32_t t0 = g_now;
    CHECK(run_until([&] { return paired(A) && paired(C); }, 20000), "B made keys of their own with A and C ahead of time");
    printf("happy: keys of their own with A and C made %u ms after B heard them\n", g_now - t0);
    // A's sealed DM to B: shown, sealed
    uint8_t dkA[32], k0A[32];
    dmkey(A, A.id, dkA);
    k0key(A, A.id, k0A);
    auto f = dm_frame(A, dkA, "hello B", arc4random());
    size_t l0 = g_lines.size();
    meshOnChat(A.id, f.data(), (uint8_t)f.size());
    CHECK(count_lines("\"sealed\":1", l0) == 1 && count_lines("CHAT {\"from\":\"AA0001\"", l0) == 1, "A's DM shown once, sealed");
    meshOnChat(A.id, f.data(), (uint8_t)f.size());
    CHECK(count_lines("CHAT {\"from\":\"AA0001\"", l0) == 1, "its copy not again");
    // B's DM to A: at once, under their key, never under X25519 alone
    size_t k0 = g_sent.size();
    l0 = g_lines.size();
    b_text(hex3(A.id), "hello A");
    CHECK(open_last_dm(A.id, dkA) == "hello A" && open_last_dm(A.id, k0A).empty() && kex_to(A.id, k0) == 0 && count_lines("ERR", l0) == 0,
          "B's DM to A at once, under their post-quantum key, never X25519's alone");
    l0 = g_lines.size();
    console("keys");
    CHECK(line_has("CHATKEY {\"id\":\"AA0001\"", "\"pq\":\"up\",\"mlkem\":1", l0), "the app told: A's DMs under a key of their own");
    // a group made by B's app: its boxes to A and C at once, then its info, sealed under the new key
    uint8_t G[3] = { 0x6A, 0x11, 0x01 }, info[CHAT_TEXT_MAX];
    int n = info_bytes(info, 1, { g_self, A.id, C.id });
    size_t s0 = g_sent.size();
    l0 = g_lines.size();
    t0 = g_now;
    console("info g" + hex3(G) + " " + b64(info, n));
    CHECK(count_lines("CHATGKEY {\"g\":\"6A1101\",\"epoch\":1", l0) >= 1, "the group's key made: CHATGKEY epoch 1");
    CHECK(count_lines("CHATGKEY {\"g\":\"6A1101\",\"epoch\":1,\"from\":\"" + hex3(g_self) + "\",\"pq\":1}", l0) >= 1,
          "and said to be post-quantum (pq 1)");
    run(1500);
    uint8_t dkC[32], g[3], kA[32], kC[32];
    uint16_t epA = 0, epC = 0;
    dmkey(C, C.id, dkC);
    CHECK(open_box_to(A.id, dkA, g, &epA, kA, s0) && open_box_to(C.id, dkC, g, &epC, kC, s0) && epA == 1 && epC == 1 && !memcmp(kA, kC, 32),
          "A and C each open their box: the same key, epoch 1");
    uint8_t kx[32];
    CHECK(!open_box_to(A.id, k0A, g, &epA, kx, s0), "not under X25519 alone");
    int firstBox = -1, firstInfo = -1;
    for (size_t i = s0; i < g_sent.size(); ++i) {
        chat_msg_t m;
        if (!chat_parse(g_sent[i].data(), (int)g_sent[i].size(), &m)) continue;
        if (m.kind == CHAT_K_BOX && firstBox < 0) firstBox = (int)i;
        if (m.kind == CHAT_K_INFO && m.sealed && firstInfo < 0) firstInfo = (int)i;
    }
    CHECK(firstBox >= 0 && firstInfo > firstBox && g_sentAt[firstInfo] - t0 < 1000, "the boxes at once, the info after them (box %d, info %d, %u ms)",
          firstBox, firstInfo, firstInfo >= 0 ? g_sentAt[firstInfo] - t0 : 0);
    b_text_to_group(G, "hello group");
    CHECK(grp_has(G, kA, "hello group"), "B's group text opens with the group's key");
    // C leaves (its info without C, under the key there is): B's next message under a new key
    send_info(C, G, kA, 1, 2, { g_self, A.id });
    s0 = g_sent.size();
    b_text_to_group(G, "after C left");
    uint16_t ep = grp_epoch(G, s0);
    CHECK(!grp_has(G, kA, "after C left", s0) && ep == 2, "a leave: the key stale, B's next text under a new key (epoch %u)", ep);
    run(3000);
    uint8_t k2[32];
    CHECK(open_box_to(A.id, dkA, g, &epA, k2, s0) && epA == 2 && grp_has(G, k2, "after C left", s0), "A gets the new key in a box");
    CHECK(!open_box_to(C.id, dkC, g, &epC, kC, s0), "C does not");
}

/* an app from before keys (it never asks `chat keys`, never marks "!"): every DM and group message
 * sealed all the same (a DM to a board whose key is not here refused, its key asked for); a group's
 * info makes a key; the fleet's room as before */
static void s_oldapp(void)
{
    boot_B(false);
    Board A = mk(0xAA, 0x00, 0x01), D = mk(0xDD, 0x00, 0x01);
    join(A);
    size_t l0 = g_lines.size(), s0 = g_sent.size();
    b_text(hex3(D.id), "to a board with no keys");
    CHECK(count_lines("ERR chat: no key for that node yet", l0) == 1 && asked_key(D.id, s0),
          "an older app's DM to a board whose key is not here: refused, its key asked for");
    bool plain = false;
    for (size_t i = s0; i < g_sent.size(); ++i) {
        chat_msg_t m;
        if (chat_parse(g_sent[i].data(), (int)g_sent[i].size(), &m) && m.kind == CHAT_K_TEXT && (m.flags & CHAT_F_DM) && !m.sealed)
            plain = true;
    }
    CHECK(!plain, "nothing under the fleet key alone");
    uint8_t dkA[32];
    dmkey(A, A.id, dkA);
    b_text(hex3(A.id), "to a board with a key");
    CHECK(open_last_dm(A.id, dkA) == "to a board with a key", "to a board with keys: sealed under their key, at once");
    uint8_t G[3] = { 0x6A, 0x11, 0x0A }, info[CHAT_TEXT_MAX];
    int n = info_bytes(info, 1, { g_self, A.id });
    l0 = g_lines.size();
    s0 = g_sent.size();
    console("info g" + hex3(G) + " " + b64(info, n));
    CHECK(count_lines("CHATGKEY {\"g\":\"6A110A\",\"epoch\":1", l0) >= 1, "an older app's new group: a key made all the same");
    run(1000);
    uint8_t g[3], kG[32];
    uint16_t ep = 0;
    CHECK(open_box_to(A.id, dkA, g, &ep, kG, s0) && ep == 1, "boxed to A");
    b_text_to_group(G, "old app's group");
    CHECK(grp_has(G, kG, "old app's group"), "and its messages sealed under it");
    // a message marked "!" (an app that knows keys): the same
    l0 = g_lines.size();
    console(hex3(D.id) + " " + b64s("marked") + " !");
    CHECK(count_lines("ERR chat: no key for that node yet", l0) == 1, "a DM marked ! to a board with no key: refused");
    l0 = g_lines.size();
    console(hex3(D.id) + " " + b64s("marked, timed") + " 2 !");
    CHECK(count_lines("ERR chat: no key for that node yet", l0) == 1, "with a timer too");
    l0 = g_lines.size();
    console(hex3(A.id) + " " + b64s("marked to A") + " !");
    CHECK(count_lines("OK chat", l0) == 1 && open_last_dm(A.id, dkA) == "marked to A", "marked, to a board with a key: sealed");
    // the fleet's room: as always (under the fleet key, every board of the fleet reads it)
    s0 = g_sent.size();
    l0 = g_lines.size();
    console("all " + b64s("hello fleet"));
    run(100);
    bool fleet = false;
    for (size_t i = s0; i < g_sent.size(); ++i) {
        chat_msg_t m;
        if (chat_parse(g_sent[i].data(), (int)g_sent[i].size(), &m) && m.kind == CHAT_K_TEXT && !m.sealed && !(m.flags & CHAT_F_DM) &&
            !chat_is_grp(&m) && std::string(m.text, (size_t)m.textLen) == "hello fleet")
            fleet = true;
    }
    CHECK(count_lines("OK chat", l0) == 1 && fleet, "the fleet's room: as before");
}

static void s_identity(void)
{
    boot_B();
    run(3000);
    CHECK(g_nvs.count("chat/keys") && g_fs.count("/chatkeys"), "the keys kept in NVS and SPIFFS");
    size_t l0 = g_lines.size();
    console("keys");
    CHECK(count_lines(fphex(g_pkB, g_khB), l0) == 1 && count_lines("\"state\":\"me\"", l0) == 1, "chat keys: this board's own, kept");
    CHECK(g_nvs.count("chat/pqs") && g_fs.count("/chatpqs") && g_nvs["chat/pqs"] == g_fs["/chatpqs"] && g_nvs["chat/pqs"].size() == MLKEM768_SEED,
          "the ML-KEM identity kept in NVS and SPIFFS");
    uint8_t kh[32];
    seed_kh(g_nvs["chat/pqs"].data(), kh);
    CHECK(memcmp(kh, g_khB, 32) == 0, "B's KEY says the hash of the identity it kept");
    const std::vector<uint8_t> &kb = g_nvs["chat/keys"];
    CHECK(std::search(kb.begin(), kb.end(), g_nvs["chat/pqs"].begin(), g_nvs["chat/pqs"].end()) != kb.end(), "the keys' trailer has the seed too");
    // NVS full (the bench Recon's): SPIFFS keeps a change
    g_nvsFull = true;
    Board A = mk(0xAA, 0x00, 0x01);
    send_key(A.id, A.pk);
    run(3000);
    std::vector<uint8_t> fs = g_fs["/chatkeys"];
    CHECK(fs.size() > 37 + 36 && !g_fs.count("/chatkeys.new"), "with NVS full, SPIFFS has the change (and no half-written file left)");
}

static void s_unpack(void)
{
    uint8_t sk1[32], pk1[32];
    chat_x25519_keygen(sk1, pk1);
    std::vector<uint8_t> a = { 1, 5, 0, 0, 0 };
    a.insert(a.end(), sk1, sk1 + 32);
    a.push_back(0);   /* no boards' keys */
    a.push_back(0);   /* no groups */
    g_nvs["chat/keys"] = a;
    std::vector<uint8_t> f = { 1, 6, 0, 0, 0 };
    f.insert(f.end(), sk1, sk1 + 32);
    f.push_back(1);   /* one board's key ... */
    f.insert(f.end(), { 0x4D, 0x4D, 0x01, 0 });
    for (int i = 0; i < 20; ++i) f.push_back(0x11);   /* ... cut short (a write that did not finish) */
    g_fs["/chatkeys"] = f;
    uint8_t kh[32];
    b_seed(kh);
    size_t l0 = g_lines.size();
    console("keys");
    CHECK(count_lines(fphex(pk1, kh), l0) == 1 && count_lines("identity made", l0) == 0, "the newer copy cut short: the older one's identity kept");
}

static void s_unpack_both(void)
{
    uint8_t sk1[32], pk1[32];
    chat_x25519_keygen(sk1, pk1);
    std::vector<uint8_t> f = { 1, 6, 0, 0, 0 };
    f.insert(f.end(), sk1, sk1 + 32);
    f.push_back(3);   /* three boards' keys, the first cut short */
    f.insert(f.end(), { 0x4D, 0x4D, 0x01, 0, 0x22, 0x22, 0x22, 0x22, 0x22, 0x22 });
    g_fs["/chatkeys"] = f;
    g_nvs["chat/keys"] = std::vector<uint8_t>(f.begin(), f.begin() + 30);   /* (no header that reads) */
    uint8_t kh[32];
    b_seed(kh);
    size_t l0 = g_lines.size();
    console("keys");
    CHECK(count_lines(fphex(pk1, kh), l0) == 1, "neither copy reads whole: the identity still kept");
}

/* a save cut between the new file's write and its rename (the old file already removed): the new
 * file, the newest copy, read at the start */
static void s_unpack_tmp(void)
{
    uint8_t sk1[32], pk1[32], sk2[32], pk2[32];
    chat_x25519_keygen(sk1, pk1);
    chat_x25519_keygen(sk2, pk2);
    std::vector<uint8_t> older = { 2, 5, 0, 0, 0 }, newer = { 2, 6, 0, 0, 0 };
    older.insert(older.end(), sk1, sk1 + 32);
    newer.insert(newer.end(), sk2, sk2 + 32);
    for (auto *v : { &older, &newer }) v->insert(v->end(), { 0, 0 });   /* no boards' keys, no groups */
    g_nvs["chat/keys"] = older;
    g_fs["/chatkeys.new"] = newer;
    uint8_t kh[32];
    b_seed(kh);
    size_t l0 = g_lines.size();
    console("keys");
    CHECK(count_lines(fphex(pk2, kh), l0) == 1 && count_lines(fphex(pk1, kh), l0) == 0, "the new file (the newest copy) read");
}

static void s_evict(void)
{
    boot_B();
    Board M = mk(0x4D, 0x4D, 0x01), C = mk(0xC0, 0xC0, 0x01), X = mk(0x58, 0x58, 0x01);
    join(M);
    join(C);
    uint8_t G[3] = { 0x6A, 0x11, 0xF0 }, info[CHAT_TEXT_MAX];
    int n = info_bytes(info, 1, { g_self, M.id, C.id });
    console("info g" + hex3(G) + " " + b64(info, n));
    run(1500);
    uint8_t dkM[32], g[3], kM[32];
    uint16_t ep = 0;
    dmkey(M, M.id, dkM);
    CHECK(open_box_to(M.id, dkM, g, &ep, kM), "M opens its box from B");
    int w0 = g_nvsWrites;
    for (int i = 0; i < 40; ++i) {   /* over five minutes: the table fills (no more than 8 new a minute) */
        uint8_t fid[3] = { 0xEE, 0x00, (uint8_t)i }, fpk[32], fsk[32];
        chat_x25519_keygen(fsk, fpk);
        send_key(fid, fpk);
        g_now += 8000;
    }
    run(3000);
    CHECK(g_nvsWrites - w0 <= 2, "40 forged keys: saved once, a while after (%d NVS writes)", g_nvsWrites - w0);
    size_t l0 = g_lines.size();
    console("keys");
    CHECK(count_lines("\"id\":\"4D4D01\",\"fp\":\"" + fphex(M) + "\",\"state\":\"ok\"", l0) == 1, "M's key kept through the flood");
    l0 = g_lines.size();
    send_key(M.id, X.pk);   /* X claims to be M */
    CHECK(count_lines("\"state\":\"changed\"", l0) == 1, "a key claimed for M: a change, said");
    // X's board, as M with X's key, tries to make a key of their own with B: its frames do not open there
    Board XM = mk_as(M.id, X);
    size_t s0 = g_sent.size();
    run(10000);
    CHECK(chat_pq_state(XM.s->t, g_self, g_now) != CHAT_PQ_UP && b_pq(M.id) == "up", "X, as M, makes no key with B; M's key of their own stays");
    uint8_t dkX[32], kX[32];
    k0key(X, M.id, dkX);
    CHECK(!open_box_to(M.id, dkX, g, &ep, kX, s0), "nothing boxed to X's key");
    b_text_to_group(G, "group secret");
    CHECK(grp_has(G, kM, "group secret"), "B's group text still M's to read (its key unchanged)");
}

static void s_forged(void)
{
    boot_B();
    Board M = mk(0x4D, 0x4D, 0x01), X = mk(0x58, 0x58, 0x01), X2 = mk(0x58, 0x58, 0x02);
    join(M);
    run(3000);
    uint8_t dkM[32];
    dmkey(M, M.id, dkM);
    int w0 = g_nvsWrites;
    for (int i = 0; i < 5; ++i) send_key(M.id, X.pk);
    run(3000);
    CHECK(g_nvsWrites - w0 == 1, "the same forged key 5 times: one save (%d)", g_nvsWrites - w0);
    send_key(M.id, M.pk);   /* the real board says its key again */
    b_text(hex3(M.id), "still you?");
    CHECK(open_last_dm(M.id, dkM) == "still you?", "a forged key cuts nothing off: B's DM at once, under M's key of their own");
    send_key(M.id, X2.pk);   /* heard after the code with X's key was shown */
    size_t l0 = g_lines.size();
    console("trust 4D4D01 " + fphex(X));
    CHECK(count_lines("ERR chat: that is not the key heard", l0) == 1, "trust with the code shown (X's): refused, X2's is the one heard");
    l0 = g_lines.size();
    console("trust 4D4D01");
    CHECK(count_lines("ERR chat: trust", l0) == 1, "trust with no fingerprint: refused");
    l0 = g_lines.size();
    console("trust 4D4D01 " + fphex(X2));
    CHECK(count_lines("OK chat trust", l0) == 1 && count_lines(fphex(X2) + "\",\"state\":\"ok\"", l0) == 1, "trusted with its own fingerprint");
    CHECK(b_pq(M.id) != "up", "the key of their own over M's old key: gone");
    // M's board with its new key (X2's): the two make a new one of their own over it
    Board M2 = sim_rekey(M, X2);
    CHECK(run_until([&] { return paired(M2); }, 30000), "a new key of their own over the key trusted");
    uint8_t dkM2[32];
    dmkey(M2, M2.id, dkM2);
    b_text(hex3(M.id), "new key");
    CHECK(open_last_dm(M.id, dkM2) == "new key" && open_last_dm(M.id, dkM).empty(), "and the DM goes under it");
}

static void s_removed(void)
{
    boot_B();
    Board A = mk(0xAA, 0x00, 0x01), C = mk(0xCC, 0x00, 0x01), R = mk(0x52, 0x00, 0x01);
    join(A);
    join(C);
    join(R);
    uint8_t G[3] = { 0x6A, 0x11, 0xF1 }, K1[32], K2[32];
    chat_random(K1, 32);
    chat_random(K2, 32);
    invite(A, G, K1, 1, { A.id, g_self, C.id, R.id });
    CHECK(in_groups(G), "invited by A: in the group");
    send_info(A, G, K1, 1, 2, { A.id, g_self, C.id });   /* A takes R out: its info under K1, then K2's box */
    send_box(A, G, 2, K2);
    run(100);
    size_t r0 = g_sent.size();
    b_text_to_group(G, "after removal");
    uint16_t ep = 0;
    CHECK(grp_has(G, K2, "after removal", r0, &ep) && !grp_any(G, K1, r0), "B's text under K2 (epoch %u), not K1's", ep);
    g_now += 10000;
    /* R, with K1 (the key before, open for 15 s): an info "from A" putting R back, then a box */
    size_t l0 = g_lines.size();
    send_info(A, G, K1, 1, 3, { A.id, g_self, C.id, R.id });
    uint8_t KR[32];
    memset(KR, 0xFF, 32);
    send_box(R, G, 2, KR);
    CHECK(count_lines("CHATINFO", l0) == 0 && count_lines("CHATGKEY", l0) == 0, "R's info under the old key and its box: neither taken");
    r0 = g_sent.size();
    b_text_to_group(G, "the plan for tomorrow");
    CHECK(!grp_any(G, KR, r0) && !grp_any(G, K1, r0), "R reads nothing B sent");
    CHECK(grp_has(G, K2, "the plan for tomorrow", r0), "B's text still under K2");
    uint8_t kb[64];
    int kn = chat_build_key(arc4random(), g_self, nullptr, nullptr, kb, sizeof kb);
    size_t s0 = g_sent.size();
    meshOnChat(A.id, kb, (uint8_t)kn);   /* A asks B by name */
    run(3000);
    uint8_t dkA[32], g[3], k[32];
    dmkey(A, A.id, dkA);
    CHECK(open_box_to(A.id, dkA, g, &ep, k, s0) && !memcmp(k, K2, 32), "B's box to A: K2, never R's");
    uint8_t dkR[32];
    dmkey(R, R.id, dkR);
    kn = chat_build_key(arc4random(), g_self, nullptr, nullptr, kb, sizeof kb);
    g_now += 11000;
    s0 = g_sent.size();
    meshOnChat(R.id, kb, (uint8_t)kn);   /* R asks by name */
    run(3000);
    CHECK(!open_box_to(R.id, dkR, g, &ep, k, s0), "R asks: no box");
}

static void s_preempt(void)
{
    boot_B();
    Board A = mk(0xAA, 0x00, 0x01), X = mk(0x58, 0x58, 0x01);
    join(A);
    join(X);
    uint8_t G[3] = { 0x6A, 0x11, 0xF2 }, KX[32], KA[32];
    chat_random(KX, 32);
    chat_random(KA, 32);
    send_box(X, G, 0x7000, KX);   /* X: a box for a group B is not in */
    CHECK(!in_groups(G), "a box alone: not in the group");
    size_t l0 = g_lines.size();
    invite(A, G, KA, 3, { A.id, g_self });   /* A invites B for real */
    CHECK(in_groups(G) && count_lines("CHATGKEY {\"g\":\"6A11F2\",\"epoch\":3,\"from\":\"AA0001\"", l0) == 1, "A's invitation taken (epoch 3)");
    b_text_to_group(G, "hello group");
    CHECK(grp_has(G, KA, "hello group") && !grp_any(G, KX), "A reads B's group text, X does not");
    // X's own fake info under its key, claiming A: not an invitation (its box was X's)
    uint8_t H[3] = { 0x6A, 0x11, 0xF3 };
    send_box(X, H, 1, KX);
    l0 = g_lines.size();
    send_info(A, H, KX, 1, 1, { A.id, g_self, X.id });
    CHECK(!in_groups(H) && count_lines("CHATINFO", l0) == 0, "an info claiming A under X's key: no invitation");
    send_info(X, H, KX, 1, 1, { X.id, g_self });
    CHECK(in_groups(H) && count_lines("\"from\":\"585801\"", l0) >= 1, "X's own invitation, said as X's: taken (X is in it)");
}

static void s_oldkey(void)
{
    boot_B();
    Board A = mk(0xAA, 0x00, 0x01), C = mk(0xCC, 0x00, 0x01), R = mk(0x52, 0x00, 0x01);
    join(A);
    join(C);
    join(R);
    uint8_t G[3] = { 0x6A, 0x11, 0xF3 }, K1[32];
    chat_random(K1, 32);
    invite(A, G, K1, 1, { A.id, g_self, C.id, R.id });
    send_info(A, G, K1, 1, 2, { A.id, g_self, C.id });   /* R taken out: B misses A's new key */
    run(100);
    g_now += 60000;
    size_t s0 = g_sent.size();
    b_text_to_group(G, "R is out, so...");
    uint16_t ep = grp_epoch(G, s0);
    CHECK(!grp_any(G, K1, s0) && ep == 2, "a minute later: B's text under its own new key (epoch %u), not K1", ep);
    run(3000);
    uint8_t dkA[32], dkR[32], g[3], k[32];
    dmkey(A, A.id, dkA);
    dmkey(R, R.id, dkR);
    CHECK(open_box_to(A.id, dkA, g, &ep, k, s0) && grp_has(G, k, "R is out, so...", s0), "A gets B's new key");
    CHECK(!open_box_to(R.id, dkR, g, &ep, k, s0), "R does not");
}

static void s_race(void)
{
    boot_B();
    Board A = mk(0xAA, 0x00, 0x01), C = mk(0xCC, 0x00, 0x01), R = mk(0x52, 0x00, 0x01), E = mk(0xEE, 0x00, 0x01);
    join(A);
    join(C);
    join(R);
    join(E);
    uint8_t G[3] = { 0x6A, 0x11, 0xFA }, K1[32], Ka[32], Kc[32];
    chat_random(K1, 32);
    chat_random(Ka, 32);
    chat_random(Kc, 32);
    if (memcmp(Kc, Ka, 32) < 0) std::swap(Kc, Ka);   /* C's key the greater: every member would end on it */
    invite(A, G, K1, 1, { A.id, g_self, C.id, R.id });
    /* A takes R out (info under K1, Ka for epoch 2); C, not told, puts E in (info under K1, Kc for
     * epoch 2, R still listed); then C's info under Kc */
    send_info(A, G, K1, 1, 2, { A.id, g_self, C.id });
    send_box(A, G, 2, Ka);
    send_info(C, G, K1, 1, 2, { A.id, g_self, C.id, R.id, E.id });
    send_box(C, G, 2, Kc);
    send_info(C, G, Kc, 2, 2, { A.id, g_self, C.id, R.id, E.id });
    run(100);
    size_t s0r = g_sent.size();
    b_text_to_group(G, "after R was taken out");
    uint16_t ep = grp_epoch(G, s0r);
    CHECK(!grp_any(G, Kc, s0r) && !grp_any(G, Ka, s0r) && !grp_any(G, K1, s0r) && ep == 3, "R (given C's key) reads nothing: B made epoch %u", ep);
    uint8_t kb[64];
    int kn = chat_build_key(arc4random(), g_self, nullptr, nullptr, kb, sizeof kb);
    size_t s0 = g_sent.size();
    meshOnChat(R.id, kb, (uint8_t)kn);   /* R asks B by name */
    run(3000);
    uint8_t dkR[32], g[3], k[32];
    dmkey(R, R.id, dkR);
    CHECK(!open_box_to(R.id, dkR, g, &ep, k, s0), "and no box goes to R");
}

static void s_rejoin(void)
{
    boot_B();
    Board A = mk(0xAA, 0x00, 0x01);
    join(A);
    uint8_t G[3] = { 0x6A, 0x11, 0xF7 }, K1[32], K2[32], info[CHAT_TEXT_MAX];
    chat_random(K1, 32);
    chat_random(K2, 32);
    invite(A, G, K1, 1, { A.id, g_self });
    CHECK(in_groups(G), "in the group");
    int n = info_bytes(info, 2, { A.id });   /* B's app: leave */
    console("info g" + hex3(G) + " " + b64(info, n));
    run(200);
    CHECK(!in_groups(G), "left");
    send_box(A, G, 2, K2);   /* A's box, sent before A heard the leave */
    CHECK(!in_groups(G), "a box after: not back in");
    size_t l0 = g_lines.size();
    console("keys");
    CHECK(count_lines("\"g\":\"6A11F7\"", l0) == 0, "and no key for it");
}

static void s_grpevict(void)
{
    boot_B();
    Board M = mk(0x4D, 0x4D, 0x01), X = mk(0x58, 0x58, 0x01);
    join(M);
    join(X);
    uint8_t G[3] = { 0x6A, 0x11, 0xF5 }, info[CHAT_TEXT_MAX];
    int n = info_bytes(info, 1, { g_self, M.id });
    console("info g" + hex3(G) + " " + b64(info, n));
    run(3000);
    int w0 = g_nvsWrites;
    for (int i = 0; i < 16; ++i) {
        uint8_t g[3] = { 0x99, 0x01, (uint8_t)i }, k[32];
        chat_random(k, 32);
        send_box(X, g, 1, k);
    }
    run(3000);
    size_t l0 = g_lines.size();
    console("keys");
    CHECK(in_groups(G) && count_lines("\"g\":\"6A11F5\"", l0) == 1, "B still in its group, its key still here");
    CHECK(g_nvsWrites - w0 == 0, "16 boxes for made-up groups: nothing written (%d)", g_nvsWrites - w0);
}

static void s_picmerge(void)
{
    boot_B();
    Board A = mk(0xAA, 0x00, 0x01), Y = mk(0x59, 0x00, 0x01);
    join(A);
    join(Y);
    uint8_t G[3] = { 0x6A, 0x11, 0xF4 }, KG[32];
    chat_random(KG, 32);
    invite(Y, G, KG, 1, { Y.id, g_self });
    uint8_t dkA[32];
    dmkey(A, A.id, dkA);
    uint32_t mid = 0x51C7u;
    chat_msg_t head = {};
    head.flags = CHAT_F_DM;
    memcpy(head.to, g_self, 3);
    head.mid = mid;
    uint8_t p0[CHAT_PIECE], p1[10], b[256];
    memset(p0, 'A', sizeof p0);
    memset(p1, 'Y', sizeof p1);
    int l = chat_build_piece_sealed(&head, dkA, 0, A.id, 0, 2, p0, CHAT_PIECE, b, sizeof b);
    meshOnChat(A.id, b, (uint8_t)l);
    chat_msg_t gh = {};
    gh.xk = CHAT_X_GRP;
    memcpy(gh.to, G, 3);
    gh.mid = mid;
    l = chat_build_piece_sealed(&gh, KG, 1, A.id, 1, 2, p1, sizeof p1, b, sizeof b);   /* Y, under the group's key, as A */
    size_t l0 = g_lines.size();
    meshOnChat(A.id, b, (uint8_t)l);
    run(200);
    CHECK(count_lines("CHATPIC", l0) == 0, "Y's piece is not of A's DM picture: nothing whole");
}

static void s_replay(void)
{
    boot_B();
    Board A = mk(0xAA, 0x00, 0x01);
    join(A);
    uint8_t dkA[32];
    dmkey(A, A.id, dkA);
    auto f = dm_frame(A, dkA, "move the meeting to 5", 0xD00Du);
    size_t l0 = g_lines.size();
    meshOnChat(A.id, f.data(), (uint8_t)f.size());
    meshOnChat(A.id, f.data(), (uint8_t)f.size());
    for (int i = 0; i < 40; ++i) {   /* infos of groups B is not in, unsealed, from made-up ids */
        uint8_t info[CHAT_TEXT_MAX], other[3] = { 0x77, 0x00, (uint8_t)i }, gid[3] = { 0x99, 0x00, (uint8_t)i };
        int in = info_bytes(info, 1, { other });
        chat_msg_t im = {};
        im.xk = CHAT_X_GRP;
        memcpy(im.to, gid, 3);
        im.mid = arc4random();
        im.kind = CHAT_K_INFO;
        im.text = (const char *)info;
        im.textLen = in;
        uint8_t b[256];
        int bl = chat_build(&im, b, sizeof b);
        meshOnChat(other, b, (uint8_t)bl);
    }
    meshOnChat(A.id, f.data(), (uint8_t)f.size());   /* the old frame again */
    CHECK(count_lines("move the meeting", l0) == 1, "shown once: unsealed frames cannot push it out of the copies' cache");
}

static void s_pendflush(void)
{
    boot_B();
    Board A = mk(0xAA, 0x00, 0x01), X = mk(0x58, 0x58, 0x01);
    join(A);
    uint8_t G[3] = { 0x6A, 0x11, 0xF6 }, K1[32], K2[32], info[CHAT_TEXT_MAX];
    chat_random(K1, 32);
    chat_random(K2, 32);
    invite(A, G, K1, 1, { A.id, g_self });
    const char *txt = "under the new key";
    auto t = grp_frame(A.id, G, K2, 2, CHAT_K_TEXT, (const uint8_t *)txt, (int)strlen(txt), arc4random());
    meshOnChat(A.id, t.data(), (uint8_t)t.size());   /* its box not here yet: kept */
    for (int i = 0; i < 6; ++i) {   /* sealed infos of groups B is not in, any key */
        uint8_t g[3] = { 0x99, 0x02, (uint8_t)i }, k[32];
        chat_random(k, 32);
        int n = info_bytes(info, 1, { X.id });
        auto j = grp_frame(X.id, g, k, 1, CHAT_K_INFO, info, n, arc4random());
        meshOnChat(X.id, j.data(), (uint8_t)j.size());
    }
    for (int i = 0; i < 6; ++i) {   /* and sealed DMs from made-up ids */
        uint8_t id[3] = { 0x33, 0x01, (uint8_t)i };
        junk_dm(id);
    }
    size_t l0 = g_lines.size();
    send_box(A, G, 2, K2);   /* the box comes */
    run(200);
    CHECK(count_lines("under the new key", l0) == 1, "the waiting text shown once its box came");
}

static void s_pendage(void)
{
    boot_B();
    Board A = mk(0xAA, 0x00, 0x01);
    join(A);
    uint8_t G[3] = { 0x6A, 0x11, 0xF9 }, K1[32], K2[32];
    chat_random(K1, 32);
    chat_random(K2, 32);
    invite(A, G, K1, 1, { A.id, g_self });
    const char *txt = "sent long ago";
    auto t = grp_frame(A.id, G, K2, 2, CHAT_K_TEXT, (const uint8_t *)txt, (int)strlen(txt), arc4random());
    meshOnChat(A.id, t.data(), (uint8_t)t.size());
    for (int i = 0; i < 6; ++i) {   /* a board's key heard every 15 s: each a kick */
        run(15000);
        uint8_t id[3] = { 0x44, 0x00, (uint8_t)i }, sk[32], pk[32];
        chat_x25519_keygen(sk, pk);
        send_key(id, pk);
        run(40);
    }
    size_t l0 = g_lines.size();
    send_box(A, G, 2, K2);
    run(200);
    CHECK(count_lines("sent long ago", l0) == 0, "90 s later the waiting text is gone (its 20 s)");
}

static void s_keyq(void)
{
    boot_B();
    for (int i = 0; i < 12; ++i) {   /* sealed junk DMs from 12 made-up ids: B asks for their keys */
        uint8_t id[3] = { 0x33, 0x00, (uint8_t)i };
        junk_dm(id);
    }
    size_t l0 = g_lines.size();
    console("all " + b64s("hello fleet"));
    CHECK(count_lines("OK chat", l0) == 1 && count_lines("busy", l0) == 0, "B's own message still goes");
}

/* the copies of message mid B sent, as times after the first */
static std::vector<uint32_t> copy_times(uint32_t mid, size_t s0 = 0)
{
    std::vector<uint32_t> t;
    for (size_t i = s0; i < g_sent.size(); ++i) {
        chat_msg_t m;
        if (chat_parse(g_sent[i].data(), (int)g_sent[i].size(), &m) && m.mid == mid && m.kind == CHAT_K_TEXT) t.push_back(g_sentAt[i]);
    }
    for (size_t i = t.size(); i-- > 0;) t[i] -= t[0];
    return t;
}
/* A board that scans, its visits [p + k * cycle, + RS_VISIT_MS): the first of the copies (times
 * after the first) it hears, -1 none. (A frame takes about 5 ms on the air at LR 250 kbps.) */
static int heard_at(const std::vector<uint32_t> &t, uint32_t p)
{
    const uint32_t cycle = RS_VISIT_MS + RS_EVERY_MS;
    for (uint32_t c : t) {
        uint32_t ph = (c + cycle - p % cycle) % cycle;
        if (ph + 5 <= RS_VISIT_MS) return (int)c;
    }
    return -1;
}

static void s_copies(void)
{
    boot_B();
    Board A = mk(0xAA, 0x00, 0x05), C = mk(0xCC, 0x00, 0x05);
    join(A);
    join(C);
    // a DM to A, no receipt: every copy
    size_t s0 = g_sent.size();
    console(hex3(A.id) + " " + b64s("on my way"));
    uint32_t mid = last_mid();
    run(50);
    CHECK(chat_rcpt_wait(), "its copies going, no receipt yet: the receipts are waited for (a scan here gives up the radio)");
    run(2950);
    CHECK(!chat_rcpt_wait(), "no receipt, 0.8 s after its last copy: no longer waited for");
    std::vector<uint32_t> t = copy_times(mid, s0);
    uint32_t gapMax = 0;
    for (size_t i = 1; i < t.size(); ++i) gapMax = std::max(gapMax, t[i] - t[i - 1]);
    CHECK(t.size() == 11, "a DM with no receipt: 11 copies (%zu)", t.size());
    CHECK(gapMax <= 140 && gapMax + 5 < RS_VISIT_MS, "closer than a visit is long (%u ms apart at most)", gapMax);
    CHECK(!t.empty() && t.back() + RS_VISIT_MS >= RS_VISIT_MS + RS_EVERY_MS, "for longer than a visit's gap (%u ms)", t.empty() ? 0 : t.back());
    // every phase of a scanning board's visits hears one, within 1.3 s; the copies before missed half
    const uint32_t cycle = RS_VISIT_MS + RS_EVERY_MS;
    std::vector<uint32_t> before = { 0, 500, 1500 };
    int worst = 0, missed = 0, phases = 0, beforeMissed = 0;
    long sum = 0;
    for (uint32_t p = 0; p < cycle; p += 5, phases++) {
        int h = heard_at(t, p);
        if (h < 0) missed++;
        else {
            worst = std::max(worst, h);
            sum += h;
        }
        if (heard_at(before, p) < 0) beforeMissed++;
    }
    CHECK(missed == 0, "a scanning board hears one at every phase of its visits (%d of %d missed)", missed, phases);
    CHECK(worst <= 1300, "within 1.3 s (%d ms at worst)", worst);
    CHECK(beforeMissed * 100 >= phases * 40, "the copies at 0, 0.5 and 1.5 s: %d of %d phases heard none", beforeMissed, phases);
    printf("copies: %zu, %u ms apart at most; a scanning board hears one at every phase, %ld ms on average, %d at worst; "
           "the copies before (0, 0.5, 1.5 s) missed %d %% of the phases\n",
           t.size(), gapMax, phases ? sum / phases : 0, worst, phases ? beforeMissed * 100 / phases : 0);
    // A's receipt after its first copy: no more
    s0 = g_sent.size();
    console(hex3(A.id) + " " + b64s("heard?"));
    mid = last_mid();
    run(200);
    uint8_t b[64];
    int n = chat_build_report(mid, g_self, 0, nullptr, b, sizeof b);
    size_t l0 = g_lines.size();
    CHECK(chat_rcpt_wait(), "a DM's receipt waited for");
    meshOnChat(A.id, b, (uint8_t)n);
    CHECK(count_lines("CHATACK", l0) == 1, "A's receipt: CHATACK");
    CHECK(!chat_rcpt_wait(), "its receipt in: nothing waited for");
    size_t at = copy_times(mid, s0).size();
    run(6000);
    t = copy_times(mid, s0);
    CHECK(t.size() == at && at <= 3, "the receipt ends the copies (%zu, %zu by then)", t.size(), at);
    // the fleet's, with two nodes heard: both receipts
    g_nodes = 2;
    s0 = g_sent.size();
    console("all " + b64s("anyone near the gate"));
    mid = last_mid();
    run(200);
    n = chat_build_report(mid, g_self, 0, nullptr, b, sizeof b);
    meshOnChat(A.id, b, (uint8_t)n);
    size_t one = copy_times(mid, s0).size();
    run(240);
    CHECK(copy_times(mid, s0).size() > one, "the fleet's: one receipt of two, the copies go on");
    meshOnChat(C.id, b, (uint8_t)n);
    size_t two = copy_times(mid, s0).size();
    run(6000);
    CHECK(copy_times(mid, s0).size() == two && two < 11, "both: no more (%zu)", two);
    // a group of three (B, A, C), sealed under its own key: the same copies as the fleet's, a scanning
    // member hears one at every phase; they go on until both other members have it
    uint8_t G[3] = { 0x6A, 0x11, 0x05 }, info[CHAT_TEXT_MAX];
    int ni = info_bytes(info, 1, { g_self, A.id, C.id });
    console("info g" + hex3(G) + " " + b64(info, ni));
    run(1500);   /* (its boxes, then its info) */
    s0 = g_sent.size();
    console("g" + hex3(G) + " " + b64s("group: at the gate") + " !");
    mid = last_mid();
    run(3000);
    std::vector<uint32_t> tg = copy_times(mid, s0);
    int gMissed = 0, gWorst = 0;
    for (uint32_t p = 0; p < cycle; p += 5) {
        int h = heard_at(tg, p);
        if (h < 0) gMissed++;
        else gWorst = std::max(gWorst, h);
    }
    CHECK(tg.size() == 11 && gMissed == 0 && gWorst == worst, "a group's text: the fleet's copies, heard at every phase (%zu, %d missed, %d ms at worst)",
          tg.size(), gMissed, gWorst);
    s0 = g_sent.size();
    console("g" + hex3(G) + " " + b64s("group: anyone") + " !");
    mid = last_mid();
    run(200);
    n = chat_build_report(mid, g_self, 0, nullptr, b, sizeof b);
    meshOnChat(A.id, b, (uint8_t)n);
    one = copy_times(mid, s0).size();
    run(240);
    CHECK(copy_times(mid, s0).size() > one, "a group's: one member's receipt of two, the copies go on");
    meshOnChat(C.id, b, (uint8_t)n);
    two = copy_times(mid, s0).size();
    run(6000);
    CHECK(copy_times(mid, s0).size() == two && two < 11, "both members': no more (%zu)", two);
    printf("group: %zu copies, heard at every phase, %d ms at worst, as the fleet's\n", tg.size(), gWorst);
}

static void s_receipt(void)
{
    boot_B();
    Board A = mk(0xAA, 0x00, 0x01);
    join(A);
    size_t l0 = g_lines.size();
    console(hex3(A.id) + " " + b64s("are you there"));
    uint32_t mid = 0;
    for (size_t i = l0; i < g_lines.size(); ++i)
        if (sscanf(g_lines[i].c_str(), "OK chat %u", &mid) == 1) break;
    uint8_t b[64], fake[3] = { 0x58, 0x58, 0x58 };
    int n = chat_build_report(mid, g_self, 0, nullptr, b, sizeof b);
    l0 = g_lines.size();
    meshOnChat(fake, b, (uint8_t)n);
    run(20000);
    CHECK(count_lines("CHATACK", l0) == 0, "a receipt from another node: no CHATACK");
    CHECK(count_lines("again", l0) >= 1, "and its retries go on");
    l0 = g_lines.size();
    meshOnChat(A.id, b, (uint8_t)n);
    CHECK(count_lines("CHATACK", l0) == 1, "A's own receipt: CHATACK");
}

static void s_x25519(void)
{
    boot_B();
    std::vector<Board> P;
    for (int i = 0; i < 12; ++i) {
        P.push_back(mk(0x40, 0x00, (uint8_t)i, false));
        send_key(P.back().id, P.back().pk);
        g_now += 8000;   /* (8 new boards a minute) */
    }
    int x0 = g_chat_x25519_calls;
    for (int r = 0; r < 2; ++r)
        for (auto &p : P) junk_dm(p.id);   /* 24 sealed DMs, garbage inside: what one drain may bring */
    CHECK(g_chat_x25519_calls - x0 <= 2, "24 sealed DMs in one pass: %d X25519s (two a pass)", g_chat_x25519_calls - x0);
    run(2000);
    CHECK(g_chat_x25519_calls - x0 <= 12, "once a node: %d", g_chat_x25519_calls - x0);
    for (int i = 0; i < 12; ++i) {   /* B's app writes to all 12; nobody answers; B's frames then full */
        console(hex3(P[i].id) + " " + b64s("ping"));
        run(300);
    }
    g_sendOk = false;
    run(8000);
    int x1 = g_chat_x25519_calls;
    for (int i = 0; i < 10; ++i) {
        g_now += 20;
        chat_service();
    }
    CHECK(g_chat_x25519_calls - x1 == 0, "the frames full: no X25519 in 10 passes (%d)", g_chat_x25519_calls - x1);
}

/* A voice frame of a conversation (TALK's version 2: talk_core.h), from `from`, sealed under key's
 * voice key (raw: under key itself, as a board that got it wrong would); its codec bytes an ADPCM
 * header and data. */
static std::vector<uint8_t> voice_frame(const uint8_t from[3], uint8_t ck, const uint8_t to[3], const uint8_t key[32], uint16_t epoch,
                                        uint8_t sess, uint16_t seq, const char *data, bool raw = false)
{
    uint8_t plain[200] = {}, vk[32], out[256];
    plain[0] = 2 << 4 | 1;   /* version 2, IMA ADPCM */
    plain[1] = sess;
    plain[2] = (uint8_t)seq;
    plain[3] = (uint8_t)(seq >> 8);
    plain[5] = ck;
    memcpy(plain + 6, to, 3);
    int dn = (int)strlen(data);
    memcpy(plain + 12, data, (size_t)dn);   /* after the ADPCM state (3 bytes, zero) */
    if (raw) memcpy(vk, key, 32);
    else chat_voice_key(key, vk);
    int n = chat_voice_seal(vk, from, plain, 12 + dn, epoch, nullptr, out, sizeof out);
    return std::vector<uint8_t>(out, out + n);
}
/* what B opens of it: its codec data past the ADPCM state ("" when it does not open) */
static std::string voice_rx(const uint8_t from[3], const std::vector<uint8_t> &f)
{
    uint8_t plain[256];
    int n = chat_voice_rx(from, f.data(), (int)f.size(), plain, sizeof plain);
    return n > 12 ? std::string((const char *)plain + 12, (size_t)(n - 12)) : std::string();
}

/* TALK's voice in a conversation (chat_voice_tx, chat_voice_rx): a direct message's under its DM
 * key's voice key, opened only on the node it is for; a group's under its key's, only a member's;
 * the key before for a moment after a change; a wrong key, a changed header, another node's: never */
static void s_voice(void)
{
    boot_B();
    Board A = mk(0xAA, 0x00, 0x01), C = mk(0xCC, 0x00, 0x01), X = mk(0x58, 0x00, 0x01), O = mk(0x0D, 0x00, 0x01, false);
    join(A);
    join(C);
    uint8_t dkA[32], k0A[32];
    dmkey(A, A.id, dkA);
    k0key(A, A.id, k0A);
    // a direct message's voice
    auto f = voice_frame(A.id, CHAT_VOICE_DM, g_self, dkA, 0, 7, 0, "voice to B");
    CHECK(voice_rx(A.id, f) == "voice to B", "A's voice to B opens on B");
    CHECK(voice_rx(C.id, f).empty(), "the same frame claimed by C: not opened");
    auto fc = voice_frame(A.id, CHAT_VOICE_DM, C.id, dkA, 0, 7, 1, "voice to C");
    CHECK(voice_rx(A.id, fc).empty(), "a direct message's voice for another node: not this board's");
    auto fr = voice_frame(A.id, CHAT_VOICE_DM, g_self, dkA, 0, 7, 2, "under the DM key", true);
    CHECK(voice_rx(A.id, fr).empty(), "under the DM key itself (not its voice key): not opened");
    auto ft = f;
    ft[2] ^= 1;   /* its frame number: in the header, so in the additional data */
    CHECK(voice_rx(A.id, ft).empty(), "a changed header: not opened");
    ft = f;
    ft[ft.size() - 20] ^= 1;
    CHECK(voice_rx(A.id, ft).empty(), "a changed byte of the voice: not opened");
    size_t l0 = g_lines.size();
    auto f0 = voice_frame(A.id, CHAT_VOICE_DM, g_self, k0A, 0, 7, 3, "under X25519 alone");
    CHECK(voice_rx(A.id, f0).empty() && count_lines("CHATNOTE {\"id\":\"AA0001\",\"why\":\"old\"}", l0) == 1,
          "under their X25519 key's voice key alone: not opened, said as a board from before");
    size_t s0 = g_sent.size();
    auto fx = voice_frame(X.id, CHAT_VOICE_DM, g_self, dkA, 0, 1, 0, "x");
    CHECK(voice_rx(X.id, fx).empty(), "from a node whose key is not here: not opened");
    run(100);
    CHECK(asked_key(X.id, s0), "its key asked for");
    // B's own over to A: the voice key A works out
    uint8_t vk[32], want[32];
    uint16_t ep = 9;
    CHECK(chat_voice_tx(CHAT_VOICE_DM, A.id, vk, &ep) == 1 && ep == 0, "B's over to A: its voice key here at once (made ahead of time)");
    chat_voice_key(dkA, want);
    CHECK(!memcmp(vk, want, 32) && memcmp(vk, dkA, 32), "their post-quantum key's voice key, never the key itself");
    chat_voice_key(k0A, want);
    CHECK(memcmp(vk, want, 32) != 0, "never X25519's alone");
    CHECK(chat_voice_tx(CHAT_VOICE_DM, X.id, vk, &ep) == 0, "to a node whose key is not here: not yet");
    CHECK(chat_voice_tx(0, A.id, vk, &ep) == -1, "the fleet's room has no key of its own: not one of these");
    // a board from before ML-KEM (its KEY said its X25519 key alone): refused at once (-2), nothing asked of it
    send_key(O.id, O.pk);
    run(40);
    size_t sO = g_sent.size();
    CHECK(chat_voice_tx(CHAT_VOICE_DM, O.id, vk, &ep) == -2, "B's over to O, a board from before ML-KEM: refused at once (-2)");
    run(3000);
    CHECK(kex_to(O.id, sO) == 0, "no exchange begun with it (%d frames)", kex_to(O.id, sO));
    // a group's voice
    uint8_t G[3] = { 0x6A, 0x11, 0xB2 }, Gn[3] = { 0x6A, 0x11, 0xB3 }, K1[32], K2[32];
    chat_random(K1, 32);
    chat_random(K2, 32);
    invite(A, G, K1, 1, { A.id, g_self, C.id });
    CHECK(in_groups(G), "invited by A: in the group");
    auto g1 = voice_frame(C.id, CHAT_VOICE_GRP, G, K1, 1, 3, 0, "group voice");
    CHECK(voice_rx(C.id, g1) == "group voice", "a member's voice in the group opens");
    auto gx = voice_frame(X.id, CHAT_VOICE_GRP, G, K1, 1, 3, 1, "not a member");
    CHECK(voice_rx(X.id, gx).empty(), "one not in the group, even with its key: not opened");
    auto gw = voice_frame(C.id, CHAT_VOICE_GRP, G, K2, 1, 3, 2, "another key");
    CHECK(voice_rx(C.id, gw).empty(), "under another key: not opened");
    auto ge = voice_frame(C.id, CHAT_VOICE_GRP, G, K1, 1, 3, 3, "epoch");
    ge[9] ^= 1;   /* its epoch: in the additional data */
    CHECK(voice_rx(C.id, ge).empty(), "a changed epoch: not opened");
    CHECK(chat_voice_tx(CHAT_VOICE_GRP, G, vk, &ep) == 1 && ep == 1, "B's over in the group: its key's, epoch 1");
    chat_voice_key(K1, want);
    CHECK(!memcmp(vk, want, 32), "the group key's voice key");
    CHECK(chat_voice_tx(CHAT_VOICE_GRP, Gn, vk, &ep) == -1, "a group B is not in: not one it can talk in");
    // A takes C out: its info under K1, then K2 in a box
    send_info(A, G, K1, 1, 2, { A.id, g_self });
    send_box(A, G, 2, K2);
    run(100);
    auto o1 = voice_frame(A.id, CHAT_VOICE_GRP, G, K1, 1, 4, 0, "under the key before");
    CHECK(voice_rx(A.id, o1) == "under the key before", "the key before: still opened a moment after the change");
    auto o2 = voice_frame(A.id, CHAT_VOICE_GRP, G, K2, 2, 4, 1, "under the new key");
    CHECK(voice_rx(A.id, o2) == "under the new key", "the new key");
    auto oc = voice_frame(C.id, CHAT_VOICE_GRP, G, K2, 2, 5, 0, "C taken out");
    CHECK(voice_rx(C.id, oc).empty(), "C, taken out: not opened, whatever key it has");
    CHECK(chat_voice_tx(CHAT_VOICE_GRP, G, vk, &ep) == 1 && ep == 2, "B's next over: under the new key (epoch %u)", ep);
    g_now += 20000;
    CHECK(voice_rx(A.id, o1).empty(), "the key before, past its moment: not opened");
}

static void s_fuzz(void)
{
    boot_B();
    Board A = mk(0xAA, 0x00, 0x01), Y = mk(0x59, 0x00, 0x01);
    join(A);
    join(Y);
    uint8_t G[3] = { 0x6A, 0x11, 0xF8 }, KG[32], info[CHAT_TEXT_MAX], dkA[32];
    chat_random(KG, 32);
    invite(A, G, KG, 1, { A.id, g_self, Y.id });
    dmkey(A, A.id, dkA);
    long iters = getenv("ITERS") ? atol(getenv("ITERS")) : 20000;
    for (long it = 0; it < iters; ++it) {
        uint8_t b[256];
        int n = 0;
        uint32_t r = arc4random();
        chat_msg_t m = {};
        m.mid = arc4random() & 0xFF;   /* few numbers: pictures and copies collide */
        uint8_t data[CHAT_PIECE];
        arc4random_buf(data, sizeof data);
        for (auto &c : data) c &= 0x7F;
        int dl = 1 + (int)(arc4random() % CHAT_PIECE);
        switch (r % 9) {
        case 0:
            n = 1 + (int)(arc4random() % 235);
            arc4random_buf(b, (size_t)n);
            b[0] = (uint8_t)(0x10 | (b[0] & 0x0F));
            break;
        case 1:
            m.flags = CHAT_F_DM;
            memcpy(m.to, g_self, 3);
            m.kind = CHAT_K_TEXT;
            m.text = (const char *)data;
            m.textLen = dl > 180 ? 180 : dl;
            n = chat_build_sealed(&m, dkA, 0, A.id, b, sizeof b);
            break;
        case 2:
            m.xk = CHAT_X_GRP;
            memcpy(m.to, G, 3);
            m.kind = arc4random() & 1 ? CHAT_K_INFO : CHAT_K_TEXT;
            if (m.kind == CHAT_K_INFO) {
                m.text = (const char *)info;
                m.textLen = info_bytes(info, (uint16_t)arc4random(), { A.id, g_self, Y.id });
            } else {
                m.text = (const char *)data;
                m.textLen = dl > 180 ? 180 : dl;
            }
            n = chat_build_sealed(&m, KG, 1, arc4random() & 1 ? A.id : Y.id, b, sizeof b);
            break;
        case 3: {
            int pn = 1 + (int)(arc4random() % 4), idx = (int)(arc4random() % pn), len = idx == pn - 1 ? dl : CHAT_PIECE;
            m.flags = CHAT_F_DM;
            memcpy(m.to, g_self, 3);
            n = chat_build_piece_sealed(&m, dkA, 0, A.id, idx, pn, data, len, b, sizeof b);
            break;
        }
        case 4: {
            int pn = 1 + (int)(arc4random() % 4), idx = (int)(arc4random() % pn), len = idx == pn - 1 ? dl : CHAT_PIECE;
            m.xk = CHAT_X_GRP;
            memcpy(m.to, G, 3);
            n = chat_build_piece_sealed(&m, KG, 1, A.id, idx, pn, data, len, b, sizeof b);
            break;
        }
        case 5: {
            uint8_t k[32], dk[32];
            arc4random_buf(k, 32);
            dmkey(Y, Y.id, dk);
            n = chat_build_box(m.mid, g_self, dk, Y.id, G, (uint16_t)(1 + arc4random() % 3), k, b, sizeof b);
            break;
        }
        case 6: {
            uint8_t pk[32];
            arc4random_buf(pk, 32);
            n = chat_build_key(m.mid, arc4random() & 1 ? g_self : nullptr, arc4random() & 1 ? pk : nullptr, arc4random() & 1 ? pk : nullptr, b, sizeof b);
            break;
        }
        case 7: {
            uint8_t have[CHAT_BITS];
            arc4random_buf(have, sizeof have);
            n = chat_build_report(m.mid, g_self, (int)(arc4random() % 129), have, b, sizeof b);
            break;
        }
        case 8: {
            int pn = 1 + (int)(arc4random() % 4), idx = (int)(arc4random() % pn), len = idx == pn - 1 ? dl : CHAT_PIECE;
            n = chat_build_piece(&m, idx, pn, data, len, b, sizeof b);
            break;
        }
        }
        if (n <= 0) continue;
        int flips = (int)(arc4random() % 4);
        for (int k = 0; k < flips; ++k) b[arc4random() % (unsigned)n] ^= (uint8_t)(1u << (arc4random() % 8));
        if (arc4random() % 8 == 0) n = 1 + (int)(arc4random() % (unsigned)n);
        uint8_t rnd[3] = { 0x66, 0x00, (uint8_t)(arc4random() % 40) };
        const uint8_t *from = (r >> 8) % 3 == 0 ? A.id : (r >> 8) % 3 == 1 ? Y.id : rnd;
        meshOnChat(from, b, (uint8_t)n);
        if (it % 32 == 0) run(60);
        if (it % 5000 == 0) {
            console("keys");
            console("list");
            console("groups");
            g_lines.clear();
            g_sent.clear();
        }
    }
    CHECK(true, "%ld frames through, no sanitizer report", iters);
}

/* the flags B keeps with id's key in a copy of its keys (-1: not there) */
static int kept_flags(const std::vector<uint8_t> &b, const uint8_t id[3])
{
    if (b.size() < 38 || (b[0] != 1 && b[0] != 2)) return -1;
    size_t o = 37;
    int np = b[o++];
    for (int i = 0; i < np && o + 36 <= b.size(); ++i) {
        if (!memcmp(&b[o], id, 3)) return b[o + 3];
        o += 36 + ((b[o + 3] & 1) ? 32 : 0);
    }
    return -1;
}
/* the flags B keeps with group g's key in a copy of its keys (-1: not there) */
static int kept_gflags(const std::vector<uint8_t> &b, const uint8_t g[3])
{
    if (b.size() < 38 || b[0] != 2) return -1;
    size_t o = 37;
    int np = b[o++];
    for (int i = 0; i < np && o + 36 <= b.size(); ++i) o += 36 + ((b[o + 3] & 1) ? 32 : 0);
    if (o >= b.size()) return -1;
    int ng = b[o++];
    for (int i = 0; i < ng && o + 41 <= b.size(); ++i) {
        int flags = b[o + 3], mn = b[o + 40];
        bool match = !memcmp(&b[o], g, 3);
        o += 41 + 3 * mn;
        if (o >= b.size()) return -1;
        o += 1 + 3 * b[o];
        if (match) return flags;
    }
    return -1;
}
/* B's key frames (its own and the chat keys it kept), as a board's flash: B restarts from them */
static std::vector<uint8_t> nvs_keys(const uint8_t sk[32], std::vector<std::pair<const Board *, uint8_t>> peers)
{
    std::vector<uint8_t> k = { 2, 9, 0, 0, 0 };
    k.insert(k.end(), sk, sk + 32);
    k.push_back((uint8_t)peers.size());
    for (auto &p : peers) {
        k.insert(k.end(), { p.first->id[0], p.first->id[1], p.first->id[2], p.second });
        k.insert(k.end(), p.first->pk, p.first->pk + 32);
    }
    return k;
}
/* the keys' trailer as this firmware writes it, after the groups: B's identity seed (made here), each
 * board's identity key's hash (its own, as its KEY said it) */
static void nvs_trailer(std::vector<uint8_t> &k, std::vector<const Board *> peers)
{
    uint8_t seed[MLKEM768_SEED];
    chat_random(seed, sizeof seed);
    k.insert(k.end(), { 'P', 'Q', 1, 1 });
    k.insert(k.end(), seed, seed + sizeof seed);
    k.push_back((uint8_t)peers.size());
    for (const Board *p : peers) {
        k.insert(k.end(), { p->id[0], p->id[1], p->id[2], 1 });
        k.insert(k.end(), p->s->kh, p->s->kh + 32);
    }
}

static void s_pq(void)
{
    boot_B();
    Board P = mk(0x50, 0x51, 0x01);
    uint32_t t0 = g_now;
    send_key(P.id, P.pk);
    // keys made ahead of time: nothing waiting, the two make a key of their own once B hears P
    CHECK(run_until([&] { return paired(P); }, 10000), "B and P made a key of their own ahead of time");
    printf("pq: a key of their own made %u ms after B heard P, nothing waiting for it\n", g_now - t0);
    uint8_t k0[32], pk[32];
    k0key(P, P.id, k0);
    dmkey(P, P.id, pk);
    // a picture: its pieces at once, under the key
    uint8_t pic[300];
    chat_random(pic, sizeof pic);
    size_t s0 = g_sent.size(), l0 = g_lines.size();
    console("picbegin " + hex3(P.id) + " 300");
    unsigned pmid = 0;
    for (size_t i = l0; i < g_lines.size(); ++i) sscanf(g_lines[i].c_str(), "OK chat picbegin %u", &pmid);
    console("picdata 0 " + b64(pic, sizeof pic));
    t0 = g_now;
    console("picsend");
    CHECK(pmid && count_lines("OK chat pic ", l0) == 1 && count_lines("ERR", l0) == 0, "a picture to P: taken (OK), no ERR");
    run(100);
    auto pf = dm_frames(P.id, pmid, s0, CHAT_K_PIECE);
    CHECK(!pf.empty() && g_sentAt[pf[0]] - t0 <= 60 && kex_to(P.id, s0) == 0, "its pieces at once (%u ms), no exchange waited for",
          pf.empty() ? 0 : g_sentAt[pf[0]] - t0);
    int kind = pf.empty() ? 0 : sim_open(P, pf[0]);
    CHECK(kind == CHAT_PQ_K_CUR, "P opens a piece with the key the two made (%d)", kind);
    // a text now: at once, under the key, never under K0
    run(1000);
    s0 = g_sent.size();
    l0 = g_lines.size();
    console(hex3(P.id) + " " + b64s("hello P"));
    uint32_t mid = last_mid();
    run(100);
    auto tf = dm_frames(P.id, mid, s0);
    std::string txt;
    CHECK(!tf.empty() && sim_open(P, tf[0], &txt) == CHAT_PQ_K_CUR && txt == "hello P", "B's DM to P: at once, under the key, read by P");
    chat_msg_t m;
    uint8_t plain[256];
    CHECK(!tf.empty() && chat_parse(g_sent[tf[0]].data(), (int)g_sent[tf[0]].size(), &m) && !chat_open(&m, k0, g_self, plain),
          "not under their X25519 key alone");
    // the app told what the DMs stand on
    l0 = g_lines.size();
    console("keys");
    CHECK(line_has("CHATKEY {\"id\":\"505101\"", "\"pq\":\"up\",\"mlkem\":1", l0), "chat keys: P's DMs under a post-quantum key, P has ML-KEM");
    l0 = g_lines.size();
    console("pq");
    CHECK(line_has("CHATPQ {\"id\":\"505101\",\"pq\":\"up\",\"mlkem\":1", "", l0) && count_lines("OK chat pq ", l0) == 1, "chat pq: P's key up");
    // P's DM under it: shown on B, sealed; one under K0 alone: not taken, the app told (a board from before)
    auto f = dm_frame(P, pk, "hello B", arc4random());
    l0 = g_lines.size();
    meshOnChat(P.id, f.data(), (uint8_t)f.size());
    run(40);
    CHECK(line_has("CHAT {\"from\":\"505101\"", "\"sealed\":1", l0), "P's DM under the key: shown on B, sealed");
    f = dm_frame(P, k0, "under K0", arc4random());
    l0 = g_lines.size();
    meshOnChat(P.id, f.data(), (uint8_t)f.size());
    run(40);
    CHECK(count_lines("CHAT {\"from\":\"505101\"", l0) == 0 && count_lines("CHATNOTE {\"id\":\"505101\",\"why\":\"old\"}", l0) == 1,
          "a DM under K0 alone: not taken, CHATNOTE old");
    // an over: under the key's voice key, both ways
    uint8_t vk[32], want[32];
    uint16_t ep = 9;
    CHECK(chat_voice_tx(CHAT_VOICE_DM, P.id, vk, &ep) == 1 && ep == 0, "B's over to P: its voice key here");
    chat_voice_key(pk, want);
    CHECK(!memcmp(vk, want, 32), "the post-quantum key's voice key");
    auto vf = voice_frame(P.id, CHAT_VOICE_DM, g_self, pk, 0, 3, 0, "voice to B");
    CHECK(voice_rx(P.id, vf) == "voice to B", "P's over under the key: opens on B");
    // B keeps that P has ML-KEM, with its key
    run(3000);
    CHECK(kept_flags(g_nvs["chat/keys"], P.id) >= 0 && (kept_flags(g_nvs["chat/keys"], P.id) & 2), "B kept P's ML-KEM with its key (flags %d)",
          kept_flags(g_nvs["chat/keys"], P.id));
    // P restarts and the mesh hears it (its boot count, under the fleet key): B's key with it gone at
    // once, a new one made with nothing waiting; B's next DM at once under it
    sim_boot(P.s);
    meshOnPeerRestart(P.id);
    CHECK(b_pq(P.id) != "up", "P restarted: B's key with it gone at once");
    t0 = g_now;
    CHECK(run_until([&] { return paired(P); }, 10000), "a new one made at once");
    printf("pq: a new key of their own %u ms after P's restart was heard\n", g_now - t0);
    s0 = g_sent.size();
    console(hex3(P.id) + " " + b64s("after your restart"));
    mid = last_mid();
    run(100);
    tf = dm_frames(P.id, mid, s0);
    txt.clear();
    CHECK(!tf.empty() && sim_open(P, tf[0], &txt) == CHAT_PQ_K_CUR && txt == "after your restart", "B's DM after it: at once, read by P");
    // a restart the mesh did not hear (no fleet key, or B's replay windows full): B's DM under the key
    // P lost does not open there; the two make a new one, and B's message is read on its retry
    sim_boot(P.s);
    s0 = g_sent.size();
    console(hex3(P.id) + " " + b64s("after a restart not heard"));
    mid = last_mid();
    tf = dm_frames(P.id, mid, s0);
    CHECK(!tf.empty() && sim_open(P, tf[0]) == 0, "B's DM under the key P lost: not opened there");
    CHECK(run_until([&] { return paired(P); }, 10000), "P and B make a new key");
    uint32_t first = g_sentAt[tf.back()];
    run_until([&] {
        auto v = dm_frames(P.id, mid, s0);
        return !v.empty() && g_sentAt[v.back()] > first + 2000;
    }, 8000);
    tf = dm_frames(P.id, mid, s0);
    txt.clear();
    CHECK(!tf.empty() && g_sentAt[tf.back()] > first + 2000 && sim_open(P, tf.back(), &txt) == CHAT_PQ_K_CUR && txt == "after a restart not heard",
          "B's retry under the new key: P reads it");
}

static void s_pqknown(void)
{
    uint8_t sk[32], pk[32];
    chat_x25519_keygen(sk, pk);
    memcpy(g_pkB, pk, 32);
    Board P = mk(0x50, 0x51, 0x02);
    P.s->away = true;
    auto k = nvs_keys(sk, { { &P, 2 } });   /* P's key, flags 2: it has ML-KEM */
    k.push_back(0);                         /* no groups */
    nvs_trailer(k, { &P });                 /* (B ran this firmware before: P's identity key's hash kept) */
    g_nvs["chat/keys"] = k;
    size_t l0 = g_lines.size();
    console("keys");   /* (an app that knows keys) */
    CHECK(line_has("CHATKEY {\"id\":\"505102\"", "\"mlkem\":1", l0), "kept: P has ML-KEM");
    size_t s0 = g_sent.size();
    l0 = g_lines.size();
    console(hex3(P.id) + " " + b64s("are you there"));
    uint32_t mid = last_mid();
    CHECK(count_lines("OK chat", l0) == 1, "taken (it waits on the board)");
    uint8_t vk[32];
    uint16_t ep;
    int overs = 0;
    for (int i = 0; i < 43; ++i) {
        run(1000);
        if (chat_voice_tx(CHAT_VOICE_DM, P.id, vk, &ep) != 0) overs++;
    }
    CHECK(dm_frames(P.id, mid, s0).empty(), "nothing of it under X25519 alone while P is away");
    CHECK(overs == 0, "an over to P refused all the while (talk again in a moment): %d let through", overs);
    CHECK(count_lines("CHATNOTE", l0) == 0 && count_lines("ERR", l0) == 0, "no note yet");
    run(3000);
    CHECK(count_lines("CHATNOTE {\"id\":\"505102\",\"why\":\"late\",\"mid\":" + std::to_string(mid) + "}", l0) == 1, "given up after 45 s: CHATNOTE late");
    CHECK(dm_frames(P.id, mid, s0).empty(), "and never sent");
    {
        size_t lk = g_lines.size();
        console("list");
        bool said = false;
        for (size_t i = lk; i < g_lines.size(); ++i)
            said |= g_lines[i].rfind("CHAT {", 0) == 0 && g_lines[i].find("\"mid\":" + std::to_string(mid) + ",") != std::string::npos &&
                    g_lines[i].find("\"failed\":\"late\"") != std::string::npos;
        CHECK(said, "the board's list says it again as not sent (failed late), for an app that was away");
    }
    int kx = kex_to(P.id, s0);
    printf("pqknown: %d exchange frames to an away board in 46 s\n", kx);
    CHECK(kx > 0 && kx <= 2 * CHAT_PQ_ROUNDS_SILENT * 2 * CHAT_PQ_OFFER_N, "exchanges rationed (%d frames)", kx);
    // a group of B, A (with ML-KEM) and P (away): A's box at once (their key made ahead of time); P's
    // waits for a key of their own, never under X25519 alone; the group's info goes after A's box and
    // does not wait for P's past INFO_HOLD_MS (10 s)
    Board A = mk(0xAA, 0x00, 0x07);
    join(A);
    uint8_t G[3] = { 0x6A, 0x11, 0x77 }, info[CHAT_TEXT_MAX];
    int ni = info_bytes(info, 1, { g_self, A.id, P.id });
    s0 = g_sent.size();
    uint32_t t0 = g_now;
    console("info g" + hex3(G) + " " + b64(info, ni));
    uint32_t infoAt = 0, boxAAt = 0;
    bool boxP = false;
    auto scan = [&] {
        for (size_t i = s0; i < g_sent.size(); ++i) {
            chat_msg_t m;
            if (!chat_parse(g_sent[i].data(), (int)g_sent[i].size(), &m)) continue;
            if (m.kind == CHAT_K_BOX && !memcmp(m.to, A.id, 3) && !boxAAt) boxAAt = g_sentAt[i];
            if (m.kind == CHAT_K_BOX && !memcmp(m.to, P.id, 3)) boxP = true;
            if (m.kind == CHAT_K_INFO && m.sealed && !memcmp(m.to, G, 3) && !infoAt) infoAt = g_sentAt[i];
        }
    };
    run(12000);
    scan();
    CHECK(boxAAt && boxAAt - t0 < 1000, "A's box at once (%u ms)", boxAAt - t0);
    CHECK(infoAt > boxAAt && infoAt - t0 >= 10000 && infoAt - t0 <= 10600, "the info after A's box, not held for P's past 10 s (%u ms)",
          infoAt - t0);
    CHECK(!boxP, "P's box waits for a key of their own");
    run(40000);
    scan();
    CHECK(!boxP, "P's box never under X25519 alone (given up after 45 s)");
    // P's firmware put back to one from before: `chat pq forget`, then asked, no answer: given up at once
    l0 = g_lines.size();
    console("pq forget " + hex3(P.id));
    CHECK(count_lines("OK chat pq forget 505102", l0) == 1 && !line_has("CHATKEY {\"id\":\"505102\"", "\"mlkem\":1", l0), "chat pq forget");
    s0 = g_sent.size();
    l0 = g_lines.size();
    console(hex3(P.id) + " " + b64s("old firmware now?"));
    mid = last_mid();
    std::string note = "CHATNOTE {\"id\":\"505102\",\"why\":\"noanswer\",\"mid\":" + std::to_string(mid) + "}";
    CHECK(run_until([&] { return count_lines(note, l0) == 1; }, 15000), "asked, no answer: given up (CHATNOTE noanswer)");
    CHECK(dm_frames(P.id, mid, s0).empty(), "never under X25519 alone");
    CHECK(chat_voice_tx(CHAT_VOICE_DM, P.id, vk, &ep) == -2, "an over refused (-2)");
    run(3000);
    CHECK(kept_flags(g_nvs["chat/keys"], P.id) == 0, "kept: P no longer known to have ML-KEM (flags %d)", kept_flags(g_nvs["chat/keys"], P.id));
}

/* a board from before ML-KEM: its KEY says its X25519 key alone, so nothing ever goes to it, not even an
 * exchange (CHATNOTE "noanswer" at once for a text and a picture, an over refused); what it sends under
 * X25519 alone not taken (CHATNOTE "old", once in a while); its KEY asked for again after it restarts;
 * updated, its KEY says its identity key's hash: a key of their own, and its DMs go */
static void s_old(void)
{
    boot_B();
    Board O = mk(0x0D, 0x00, 0x01, false);
    O.s->answers = true;
    size_t s0 = g_sent.size(), l0 = g_lines.size();
    send_key(O.id, O.pk);
    run(40000);
    CHECK(kex_to(O.id, s0) == 0, "B never asked O (its KEY said it is from before): %d frames", kex_to(O.id, s0));
    CHECK(b_pq(O.id) == "silent", "O from before: silent (%s)", b_pq(O.id).c_str());
    l0 = g_lines.size();
    console("pq");
    CHECK(line_has("CHATPQ {\"id\":\"0D0001\"", "\"old\":1", l0), "chat pq: O from before");
    // a text to O: taken, given up at once; never sent
    s0 = g_sent.size();
    l0 = g_lines.size();
    console(hex3(O.id) + " " + b64s("hello old"));
    uint32_t mid = last_mid();
    run(100);
    std::string note = "CHATNOTE {\"id\":\"0D0001\",\"why\":\"noanswer\",\"mid\":" + std::to_string(mid) + "}";
    CHECK(count_lines("OK chat", l0) == 1 && count_lines(note, l0) == 1, "a DM to O: CHATNOTE noanswer at once");
    CHECK(dm_frames(O.id, mid, s0).empty() && kex_to(O.id, s0) == 0, "nothing sent, nothing asked");
    // a picture: the same
    uint8_t pic[120];
    chat_random(pic, sizeof pic);
    l0 = g_lines.size();
    console("picbegin " + hex3(O.id) + " 120");
    unsigned pmid = 0;
    for (size_t i = l0; i < g_lines.size(); ++i) sscanf(g_lines[i].c_str(), "OK chat picbegin %u", &pmid);
    console("picdata 0 " + b64(pic, sizeof pic));
    console("picsend");
    run(200);
    CHECK(pmid && count_lines("CHATNOTE {\"id\":\"0D0001\",\"why\":\"noanswer\",\"pic\":" + std::to_string(pmid) + "}", l0) == 1 &&
              dm_frames(O.id, pmid, s0, CHAT_K_PIECE).empty(),
          "a picture to O: CHATNOTE noanswer, no piece sent");
    {
        size_t lk = g_lines.size();
        console("list");
        int said = 0;
        for (size_t i = lk; i < g_lines.size(); ++i) {
            const std::string &x = g_lines[i];
            bool f = x.find("\"failed\":\"noanswer\"") != std::string::npos;
            if (f && x.rfind("CHAT {", 0) == 0 && x.find("\"mid\":" + std::to_string(mid) + ",") != std::string::npos) said |= 1;
            if (f && x.rfind("CHATPIC {", 0) == 0 && x.find("\"mid\":" + std::to_string(pmid) + ",") != std::string::npos) said |= 2;
        }
        CHECK(said == 3, "the board's list: the text and the picture said as not sent (failed noanswer)");
    }
    // an over: refused
    uint8_t vk[32];
    uint16_t ep;
    CHECK(chat_voice_tx(CHAT_VOICE_DM, O.id, vk, &ep) == -2, "an over to O: refused (-2)");
    // what O sends under X25519 alone: not taken, said once in a while
    uint8_t k0[32];
    k0key(O, O.id, k0);
    l0 = g_lines.size();
    auto f = dm_frame(O, k0, "from before", arc4random());
    meshOnChat(O.id, f.data(), (uint8_t)f.size());
    run(40);
    CHECK(count_lines("CHAT {\"from\":\"0D0001\"", l0) == 0 && count_lines("CHATNOTE {\"id\":\"0D0001\",\"why\":\"old\"}", l0) == 1,
          "O's DM under X25519 alone: not taken, CHATNOTE old");
    f = dm_frame(O, k0, "from before, again", arc4random());
    meshOnChat(O.id, f.data(), (uint8_t)f.size());
    uint8_t G[3] = { 0x6A, 0x11, 0x0D }, K[32];
    chat_random(K, 32);
    send_box(O, G, 1, K);   /* its invitation: its box under X25519 alone */
    send_info(O, G, K, 1, 1, { O.id, g_self });
    run(40);
    CHECK(count_lines("CHAT {\"from\":\"0D0001\"", l0) == 0 && !in_groups(G), "nor its next DM, nor its invitation");
    CHECK(count_lines("CHATNOTE", l0) == 1, "said once in a while, not every time (%d)", count_lines("CHATNOTE", l0));
    // O away a while and back: still nothing (its firmware is what its KEY said)
    O.s->away = true;
    run(CHAT_PQ_GONE_MS + 15000);
    O.s->away = false;
    s0 = g_sent.size();
    run(60000);
    CHECK(kex_to(O.id, s0) == 0, "away a while and back: nothing (%d frames)", kex_to(O.id, s0));
    // O restarts (the mesh hears it), still from before: its KEY asked for, it says the same, nothing more
    meshOnPeerRestart(O.id);
    s0 = g_sent.size();
    run(60000);
    CHECK(asked_key(O.id, s0) && kex_to(O.id, s0) == 0, "after its restart: its KEY asked for (%d), no exchange (%d frames)", asked_key(O.id, s0),
          kex_to(O.id, s0));
    CHECK(b_pq(O.id) == "silent", "still from before (%s)", b_pq(O.id).c_str());
    // O's firmware updated (ML-KEM now) and it restarts: its KEY asked for, with the hash now: a key of their own
    sim_boot(O.s);
    s0 = g_sent.size();
    uint32_t t0 = g_now;
    meshOnPeerRestart(O.id);
    CHECK(run_until([&] { return paired(O); }, 30000), "O updated: a key of their own made");
    printf("old: a board updated keyed %u ms after its restart was heard\n", g_now - t0);
    CHECK(asked_key(O.id, s0), "its KEY asked for at once");
    uint8_t dk[32];
    dmkey(O, O.id, dk);
    b_text(hex3(O.id), "welcome back");
    CHECK(open_last_dm(O.id, dk) == "welcome back", "and B's DMs go to it, under it");
}

/* group keys kept from before post-quantum keys */
static void s_oldgroup(void)
{
    uint8_t sk[32], pk[32];
    chat_x25519_keygen(sk, pk);
    memcpy(g_pkB, pk, 32);
    Board A = mk(0xAA, 0x00, 0x09);
    uint8_t G[3] = { 0x6A, 0x11, 0xC1 }, H[3] = { 0x6A, 0x11, 0xC2 }, J[3] = { 0x6A, 0x11, 0xC3 }, KG[32], KH[32], KJ[32];
    chat_random(KG, 32);
    chat_random(KH, 32);
    chat_random(KJ, 32);
    auto k = nvs_keys(sk, { { &A, 2 } });   /* A's key, flags 2: it has ML-KEM */
    k.push_back(3);                         /* three groups of B and A, their keys from before (no flag 4) */
    for (int j = 0; j < 3; ++j) {
        const uint8_t *g = j == 0 ? G : j == 1 ? H : J, *key = j == 0 ? KG : j == 1 ? KH : KJ;
        k.insert(k.end(), { g[0], g[1], g[2], 0, 1, 0, 1, 0 });   /* flags, epoch 1, info version 1 */
        k.insert(k.end(), key, key + 32);
        k.insert(k.end(), { 2, g_self[0], g_self[1], g_self[2], A.id[0], A.id[1], A.id[2] });   /* its members */
        k.push_back(0);   /* said to: none */
    }
    g_nvs["chat/keys"] = k;
    g_nvs["chat/groups"] = { G[0], G[1], G[2], H[0], H[1], H[2], J[0], J[1], J[2] };
    console("keys");   /* (an app that knows keys) */
    join(A);
    CHECK(in_groups(G) && in_groups(H) && in_groups(J), "B in its three groups, their keys from before kept");
    // A's message and over under G's key from before: not taken
    size_t l0 = g_lines.size();
    const char *txt = "under the old key";
    auto t = grp_frame(A.id, G, KG, 1, CHAT_K_TEXT, (const uint8_t *)txt, (int)strlen(txt), arc4random());
    meshOnChat(A.id, t.data(), (uint8_t)t.size());
    run(40);
    CHECK(count_lines("under the old key", l0) == 0 && count_lines("CHATNOTE {\"id\":\"AA0009\",\"why\":\"old\"}", l0) == 1,
          "a message under a group key from before: not taken, said");
    auto v = voice_frame(A.id, CHAT_VOICE_GRP, G, KG, 1, 3, 0, "old group voice");
    CHECK(voice_rx(A.id, v).empty(), "nor an over");
    // B's next message in G: a new key first, boxed to A under their post-quantum key; nothing under the old one
    size_t s0 = g_sent.size();
    b_text_to_group(G, "new key first");
    uint16_t ep = grp_epoch(G, s0);
    CHECK(ep == 2 && !grp_any(G, KG, s0), "B's message under a new key (epoch %u), never the one from before", ep);
    run(1500);
    uint8_t dkA[32], g[3], k2[32];
    uint16_t bep = 0;
    dmkey(A, A.id, dkA);
    CHECK(open_box_to(A.id, dkA, g, &bep, k2, s0) && !memcmp(g, G, 3) && bep == 2 && grp_has(G, k2, "new key first", s0),
          "A gets it in a box under their post-quantum key");
    auto t2 = grp_frame(A.id, G, k2, 2, CHAT_K_TEXT, (const uint8_t *)"under the new key", 17, arc4random());
    l0 = g_lines.size();
    meshOnChat(A.id, t2.data(), (uint8_t)t2.size());
    run(40);
    CHECK(count_lines("under the new key", l0) == 1, "A's message under the new key: taken");
    // an over in H (its key from before): a new key first (talk again in a moment), then under it
    uint8_t vk[32];
    uint16_t vep = 0;
    s0 = g_sent.size();
    CHECK(chat_voice_tx(CHAT_VOICE_GRP, H, vk, &vep) == 0, "an over in a group whose key is from before: a new key first");
    CHECK(chat_voice_tx(CHAT_VOICE_GRP, H, vk, &vep) == 1 && vep == 2, "then under it (epoch %u)", vep);
    run(1500);
    CHECK(open_box_to(A.id, dkA, g, &bep, k2, s0) && !memcmp(g, H, 3) && bep == 2, "its box to A");
    // B's app leaves J (its key from before): nothing goes, B out of it on its own
    uint8_t info[CHAT_TEXT_MAX];
    int n = info_bytes(info, 2, { A.id });
    s0 = g_sent.size();
    l0 = g_lines.size();
    console("info g" + hex3(J) + " " + b64(info, n));
    run(500);
    bool any = false;
    for (size_t i = s0; i < g_sent.size(); ++i) {
        chat_msg_t m;
        if (chat_parse(g_sent[i].data(), (int)g_sent[i].size(), &m) && chat_is_grp(&m) && !memcmp(m.to, J, 3)) any = true;
    }
    CHECK(count_lines("OK chat", l0) == 1 && !any, "a leave under a key from before: OK, nothing sent");
    CHECK(!in_groups(J), "B out of it");
    l0 = g_lines.size();
    console("keys");
    CHECK(count_lines("\"g\":\"6A11C3\"", l0) == 0, "and its key gone");
    // kept: G's and H's keys now post-quantum ones
    run(3000);
    int fg = kept_gflags(g_nvs["chat/keys"], G), fh = kept_gflags(g_nvs["chat/keys"], H);
    CHECK(fg >= 0 && (fg & 4) && fh >= 0 && (fh & 4) && kept_gflags(g_nvs["chat/keys"], J) < 0, "kept: G and H under post-quantum keys (%d, %d), J gone",
          fg, fh);
}

/* the ML-KEM identity and the boards' identity hashes kept: read back from the keys' trailer (a seed
 * lost from NVS and SPIFFS put back from it); a copy of the keys from firmware before identity keys (no
 * trailer, no seed): an identity made and kept, each board's hash asked for over the mesh (its KEY) and
 * a key of their own made; saved, the trailer has both */
static void s_pqid(void)
{
    uint8_t sk[32], pk[32];
    chat_x25519_keygen(sk, pk);
    memcpy(g_pkB, pk, 32);
    Board M = mk(0x4D, 0x00, 0x01), N = mk(0x4E, 0x00, 0x01);
    M.s->answers = N.s->answers = true;
    // this firmware's copy: the trailer with B's seed and M's hash (N's not heard yet)
    auto k = nvs_keys(sk, { { &M, 2 }, { &N, 2 } });
    k.push_back(0);   /* no groups */
    std::vector<uint8_t> seed(MLKEM768_SEED);
    nvs_trailer(k, { &M });
    std::copy(k.end() - (1 + 36) - MLKEM768_SEED, k.end() - (1 + 36), seed.begin());
    g_nvs["chat/keys"] = k;   /* (no "pqs" in NVS or SPIFFS: lost) */
    uint8_t kh[32];
    seed_kh(seed.data(), kh);
    size_t l0 = g_lines.size();
    console("keys");
    CHECK(count_lines(fphex(pk, kh), l0) == 1 && line_has("\"state\":\"me\"", fphex(pk, kh), l0), "B's identity from the trailer");
    CHECK(line_has("CHATKEY {\"id\":\"4D0001\"", fphex(M), l0), "M's hash from the trailer (its safety code)");
    CHECK(line_has("CHATKEY {\"id\":\"4E0001\"", fphex(N.pk, nullptr), l0), "N's: none kept yet");
    CHECK(g_nvs["chat/pqs"] == seed && g_fs["/chatpqs"] == seed, "the seed put back in NVS and SPIFFS");
    // M and N heard: M's key made at once; N's hash asked for (its KEY), then its key
    M.s->heard = N.s->heard = true;
    size_t s0 = g_sent.size();
    CHECK(run_until([&] { return paired(M) && paired(N); }, 60000), "keys made with M and N");
    CHECK(asked_key_any(N.id, s0), "N's KEY asked for (its hash not kept)");
    l0 = g_lines.size();
    console("keys");
    CHECK(line_has("CHATKEY {\"id\":\"4E0001\"", fphex(N), l0), "N's hash kept with its key (its safety code now)");
    run(3000);
    const std::vector<uint8_t> &kb = g_nvs["chat/keys"];
    std::vector<uint8_t> khN(N.s->kh, N.s->kh + 32), khM(M.s->kh, M.s->kh + 32);
    CHECK(std::search(kb.begin(), kb.end(), seed.begin(), seed.end()) != kb.end() &&
              std::search(kb.begin(), kb.end(), khM.begin(), khM.end()) != kb.end() &&
              std::search(kb.begin(), kb.end(), khN.begin(), khN.end()) != kb.end(),
          "saved: the trailer has the seed and both hashes");
}

/* updated from firmware before identity keys: its copy has no trailer, NVS and SPIFFS no seed */
static void s_upgrade(void)
{
    uint8_t sk[32], pk[32];
    chat_x25519_keygen(sk, pk);
    memcpy(g_pkB, pk, 32);
    Board P = mk(0x50, 0x00, 0x01);
    P.s->answers = true;
    auto k = nvs_keys(sk, { { &P, 2 } });
    k.push_back(0);
    g_nvs["chat/keys"] = k;
    size_t l0 = g_lines.size();
    console("keys");
    CHECK(count_lines("post-quantum identity made", l0) == 1, "an identity made at once (the radio up)");
    CHECK(g_nvs.count("chat/pqs") && g_fs.count("/chatpqs"), "and kept");
    uint8_t kh[32];
    seed_kh(g_nvs["chat/pqs"].data(), kh);
    CHECK(line_has("\"state\":\"me\"", fphex(pk, kh), l0), "B's safety code covers it");
    P.s->heard = true;
    size_t s0 = g_sent.size();
    CHECK(run_until([&] { return paired(P); }, 60000), "a key of their own with P");
    CHECK(asked_key_any(P.id, s0), "P's KEY asked for");
    bool said = false;
    for (size_t i = s0; i < g_sent.size(); ++i) {
        chat_msg_t m;
        if (chat_parse(g_sent[i].data(), (int)g_sent[i].size(), &m) && m.kind == CHAT_K_KEY && m.textLen == CHAT_KEY_LEN && !memcmp(m.text, pk, 32) &&
            !memcmp(m.text + 32, kh, 32))
            said = true;
    }
    CHECK(said, "B's KEY says its hash");
}

/* unsealed DMs and invitations (an app or a board from before keys): never taken */
static void s_unsealed(void)
{
    boot_B();
    Board A = mk(0xAA, 0x00, 0x0B), C = mk(0xCC, 0x00, 0x0B), D = mk(0xDD, 0x00, 0x0B);
    join(A);
    send_key(C.id, C.pk);
    send_key(D.id, D.pk);
    // an unsealed DM from A (a board whose keys are here)
    chat_msg_t m = {};
    m.flags = CHAT_F_DM;
    memcpy(m.to, g_self, 3);
    m.mid = arc4random();
    m.kind = CHAT_K_TEXT;
    m.text = "plain dm";
    m.textLen = 8;
    uint8_t b[256];
    int n = chat_build(&m, b, sizeof b);
    size_t l0 = g_lines.size();
    meshOnChat(A.id, b, (uint8_t)n);
    run(40);
    CHECK(count_lines("plain dm", l0) == 0 && count_lines("CHATNOTE {\"id\":\"AA000B\",\"why\":\"old\"}", l0) == 1, "an unsealed DM: not taken, said");
    m.mid = arc4random();
    n = chat_build(&m, b, sizeof b);
    l0 = g_lines.size();
    meshOnChat(A.id, b, (uint8_t)n);
    run(40);
    CHECK(count_lines("plain dm", l0) == 0 && count_lines("CHATNOTE", l0) == 0, "its next: not taken, said once in a while");
    g_now += 11 * 60 * 1000;
    m.mid = arc4random();
    n = chat_build(&m, b, sizeof b);
    l0 = g_lines.size();
    meshOnChat(A.id, b, (uint8_t)n);
    run(40);
    CHECK(count_lines("CHATNOTE {\"id\":\"AA000B\",\"why\":\"old\"}", l0) == 1, "said again after 10 min");
    // an unsealed invitation from C listing B (a board from before keys): not taken, said
    uint8_t G[3] = { 0x6A, 0x11, 0xD1 }, info[CHAT_TEXT_MAX];
    int ni = info_bytes(info, 1, { C.id, g_self });
    chat_msg_t im = {};
    im.xk = CHAT_X_GRP;
    memcpy(im.to, G, 3);
    im.mid = arc4random();
    im.kind = CHAT_K_INFO;
    im.text = (const char *)info;
    im.textLen = ni;
    n = chat_build(&im, b, sizeof b);
    l0 = g_lines.size();
    meshOnChat(C.id, b, (uint8_t)n);
    run(40);
    CHECK(!in_groups(G) && count_lines("CHATINFO", l0) == 0 && count_lines("CHATNOTE {\"id\":\"CC000B\",\"why\":\"old\"}", l0) == 1,
          "an unsealed invitation: not taken, said");
    // one of another group, B not in it: dropped, nothing said
    uint8_t H[3] = { 0x6A, 0x11, 0xD2 };
    ni = info_bytes(info, 1, { D.id, C.id });
    memcpy(im.to, H, 3);
    im.mid = arc4random();
    im.textLen = ni;
    n = chat_build(&im, b, sizeof b);
    l0 = g_lines.size();
    meshOnChat(D.id, b, (uint8_t)n);
    run(40);
    CHECK(count_lines("CHATINFO", l0) == 0 && count_lines("CHATNOTE", l0) == 0, "another group's: dropped, nothing said");
    // the fleet's room: as always
    chat_msg_t fm = {};
    fm.mid = arc4random();
    fm.kind = CHAT_K_TEXT;
    fm.text = "fleet hello";
    fm.textLen = 11;
    n = chat_build(&fm, b, sizeof b);
    l0 = g_lines.size();
    meshOnChat(D.id, b, (uint8_t)n);
    run(40);
    CHECK(count_lines("fleet hello", l0) == 1, "the fleet's room: taken as always");
}

struct Scenario {
    const char *name;
    void (*fn)(void);
};
static const Scenario k_all[] = {
    { "happy", s_happy },       { "oldapp", s_oldapp },       { "identity", s_identity },   { "unpack", s_unpack },       { "unpack2", s_unpack_both }, { "unpack3", s_unpack_tmp },
    { "evict", s_evict },       { "forged", s_forged },       { "removed", s_removed },     { "preempt", s_preempt },
    { "oldkey", s_oldkey },     { "race", s_race },           { "rejoin", s_rejoin },       { "grpevict", s_grpevict },
    { "picmerge", s_picmerge }, { "replay", s_replay },       { "pendflush", s_pendflush }, { "pendage", s_pendage },
    { "keyq", s_keyq },         { "receipt", s_receipt },     { "x25519", s_x25519 },       { "voice", s_voice },
    { "copies", s_copies },     { "pq", s_pq },               { "pqknown", s_pqknown },     { "old", s_old },
    { "oldgroup", s_oldgroup }, { "unsealed", s_unsealed },   { "fuzz", s_fuzz },       { "pqid", s_pqid },
    { "upgrade", s_upgrade },
};

int main(int argc, char **argv)
{
    int pass = 0, fail = 0;
    for (const auto &s : k_all) {
        if (argc > 1 && strcmp(argv[1], s.name) != 0) continue;
        fflush(stdout);
        int fd[2];
        if (pipe(fd) != 0) return 2;
        pid_t pid = fork();
        if (pid == 0) {   /* a board of its own */
            close(fd[0]);
            s.fn();
            int r[2] = { g_pass, g_fail };
            if (write(fd[1], r, sizeof r) != sizeof r) _exit(3);
            fflush(stdout);
            _exit(g_fail ? 1 : 0);
        }
        close(fd[1]);
        int r[2] = { 0, 0 }, st = 0;
        ssize_t got = read(fd[0], r, sizeof r);
        close(fd[0]);
        waitpid(pid, &st, 0);
        if (got != sizeof r || !WIFEXITED(st) || WEXITSTATUS(st) > 1) {
            printf("FAIL %s: the scenario did not finish (status %d)\n", s.name, st);
            fail++;
            continue;
        }
        pass += r[0];
        fail += r[1];
    }
    printf("%d passed, %d failed\n", pass, fail);
    return fail ? 1 : 0;
}
