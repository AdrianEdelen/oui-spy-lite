/* chat_core.c - CHAT's message and bookkeeping (chat_core.h). */
#include "chat_core.h"

#include "chat_crypto.h"

#include <string.h>

/* The length of the UTF-8 sequence at s (n bytes left), 0 when it is not one. */
static int utf8_len(const unsigned char *s, int n)
{
    unsigned c = s[0];
    if (c < 0x80) return 1;
    int len;
    unsigned cp;
    if ((c & 0xE0) == 0xC0) { len = 2; cp = c & 0x1F; }
    else if ((c & 0xF0) == 0xE0) { len = 3; cp = c & 0x0F; }
    else if ((c & 0xF8) == 0xF0) { len = 4; cp = c & 0x07; }
    else return 0;
    if (len > n) return 0;
    for (int i = 1; i < len; ++i) {
        if ((s[i] & 0xC0) != 0x80) return 0;
        cp = cp << 6 | (s[i] & 0x3F);
    }
    if ((len == 2 && cp < 0x80) || (len == 3 && cp < 0x800) || (len == 4 && cp < 0x10000)) return 0;   /* overlong */
    if (cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) return 0;
    return len;
}

bool chat_utf8_ok(const char *s, int n)
{
    const unsigned char *u = (const unsigned char *)s;
    for (int i = 0; i < n;) {
        int l = utf8_len(u + i, n - i);
        if (!l) return false;
        i += l;
    }
    return true;
}

uint32_t chat_timer_s(int code)
{
    static const uint32_t s[CHAT_TIMER_MAX + 1] = { 0, 30, 5 * 60, 60 * 60, 24 * 60 * 60, 7 * 24 * 60 * 60 };
    return code > 0 && code <= CHAT_TIMER_MAX ? s[code] : 0;
}

/* The header (and the ext bytes when ext): its length. */
static int put_head(uint8_t *out, uint8_t flags, uint32_t mid, const uint8_t to[3], bool ext, uint8_t xk, uint8_t timer)
{
    out[0] = (uint8_t)(CHAT_WIRE_VER << 4 | (flags & 0x0F) | (ext ? CHAT_F_EXT : 0));
    out[1] = (uint8_t)mid;
    out[2] = (uint8_t)(mid >> 8);
    out[3] = (uint8_t)(mid >> 16);
    out[4] = (uint8_t)(mid >> 24);
    memcpy(out + 5, to, 3);
    if (!ext) return CHAT_HDR_LEN;
    out[CHAT_HDR_LEN] = xk;
    out[CHAT_HDR_LEN + 1] = timer;
    return CHAT_HDR_LEN + CHAT_EXT_LEN;
}

int chat_build(const chat_msg_t *m, uint8_t *out, int cap)
{
    bool info = m->kind == CHAT_K_INFO, dm = (m->flags & CHAT_F_DM) != 0, grp = (m->xk & CHAT_X_GRP) != 0;
    if (m->textLen <= 0 || m->textLen > CHAT_TEXT_MAX || (!info && !chat_utf8_ok(m->text, m->textLen))) return 0;
    if ((dm && grp) || m->timer > CHAT_TIMER_MAX || (m->xk & ~(CHAT_X_GRP | CHAT_X_INFO))) return 0;
    uint8_t xk = (uint8_t)((m->xk & CHAT_X_GRP) | (info ? CHAT_X_INFO : 0));
    bool ext = xk || m->timer;
    int n = (ext ? CHAT_HDR_LEN + CHAT_EXT_LEN : CHAT_HDR_LEN) + m->textLen;
    if (n > cap) return 0;
    static const uint8_t all[3] = { 0, 0, 0 };
    int h = put_head(out, dm ? CHAT_F_DM : 0, m->mid, dm || grp ? m->to : all, ext, xk, m->timer);
    memcpy(out + h, m->text, (size_t)m->textLen);
    return n;
}

bool chat_parse(const uint8_t *in, int n, chat_msg_t *m)
{
    if (n <= CHAT_HDR_LEN || in[0] >> 4 != CHAT_WIRE_VER) return false;
    uint8_t f = in[0] & 0x0F;
    if ((f & CHAT_F_PIC) && (f & CHAT_F_ACK)) return false;
    memset(m, 0, sizeof *m);
    m->flags = f;
    m->mid = (uint32_t)in[1] | (uint32_t)in[2] << 8 | (uint32_t)in[3] << 16 | (uint32_t)in[4] << 24;
    memcpy(m->to, in + 5, 3);
    const uint8_t *b = in + CHAT_HDR_LEN;
    int len = n - CHAT_HDR_LEN;
    if (f & CHAT_F_EXT) {
        if (len < CHAT_EXT_LEN || (f & CHAT_F_ACK)) return false;   /* a report has no ext */
        m->xk = b[0];
        m->timer = b[1];
        /* an xk bit or a timer this version does not know: a later kind, for newer boards */
        if ((m->xk & ~(CHAT_X_GRP | CHAT_X_INFO | CHAT_X_SEAL | CHAT_X_KEY | CHAT_X_BOX)) || m->timer > CHAT_TIMER_MAX) return false;
        /* a box: to one node, sealed, nothing else */
        if ((m->xk & CHAT_X_BOX) && (m->xk != (CHAT_X_BOX | CHAT_X_SEAL) || !(f & CHAT_F_DM) || (f & CHAT_F_PIC) || m->timer)) return false;
        if ((m->xk & CHAT_X_GRP) && (f & CHAT_F_DM)) return false;
        if ((m->xk & CHAT_X_INFO) && (f & CHAT_F_PIC)) return false;
        if ((m->xk & CHAT_X_KEY) && ((m->xk & ~CHAT_X_KEY) || (f & CHAT_F_PIC) || m->timer)) return false;   /* a key alone */
        b += CHAT_EXT_LEN;
        len -= CHAT_EXT_LEN;
        if (m->xk & CHAT_X_KEY) {   /* a board's public keys, or (none) a request for them */
            if (len != 0 && len != CHAT_KEY_OLD && len != CHAT_KEY_LEN) return false;
            m->kind = CHAT_K_KEY;
            m->text = (const char *)b;
            m->textLen = len;
            return true;
        }
        if (len <= 0) return false;
        if (m->xk & CHAT_X_SEAL) {
            m->sealed = true;
            if (m->xk & CHAT_X_GRP) {   /* a group's key epoch */
                if (len < 2) return false;
                m->epoch = (uint16_t)(b[0] | b[1] << 8);
                b += 2;
                len -= 2;
            }
            if (len < CHAT_SALT_LEN) return false;   /* the nonce's own random bytes */
            m->salt = b;
            b += CHAT_SALT_LEN;
            len -= CHAT_SALT_LEN;
        }
    } else if (f & CHAT_F_PIC) {
        return false;                                               /* a piece always has ext */
    }
    if (f & CHAT_F_ACK) {
        /* to the message's sender, n pieces at most, exactly their bitmap, no bit past n */
        int pn = b[0], bytes = (pn + 7) / 8;
        if (!(f & CHAT_F_DM) || pn > CHAT_PIECES_MAX || len != 1 + bytes) return false;
        if (pn % 8 && (b[bytes] >> (pn % 8))) return false;
        m->kind = CHAT_K_REPORT;
        m->n = (uint8_t)pn;
        m->have = b + 1;
        return true;
    }
    int tag = m->sealed ? CHAT_TAG_LEN : 0;
    if (f & CHAT_F_PIC) {
        if (len < 3 + tag) return false;
        int idx = b[0], pn = b[1], dl = len - 2 - tag;
        if (pn == 0 || pn > CHAT_PIECES_MAX || idx >= pn || dl > CHAT_PIECE || (idx < pn - 1 && dl != CHAT_PIECE)) return false;
        m->kind = CHAT_K_PIECE;
        m->idx = (uint8_t)idx;
        m->n = (uint8_t)pn;
        m->text = (const char *)b + 2;
        m->textLen = dl;
        if (m->sealed) {
            m->frame = in;
            m->aadLen = (int)(b + 2 - in);
            m->tag = b + 2 + dl;
        }
        return true;
    }
    if (len - tag < 1 || len - tag > CHAT_TEXT_MAX) return false;
    if ((m->xk & CHAT_X_BOX) && len - tag != CHAT_BOX_LEN) return false;
    m->kind = (m->xk & CHAT_X_BOX) ? CHAT_K_BOX : (m->xk & CHAT_X_INFO) ? CHAT_K_INFO : CHAT_K_TEXT;
    m->text = (const char *)b;
    m->textLen = len - tag;
    if (m->sealed) {
        m->frame = in;
        m->aadLen = (int)(b - in);
        m->tag = b + m->textLen;
    }
    return true;
}

/* ---- keys of a conversation's own ---- */

void chat_hkdf(uint8_t *out, int n, const uint8_t *salt, int saltLen, const uint8_t *ikm, int ikmLen, const uint8_t *info, int infoLen)
{
    static const uint8_t zeros[32] = { 0 };
    uint8_t prk[32], t[32], buf[32 + 64 + 1];
    if (infoLen > 64 || n > 255 * 32) return;
    chat_hmac_sha256(prk, salt && saltLen ? salt : zeros, salt && saltLen ? (size_t)saltLen : 32, ikm, (size_t)ikmLen);
    int tlen = 0;
    for (int i = 1, o = 0; o < n; ++i) {
        int bl = tlen;
        memcpy(buf, t, (size_t)tlen);
        memcpy(buf + bl, info, (size_t)infoLen);
        bl += infoLen;
        buf[bl++] = (uint8_t)i;
        chat_hmac_sha256(t, prk, 32, buf, (size_t)bl);
        tlen = 32;
        int c = n - o < 32 ? n - o : 32;
        memcpy(out + o, t, (size_t)c);
        o += c;
    }
    memset(prk, 0, sizeof prk);
    memset(t, 0, sizeof t);
}

void chat_dm_key(uint8_t key[32], const uint8_t shared[32], const uint8_t a[3], const uint8_t b[3])
{
    static const char salt[] = "ouispy-chat-dm-v1";
    uint8_t info[6];
    bool ab = memcmp(a, b, 3) <= 0;
    memcpy(info, ab ? a : b, 3);
    memcpy(info + 3, ab ? b : a, 3);
    chat_hkdf(key, 32, (const uint8_t *)salt, (int)sizeof salt - 1, shared, 32, info, 6);
}

void chat_key_fp(uint8_t fp[8], const uint8_t pk[32], const uint8_t *kh)
{
    uint8_t in[64], h[32];
    memcpy(in, pk, 32);
    if (kh) memcpy(in + 32, kh, 32);
    chat_sha256(h, in, kh ? 64 : 32);
    memcpy(fp, h, 8);
}

/* A sealed frame's nonce: its sender, its number, its piece (0xFF: none) and its own 4 random bytes
 * (the salt, sent in the frame). A DM's key never changes, so the nonce must not repeat under it in
 * the life of two boards: a number alone (32 random bits) would, by the birthday bound, about once
 * in a hundred DMs that reach ten thousand messages; with the salt, 64 random bits a sender, once
 * in about 2^64 / n^2. A group's epoch needs no place in it: each epoch's key is a new random one. */
static void nonce_of(uint8_t nonce[12], const uint8_t sender[3], uint32_t mid, int idx, const uint8_t salt[CHAT_SALT_LEN])
{
    memcpy(nonce, sender, 3);
    nonce[3] = (uint8_t)mid;
    nonce[4] = (uint8_t)(mid >> 8);
    nonce[5] = (uint8_t)(mid >> 16);
    nonce[6] = (uint8_t)(mid >> 24);
    nonce[7] = idx < 0 ? 0xFF : (uint8_t)idx;
    memcpy(nonce + 8, salt, CHAT_SALT_LEN);
}

int chat_build_sealed(const chat_msg_t *m, const uint8_t key[32], uint16_t epoch, const uint8_t sender[3], uint8_t *out, int cap)
{
    bool info = m->kind == CHAT_K_INFO, dm = (m->flags & CHAT_F_DM) != 0, grp = (m->xk & CHAT_X_GRP) != 0;
    if (m->textLen <= 0 || m->textLen > CHAT_TEXT_MAX || (!info && !chat_utf8_ok(m->text, m->textLen))) return 0;
    if ((dm && grp) || m->timer > CHAT_TIMER_MAX) return 0;
    uint8_t xk = (uint8_t)((grp ? CHAT_X_GRP : 0) | (info ? CHAT_X_INFO : 0) | CHAT_X_SEAL);
    static const uint8_t all[3] = { 0, 0, 0 };
    int h = CHAT_HDR_LEN + CHAT_EXT_LEN + (grp ? 2 : 0) + CHAT_SALT_LEN;
    if (h + m->textLen + CHAT_TAG_LEN > cap) return 0;
    int o = put_head(out, dm ? CHAT_F_DM : 0, m->mid, dm || grp ? m->to : all, true, xk, m->timer);
    if (grp) {
        out[o++] = (uint8_t)epoch;
        out[o++] = (uint8_t)(epoch >> 8);
    }
    chat_random(out + o, CHAT_SALT_LEN);
    uint8_t nonce[12];
    nonce_of(nonce, sender, m->mid, -1, out + o);
    if (!chat_gcm_seal(key, nonce, out, (size_t)h, (const uint8_t *)m->text, (size_t)m->textLen, out + h, out + h + m->textLen, CHAT_TAG_LEN))
        return 0;
    return h + m->textLen + CHAT_TAG_LEN;
}

int chat_build_piece_sealed(const chat_msg_t *head, const uint8_t key[32], uint16_t epoch, const uint8_t sender[3], int idx, int n,
                            const uint8_t *data, int len, uint8_t *out, int cap)
{
    if (n < 1 || n > CHAT_PIECES_MAX || idx < 0 || idx >= n || len < 1 || len > CHAT_PIECE) return 0;
    if (idx < n - 1 && len != CHAT_PIECE) return 0;
    bool dm = (head->flags & CHAT_F_DM) != 0, grp = (head->xk & CHAT_X_GRP) != 0;
    if ((dm && grp) || head->timer > CHAT_TIMER_MAX) return 0;
    int h = CHAT_HDR_LEN + CHAT_EXT_LEN + (grp ? 2 : 0) + CHAT_SALT_LEN + 2;
    if (h + len + CHAT_TAG_LEN > cap) return 0;
    static const uint8_t all[3] = { 0, 0, 0 };
    int o = put_head(out, (uint8_t)(CHAT_F_PIC | (dm ? CHAT_F_DM : 0)), head->mid, dm || grp ? head->to : all, true,
                     (uint8_t)((grp ? CHAT_X_GRP : 0) | CHAT_X_SEAL), head->timer);
    if (grp) {
        out[o++] = (uint8_t)epoch;
        out[o++] = (uint8_t)(epoch >> 8);
    }
    const uint8_t *salt = out + o;
    chat_random(out + o, CHAT_SALT_LEN);
    o += CHAT_SALT_LEN;
    out[o++] = (uint8_t)idx;
    out[o++] = (uint8_t)n;
    uint8_t nonce[12];
    nonce_of(nonce, sender, head->mid, idx, salt);
    if (!chat_gcm_seal(key, nonce, out, (size_t)h, data, (size_t)len, out + h, out + h + len, CHAT_TAG_LEN)) return 0;
    return h + len + CHAT_TAG_LEN;
}

bool chat_open(chat_msg_t *m, const uint8_t key[32], const uint8_t sender[3], uint8_t *plain)
{
    if (!m->sealed || !m->frame || !m->tag || !m->salt) return false;
    uint8_t nonce[12];
    nonce_of(nonce, sender, m->mid, m->kind == CHAT_K_PIECE ? m->idx : -1, m->salt);
    if (!chat_gcm_open(key, nonce, m->frame, (size_t)m->aadLen, (const uint8_t *)m->text, (size_t)m->textLen, m->tag, CHAT_TAG_LEN, plain)) {
        memset(plain, 0, (size_t)m->textLen);   /* (what a failed open wrote is not to be read) */
        return false;
    }
    m->text = (const char *)plain;
    return true;
}

int chat_build_box(uint32_t mid, const uint8_t to[3], const uint8_t dmKey[32], const uint8_t sender[3], const uint8_t grp[3],
                   uint16_t epoch, const uint8_t key[32], uint8_t *out, int cap)
{
    uint8_t box[CHAT_BOX_LEN];
    memcpy(box, grp, 3);
    box[3] = (uint8_t)epoch;
    box[4] = (uint8_t)(epoch >> 8);
    memcpy(box + 5, key, 32);
    int h = CHAT_HDR_LEN + CHAT_EXT_LEN + CHAT_SALT_LEN, n = h + CHAT_BOX_LEN + CHAT_TAG_LEN;
    if (n > cap) return 0;
    int o = put_head(out, CHAT_F_DM, mid, to, true, CHAT_X_BOX | CHAT_X_SEAL, 0);
    chat_random(out + o, CHAT_SALT_LEN);
    uint8_t nonce[12];
    nonce_of(nonce, sender, mid, -1, out + o);
    bool ok = chat_gcm_seal(dmKey, nonce, out, (size_t)h, box, CHAT_BOX_LEN, out + h, out + h + CHAT_BOX_LEN, CHAT_TAG_LEN);
    memset(box, 0, sizeof box);
    return ok ? n : 0;
}

bool chat_open_box(chat_msg_t *m, const uint8_t dmKey[32], const uint8_t sender[3], uint8_t grp[3], uint16_t *epoch, uint8_t key[32])
{
    uint8_t plain[CHAT_TEXT_MAX];
    if (m->kind != CHAT_K_BOX || !chat_open(m, dmKey, sender, plain)) return false;
    memcpy(grp, plain, 3);
    *epoch = (uint16_t)(plain[3] | plain[4] << 8);
    memcpy(key, plain + 5, 32);
    memset(plain, 0, sizeof plain);
    return true;
}

int chat_build_key(uint32_t mid, const uint8_t to[3], const uint8_t *pk, const uint8_t *kh, uint8_t *out, int cap)
{
    static const uint8_t all[3] = { 0, 0, 0 };
    bool dm = to && memcmp(to, all, 3) != 0;
    int n = CHAT_HDR_LEN + CHAT_EXT_LEN + (pk ? (kh ? CHAT_KEY_LEN : CHAT_KEY_OLD) : 0);
    if (n > cap) return 0;
    int h = put_head(out, dm ? CHAT_F_DM : 0, mid, dm ? to : all, true, CHAT_X_KEY, 0);
    if (pk) memcpy(out + h, pk, 32);
    if (pk && kh) memcpy(out + h + 32, kh, 32);
    return n;
}

/* ---- a conversation's voice ---- */
void chat_voice_key(const uint8_t key[32], uint8_t vk[32])
{
    static const char info[] = "ouispy-chat-voice-v1";
    chat_hmac_sha256(vk, key, 32, (const uint8_t *)info, sizeof info - 1);
}

static void voice_nonce(uint8_t nonce[12], const uint8_t sender[3], const uint8_t *hdr, const uint8_t *salt)
{
    memcpy(nonce, sender, 3);
    nonce[3] = hdr[1];                         /* the over */
    nonce[4] = hdr[2];                         /* its frame's number */
    nonce[5] = hdr[3];
    nonce[6] = 0x56;                           /* 'V' */
    nonce[7] = 0;
    memcpy(nonce + 8, salt, CHAT_SALT_LEN);
}

/* The bytes before the sealed ones: the header, a group's epoch, the salt. */
static int voice_head_len(uint8_t ck) { return CHAT_VOICE_HDR + (ck == CHAT_VOICE_GRP ? 2 : 0) + CHAT_SALT_LEN; }

int chat_voice_seal(const uint8_t vk[32], const uint8_t sender[3], const uint8_t *plain, int n, uint16_t epoch, const uint8_t *salt,
                    uint8_t *out, int cap)
{
    if (!plain || n < CHAT_VOICE_HDR || (plain[0] >> 4) != 2 || (plain[5] != CHAT_VOICE_DM && plain[5] != CHAT_VOICE_GRP)) return 0;
    int h = voice_head_len(plain[5]), body = n - CHAT_VOICE_HDR;
    if (h + body + CHAT_TAG_LEN > cap) return 0;
    memcpy(out, plain, CHAT_VOICE_HDR);
    int o = CHAT_VOICE_HDR;
    if (plain[5] == CHAT_VOICE_GRP) {
        out[o++] = (uint8_t)(epoch & 0xff);
        out[o++] = (uint8_t)(epoch >> 8);
    }
    if (salt) memcpy(out + o, salt, CHAT_SALT_LEN);
    else chat_random(out + o, CHAT_SALT_LEN);
    uint8_t nonce[12];
    voice_nonce(nonce, sender, out, out + o);
    if (!chat_gcm_seal(vk, nonce, out, (size_t)h, plain + CHAT_VOICE_HDR, (size_t)body, out + h, out + h + body, CHAT_TAG_LEN)) return 0;
    return h + body + CHAT_TAG_LEN;
}

bool chat_voice_peek(const uint8_t *in, int n, uint8_t *ck, uint8_t to[3], uint16_t *epoch)
{
    if (!in || n < CHAT_VOICE_HDR || (in[0] >> 4) != 2 || (in[5] != CHAT_VOICE_DM && in[5] != CHAT_VOICE_GRP)) return false;
    if (n < voice_head_len(in[5]) + CHAT_TAG_LEN) return false;
    *ck = in[5];
    memcpy(to, in + 6, 3);
    *epoch = in[5] == CHAT_VOICE_GRP ? (uint16_t)(in[9] | in[10] << 8) : 0;
    return true;
}

int chat_voice_open(const uint8_t vk[32], const uint8_t sender[3], const uint8_t *in, int n, uint8_t *plain, int cap)
{
    uint8_t ck, to[3];
    uint16_t epoch;
    if (!chat_voice_peek(in, n, &ck, to, &epoch)) return 0;
    int h = voice_head_len(ck), body = n - h - CHAT_TAG_LEN;
    if (CHAT_VOICE_HDR + body > cap) return 0;
    uint8_t nonce[12];
    voice_nonce(nonce, sender, in, in + h - CHAT_SALT_LEN);
    if (!chat_gcm_open(vk, nonce, in, (size_t)h, in + h, (size_t)body, in + h + body, CHAT_TAG_LEN, plain + CHAT_VOICE_HDR)) {
        memset(plain, 0, (size_t)(CHAT_VOICE_HDR + body));
        return 0;
    }
    memcpy(plain, in, CHAT_VOICE_HDR);
    return CHAT_VOICE_HDR + body;
}

chat_peer_t *chat_peer_find(chat_peers_t *t, const uint8_t id[3])
{
    for (int i = 0; i < CHAT_PEERS; ++i)
        if (t->p[i].used && memcmp(t->p[i].id, id, 3) == 0) return &t->p[i];
    return NULL;
}

int chat_peer_heard(chat_peers_t *t, const uint8_t id[3], const uint8_t pk[32], const uint8_t *kh)
{
    chat_peer_t *p = chat_peer_find(t, id);
    if (p) {
        if (memcmp(p->pk, pk, 32) == 0) {
            if (!kh) {             /* the X25519 key alone, as a board from before says it */
                if (!p->hasKh) p->saidOld = true;
                return 0;
            }
            p->saidOld = false;
            if (p->hasKh && memcmp(p->kh, kh, 32) == 0) return 0;   /* the keys kept, said again */
            if (!p->hasKh) {       /* its identity key's hash for the first time: kept with the X25519 key */
                memcpy(p->kh, kh, 32);
                p->hasKh = true;
                return 2;
            }
            /* the same X25519 key with another identity key: a change */
        } else if (p->changed && memcmp(p->next, pk, 32) == 0 &&
                   (kh ? p->nextHasKh && memcmp(p->nextKh, kh, 32) == 0 : true)) {
            return 0;              /* the change already kept aside */
        }
        memcpy(p->next, pk, 32);   /* kept aside: the keys first heard stay, and stay used */
        if (kh) memcpy(p->nextKh, kh, 32);
        else memset(p->nextKh, 0, 32);
        p->nextHasKh = kh != NULL;
        p->changed = true;
        return -1;
    }
    p = NULL;
    for (int i = 0; i < CHAT_PEERS && !p; ++i)
        if (!t->p[i].used) p = &t->p[i];
    if (!p) return -2;             /* full: a key kept is never pushed out */
    memset(p, 0, sizeof *p);
    memcpy(p->id, id, 3);
    memcpy(p->pk, pk, 32);
    if (kh) memcpy(p->kh, kh, 32);
    p->hasKh = kh != NULL;
    p->saidOld = kh == NULL;
    p->used = true;
    return 1;
}

const uint8_t *chat_peer_key(const chat_peers_t *t, const uint8_t id[3])
{
    chat_peer_t *p = chat_peer_find((chat_peers_t *)t, id);
    return p ? p->pk : NULL;
}

bool chat_peer_trust(chat_peers_t *t, const uint8_t id[3], const uint8_t fp[8])
{
    chat_peer_t *p = chat_peer_find(t, id);
    if (!p || !p->changed) return false;
    uint8_t f[8];
    chat_key_fp(f, p->next, p->nextHasKh ? p->nextKh : NULL);
    if (memcmp(f, fp, 8) != 0) return false;   /* not the keys whose safety code was compared */
    memcpy(p->pk, p->next, 32);
    memcpy(p->kh, p->nextKh, 32);
    p->hasKh = p->nextHasKh;
    p->saidOld = !p->nextHasKh;
    memset(p->next, 0, 32);
    memset(p->nextKh, 0, 32);
    p->nextHasKh = false;
    p->changed = false;
    return true;
}

/* ---- the published vectors, against the primitives (chat_crypto.h) and the HKDF above ---- */

static void unhex(uint8_t *o, const char *h)
{
    for (; h[0] && h[1]; h += 2) {
        int a = h[0] <= '9' ? h[0] - '0' : (h[0] | 32) - 'a' + 10, b = h[1] <= '9' ? h[1] - '0' : (h[1] | 32) - 'a' + 10;
        *o++ = (uint8_t)(a << 4 | b);
    }
}

int chat_crypto_selftest(void (*say)(const char *what, bool ok))
{
    int bad = 0;
    uint8_t a[64], b[64], c[64], o[64], d[64];
#define VERDICT(name, cond)          \
    do {                             \
        bool ok_ = (cond);           \
        if (!ok_) ++bad;             \
        if (say) say((name), ok_);   \
    } while (0)
    /* RFC 7748 5.2, the first */
    unhex(a, "a546e36bf0527c9d3b16154b82465edd62144c0ac1fc5a18506a2244ba449ac4");
    unhex(b, "e6db6867583030db3594c1a424b15f7c726624ec26b3353b10a903a6d0ab1c4c");
    unhex(c, "c3da55379de9c6908e94ea4df28d084f32eccf03491c71f754b4075577a28552");
    VERDICT("x25519 rfc7748 5.2", chat_x25519(o, a, b) && memcmp(o, c, 32) == 0);
    /* RFC 7748 6.1: both public keys, the shared secret from both ends */
    unhex(a, "77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a");
    unhex(b, "5dab087e624a8a4b79e17f8b83800ee66f3bb1292618b6fd1c2f8b27ff88e0eb");
    unhex(c, "8520f0098930a754748b7ddcb43ef75a0dbf3a0d26381af4eba4a98eaa9b4e6a");
    unhex(d, "de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f");
    VERDICT("x25519 rfc7748 6.1 alice", chat_x25519_pub(o, a) && memcmp(o, c, 32) == 0);
    VERDICT("x25519 rfc7748 6.1 bob", chat_x25519_pub(o, b) && memcmp(o, d, 32) == 0);
    uint8_t s1[32], s2[32];
    unhex(o, "4a5d9d5ba4ce2de1728e3bf480350f25e07e21c947d19e3376f09b3c1e161742");
    VERDICT("x25519 rfc7748 6.1 shared", chat_x25519(s1, a, d) && chat_x25519(s2, b, c) && memcmp(s1, o, 32) == 0 && memcmp(s2, o, 32) == 0);
    /* RFC 5869 case 1 */
    uint8_t ikm[22], salt[13], info[10], okm[42], want[42];
    memset(ikm, 0x0b, sizeof ikm);
    unhex(salt, "000102030405060708090a0b0c");
    unhex(info, "f0f1f2f3f4f5f6f7f8f9");
    unhex(want, "3cb25f25faacd57a90434f64d0362f2a2d2d0a90cf1a5a4c5db02d56ecc4c5bf34007208d5b887185865");
    chat_hkdf(okm, 42, salt, 13, ikm, 22, info, 10);
    VERDICT("hkdf-sha256 rfc5869 1", memcmp(okm, want, 42) == 0);
    /* the GCM paper's case 16: AES-256, 96-bit IV, with AAD */
    uint8_t key[32], iv[12], aad[20], pt[60], ct[60], tag[16], out[60], t2[16];
    unhex(key, "feffe9928665731c6d6a8f9467308308feffe9928665731c6d6a8f9467308308");
    unhex(iv, "cafebabefacedbaddecaf888");
    unhex(aad, "feedfacedeadbeeffeedfacedeadbeefabaddad2");
    unhex(pt, "d9313225f88406e5a55909c5aff5269a86a7a9531534f7da2e4c303d8a318a721c3c0c95956809532fcf0e2449a6b525b16aedf5aa0de657ba637b39");
    unhex(ct, "522dc1f099567d07f47f37a32a84427d643a8cdcbfe5c0c97598a2bd2555d1aa8cb08e48590dbb3da7b08b1056828838c5f61e6393ba7a0abcc9f662");
    unhex(tag, "76fc6ece0f4e1768cddf8853bb2d551b");
    VERDICT("aes-256-gcm case 16 seal",
            chat_gcm_seal(key, iv, aad, 20, pt, 60, out, t2, 16) && memcmp(out, ct, 60) == 0 && memcmp(t2, tag, 16) == 0);
    VERDICT("aes-256-gcm case 16 open", chat_gcm_open(key, iv, aad, 20, ct, 60, tag, 16, out) && memcmp(out, pt, 60) == 0);
    /* CHAT's frames carry 12 bytes of it: the full tag's first 12 (GCM's truncation, the same on
     * mbedtls and OpenSSL) */
    memset(t2, 0, sizeof t2);
    VERDICT("aes-256-gcm a 12-byte tag", chat_gcm_seal(key, iv, aad, 20, pt, 60, out, t2, 12) && memcmp(t2, tag, 12) == 0 && !t2[12]);
    VERDICT("aes-256-gcm a 12-byte tag opens", chat_gcm_open(key, iv, aad, 20, ct, 60, tag, 12, out) && memcmp(out, pt, 60) == 0);
    tag[11] ^= 1;
    VERDICT("aes-256-gcm a changed tag refused", !chat_gcm_open(key, iv, aad, 20, ct, 60, tag, 12, out));
    tag[11] ^= 1;
    ct[5] ^= 1;
    VERDICT("aes-256-gcm a changed byte refused", !chat_gcm_open(key, iv, aad, 20, ct, 60, tag, 16, out));
#undef VERDICT
    return bad;
}

int chat_build_piece(const chat_msg_t *head, int idx, int n, const uint8_t *data, int len, uint8_t *out, int cap)
{
    if (n < 1 || n > CHAT_PIECES_MAX || idx < 0 || idx >= n || len < 1 || len > CHAT_PIECE) return 0;
    if (idx < n - 1 && len != CHAT_PIECE) return 0;
    bool dm = (head->flags & CHAT_F_DM) != 0, grp = (head->xk & CHAT_X_GRP) != 0;
    if ((dm && grp) || head->timer > CHAT_TIMER_MAX) return 0;
    int total = CHAT_HDR_LEN + CHAT_EXT_LEN + 2 + len;
    if (total > cap) return 0;
    static const uint8_t all[3] = { 0, 0, 0 };
    int h = put_head(out, (uint8_t)(CHAT_F_PIC | (dm ? CHAT_F_DM : 0)), head->mid, dm || grp ? head->to : all, true,
                     (uint8_t)(grp ? CHAT_X_GRP : 0), head->timer);
    out[h] = (uint8_t)idx;
    out[h + 1] = (uint8_t)n;
    memcpy(out + h + 2, data, (size_t)len);
    return total;
}

int chat_build_report(uint32_t mid, const uint8_t sender[3], int n, const uint8_t *have, uint8_t *out, int cap)
{
    if (n < 0 || n > CHAT_PIECES_MAX) return 0;
    int bytes = (n + 7) / 8, total = CHAT_HDR_LEN + 1 + bytes;
    if (total > cap) return 0;
    put_head(out, CHAT_F_ACK | CHAT_F_DM, mid, sender, false, 0, 0);
    out[CHAT_HDR_LEN] = (uint8_t)n;
    if (bytes) memcpy(out + CHAT_HDR_LEN + 1, have, (size_t)bytes);
    if (n % 8) out[CHAT_HDR_LEN + bytes] &= (uint8_t)((1u << (n % 8)) - 1);   /* no bit past n */
    return total;
}

int chat_bits_count(const uint8_t *b, int n)
{
    int c = 0;
    for (int i = 0; i < n; ++i) c += chat_bit(b, i);
    return c;
}

int chat_bits_want(uint8_t *want, const uint8_t *have, int n)
{
    int lack = 0;
    for (int i = 0; i < n; ++i)
        if (!chat_bit(have, i)) {
            chat_bit_set(want, i);
            ++lack;
        }
    return lack;
}

int chat_info_build(const chat_info_t *i, uint8_t *out, int cap)
{
    if (i->n > CHAT_MEMBERS_MAX || i->timer > CHAT_TIMER_MAX || i->nameLen < 0 || i->nameLen > CHAT_NAME_MAX) return 0;
    if (i->nameLen && !chat_utf8_ok(i->name, i->nameLen)) return 0;
    int n = CHAT_INFO_HDR + 3 * i->n + i->nameLen;
    if (n > cap || n > CHAT_TEXT_MAX) return 0;
    out[0] = (uint8_t)i->ver;
    out[1] = (uint8_t)(i->ver >> 8);
    out[2] = i->icon;
    out[3] = i->colour;
    out[4] = i->timer;
    out[5] = i->n;
    memcpy(out + CHAT_INFO_HDR, i->members, (size_t)(3 * i->n));
    if (i->nameLen) memcpy(out + CHAT_INFO_HDR + 3 * i->n, i->name, (size_t)i->nameLen);
    return n;
}

bool chat_info_parse(const uint8_t *in, int n, chat_info_t *i)
{
    if (n < CHAT_INFO_HDR) return false;
    memset(i, 0, sizeof *i);
    i->ver = (uint16_t)(in[0] | in[1] << 8);
    i->icon = in[2];
    i->colour = in[3];
    i->timer = in[4];
    i->n = in[5];
    if (i->timer > CHAT_TIMER_MAX || i->n > CHAT_MEMBERS_MAX || n < CHAT_INFO_HDR + 3 * i->n) return false;
    memcpy(i->members, in + CHAT_INFO_HDR, (size_t)(3 * i->n));
    i->name = (const char *)in + CHAT_INFO_HDR + 3 * i->n;
    i->nameLen = n - CHAT_INFO_HDR - 3 * i->n;
    return i->nameLen <= CHAT_NAME_MAX && chat_utf8_ok(i->name, i->nameLen);
}

bool chat_info_has(const chat_info_t *i, const uint8_t id[3])
{
    for (int k = 0; k < i->n; ++k)
        if (memcmp(i->members[k], id, 3) == 0) return true;
    return false;
}

void chat_pic_start(chat_pic_t *r, const uint8_t from[3], const chat_msg_t *m)
{
    uint8_t *buf = r->buf;
    memset(r, 0, sizeof *r);
    r->buf = buf;
    memcpy(r->from, from, 3);
    r->mid = m->mid;
    r->dm = (m->flags & CHAT_F_DM) != 0;
    r->grp = chat_is_grp(m);
    r->timer = m->timer;
    if (r->dm || r->grp) memcpy(r->to, m->to, 3);
    r->n = m->n;
}

bool chat_pic_of(const chat_pic_t *r, const uint8_t from[3], const chat_msg_t *m)
{
    bool dm = (m->flags & CHAT_F_DM) != 0, grp = chat_is_grp(m);
    if (!r->n || r->mid != m->mid || r->n != m->n || memcmp(r->from, from, 3) != 0) return false;
    return r->dm == dm && r->grp == grp && (!(dm || grp) || memcmp(r->to, m->to, 3) == 0);
}

bool chat_pic_put(chat_pic_t *r, const chat_msg_t *m)
{
    if (m->kind != CHAT_K_PIECE || m->n != r->n || m->idx >= r->n || chat_bit(r->have, m->idx)) return false;
    memcpy(r->buf + (size_t)m->idx * CHAT_PIECE, m->text, (size_t)m->textLen);
    if (m->idx == r->n - 1) r->lastLen = (uint16_t)m->textLen;
    chat_bit_set(r->have, m->idx);
    return true;
}

bool chat_pic_done(const chat_pic_t *r)
{
    return r->n && chat_bits_count(r->have, r->n) == r->n;
}

int chat_pic_size(const chat_pic_t *r)
{
    return chat_pic_done(r) ? (r->n - 1) * CHAT_PIECE + r->lastLen : 0;
}

bool chat_seen_first(chat_seen_t *s, const uint8_t id[3], uint32_t mid, uint32_t conv)
{
    for (int i = 0; i < CHAT_SEEN_N; ++i)
        if (s->e[i].used && s->e[i].mid == mid && s->e[i].conv == conv && memcmp(s->e[i].id, id, 3) == 0) return false;
    chat_seen_ent_t *e = &s->e[s->next];
    memcpy(e->id, id, 3);
    e->mid = mid;
    e->conv = conv;
    e->used = true;
    s->next = (s->next + 1) % CHAT_SEEN_N;
    return true;
}

int chat_json_escape(const char *text, int n, char *out, int cap)
{
    static const char hex[] = "0123456789abcdef";
    const unsigned char *u = (const unsigned char *)text;
    int o = 0;
    if (cap < 1) return 0;
    for (int i = 0; i < n;) {
        unsigned c = u[i];
        char esc[7];
        int el = 0;
        int take = 1;
        if (c == '"' || c == '\\') { esc[0] = '\\'; esc[1] = (char)c; el = 2; }
        else if (c == '\n') { esc[0] = '\\'; esc[1] = 'n'; el = 2; }
        else if (c == '\r') { esc[0] = '\\'; esc[1] = 'r'; el = 2; }
        else if (c == '\t') { esc[0] = '\\'; esc[1] = 't'; el = 2; }
        else if (c < 0x20 || c == 0x7F) {
            esc[0] = '\\'; esc[1] = 'u'; esc[2] = '0'; esc[3] = '0'; esc[4] = hex[c >> 4]; esc[5] = hex[c & 15]; el = 6;
        } else if (c < 0x80) { esc[0] = (char)c; el = 1; }
        else {
            int l = utf8_len(u + i, n - i);
            if (l) {
                if (o + l >= cap) break;
                memcpy(out + o, u + i, (size_t)l);
                o += l;
                i += l;
                continue;
            }
            esc[0] = '?';                    /* not UTF-8: one byte, shown as ? */
            el = 1;
        }
        if (o + el >= cap) break;
        memcpy(out + o, esc, (size_t)el);
        o += el;
        i += take;
    }
    out[o] = 0;
    return o;
}
