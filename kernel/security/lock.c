#include <arc/lock.h>
#include <arc/lib/string.h>
#include "monocypher.h"
#include "monocypher-ed25519.h"

#define REC_SIZE         64u
#define REC_MAGIC        0x31524C5Au          /* "ZLR1" little endian */
#define MAX_FAILS        250u
#define CHALLENGE_TTL_MS 60000u
#define CMD_MAGIC        0x314B4C5Au          /* "ZLK1" little endian */
#define SIGNED_BYTES     92u                  /* everything before the signature */

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void wr32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static bool all_zero(const uint8_t *p, size_t n)
{
    uint8_t acc = 0u;

    for (size_t i = 0u; i < n; i++) {
        acc |= p[i];
    }
    return acc == 0u;
}

static uint32_t penalty_ms(uint32_t fails)
{
    if (fails < 3u) {
        return 0u;
    }
    uint32_t shift = fails - 3u;
    uint32_t ms = 15000u << ((shift > 8u) ? 8u : shift);
    return (ms > 3600000u) ? 3600000u : ms;
}

static bool printable_id(const uint8_t *p, size_t n)
{
    for (size_t i = 0u; i < n; i++) {
        if (p[i] < 0x21u || p[i] > 0x7Eu) {
            return false;
        }
    }
    return n > 0u;
}

static void record_encode(const arc_lock_t *l, uint8_t rec[REC_SIZE])
{
    memset(rec, 0, REC_SIZE);
    wr32(rec, REC_MAGIC);
    rec[4] = (uint8_t)l->state;
    rec[5] = (uint8_t)((l->fails > MAX_FAILS) ? MAX_FAILS : l->fails);
    wr32(rec + 8, l->ctr);
    memcpy(rec + 12, l->salt, 16);
    memcpy(rec + 28, l->unlock_pub, 32);
    crypto_blake2b(rec + 60, 4, rec, 60);
}

static bool record_decode(arc_lock_t *l, const uint8_t rec[REC_SIZE])
{
    uint8_t h[4];

    crypto_blake2b(h, 4, rec, 60);
    if (rd32(rec) != REC_MAGIC || memcmp(h, rec + 60, 4) != 0 || rec[4] > (uint8_t)ARC_LOCK_DISABLED) {
        return false;
    }
    l->state = (arc_lock_state_t)rec[4];
    l->fails = rec[5];
    l->ctr = rd32(rec + 8);
    memcpy(l->salt, rec + 12, 16);
    memcpy(l->unlock_pub, rec + 28, 32);
    return true;
}

/* Persist a candidate state; on success it becomes the live state. */
static arc_lock_result_t commit(arc_lock_t *l, arc_lock_state_t state, uint32_t fails, uint32_t ctr,
                                const uint8_t salt[16], const uint8_t pub[32])
{
    arc_lock_t next = *l;
    uint8_t rec[REC_SIZE];

    next.state = state;
    next.fails = fails;
    next.ctr = ctr;
    memcpy(next.salt, salt, 16);
    memcpy(next.unlock_pub, pub, 32);
    record_encode(&next, rec);
    if (l->p->save(l->p->ctx, rec, REC_SIZE) != ARC_OK) {
        return ARC_LOCK_STORAGE;
    }
    l->state = state;
    l->fails = fails;
    l->ctr = ctr;
    memcpy(l->salt, salt, 16);
    memcpy(l->unlock_pub, pub, 32);
    return ARC_OK;
}

static void copy_id(char dst[ARC_LOCK_ID_MAX + 1u], const char *src)
{
    size_t n = (src != NULL) ? strlen(src) : 0u;

    if (n > ARC_LOCK_ID_MAX) {
        n = ARC_LOCK_ID_MAX;
    }
    if (n > 0u) {
        memcpy(dst, src, n);
    }
    dst[n] = '\0';
}

arc_status_t arc_lock_init(arc_lock_t *l, const arc_lock_platform_t *p, const uint8_t admin_pub[32],
                           const char *board_id, const char *tower_id)
{
    uint8_t rec[REC_SIZE];
    size_t len = 0u;

    if (l == NULL || p == NULL || p->load == NULL || p->save == NULL || p->random == NULL ||
        p->uptime_ms == NULL || admin_pub == NULL || board_id == NULL || board_id[0] == '\0') {
        return ARC_E_INVAL;
    }
    memset(l, 0, sizeof(*l));
    l->p = p;
    memcpy(l->admin_pub, admin_pub, 32);
    copy_id(l->board_id, board_id);
    copy_id(l->tower_id, tower_id);
    l->state = ARC_LOCK_NORMAL;

    arc_status_t rc = p->load(p->ctx, rec, sizeof(rec), &len);
    if (rc == ARC_OK) {
        if (len != REC_SIZE || !record_decode(l, rec)) {
            /* A record exists but is damaged: fail closed. Only the administrator can recover. */
            memset(l->salt, 0, sizeof(l->salt));
            memset(l->unlock_pub, 0, sizeof(l->unlock_pub));
            l->state = ARC_LOCK_LOCKED;
            l->ctr = 0u;
            l->fails = 0u;
        }
    }
    l->penalty_until_ms = p->uptime_ms(p->ctx) + penalty_ms(l->fails);   /* a reboot does not skip the delay */
    return ARC_OK;
}

void arc_lock_set_tower_id(arc_lock_t *l, const char *tower_id)
{
    copy_id(l->tower_id, tower_id);
}

arc_lock_state_t arc_lock_state(const arc_lock_t *l)
{
    return l->state;
}

const char *arc_lock_state_name(arc_lock_state_t s)
{
    switch (s) {
    case ARC_LOCK_NORMAL:   return "normal";
    case ARC_LOCK_LOCKED:   return "locked";
    case ARC_LOCK_DISABLED: return "disabled";
    default:                return "unknown";
    }
}

const char *arc_lock_result_name(arc_lock_result_t r)
{
    switch (r) {
    case ARC_LOCK_OK:               return "ok";
    case ARC_LOCK_BAD_FORMAT:       return "bad-format";
    case ARC_LOCK_BAD_SIGNATURE:    return "bad-signature";
    case ARC_LOCK_NOT_TARGETED:     return "not-targeted";
    case ARC_LOCK_REPLAY:           return "replay";
    case ARC_LOCK_STORAGE:          return "storage-error";
    case ARC_LOCK_BAD_STATE:        return "bad-state";
    case ARC_LOCK_THROTTLED:        return "throttled";
    case ARC_LOCK_NO_CHALLENGE:     return "no-challenge";
    case ARC_LOCK_BAD_PROOF:        return "bad-proof";
    case ARC_LOCK_NO_UNLOCK_KEY:    return "no-unlock-key";
    default:                        return "unknown";
    }
}

bool arc_lock_allows(const arc_lock_t *l, uint32_t caps)
{
    uint32_t allowed = 0u;

    switch (l->state) {
    case ARC_LOCK_NORMAL:   allowed = ARC_CAP_ALL; break;
    case ARC_LOCK_LOCKED:   allowed = ARC_CAP_SENSORS; break;
    default:                allowed = 0u; break;
    }
    return (caps & ~allowed) == 0u;
}

static bool targeted(const arc_lock_t *l, uint8_t kind, const uint8_t *target, uint8_t tlen)
{
    const char *want = NULL;

    if (kind == ARC_LOCK_TGT_ALL) {
        return true;
    }
    want = (kind == ARC_LOCK_TGT_BOARD) ? l->board_id : l->tower_id;
    return want[0] != '\0' && strlen(want) == tlen && memcmp(want, target, tlen) == 0;
}

arc_lock_result_t arc_lock_apply_command(arc_lock_t *l, const uint8_t *cmd, size_t len)
{
    if (len != ARC_LOCK_CMD_SIZE || rd32(cmd) != CMD_MAGIC || cmd[4] != 1u) {
        return ARC_LOCK_BAD_FORMAT;
    }
    uint8_t action = cmd[5];
    uint8_t kind = cmd[6];
    uint8_t tlen = cmd[7];
    uint32_t ctr = rd32(cmd + 8);
    const uint8_t *salt = cmd + 12;
    const uint8_t *data = cmd + 28;
    const uint8_t *target = cmd + 60;

    if (action < ARC_LOCK_ACT_LOCK || action > ARC_LOCK_ACT_SET_TOWER || kind > ARC_LOCK_TGT_TOWER ||
        (kind == ARC_LOCK_TGT_ALL && tlen != 0u) || (kind != ARC_LOCK_TGT_ALL && (tlen == 0u || tlen > ARC_LOCK_ID_MAX)) ||
        !all_zero(target + tlen, 32u - tlen)) {
        return ARC_LOCK_BAD_FORMAT;
    }
    if (crypto_ed25519_check(cmd + SIGNED_BYTES, l->admin_pub, cmd, SIGNED_BYTES) != 0) {
        return ARC_LOCK_BAD_SIGNATURE;               /* checked before anything else is revealed or changed */
    }
    if (!targeted(l, kind, target, tlen)) {
        return ARC_LOCK_NOT_TARGETED;                /* another board's command must not burn our counter */
    }
    if (ctr <= l->ctr) {
        return ARC_LOCK_REPLAY;
    }
    l->pending = false;

    switch (action) {
    case ARC_LOCK_ACT_LOCK:
    case ARC_LOCK_ACT_DISABLE:
        if (all_zero(data, 32u)) {
            return ARC_LOCK_BAD_FORMAT;              /* a lock without an unlock key would be unrecoverable remotely */
        }
        return commit(l, (action == ARC_LOCK_ACT_LOCK) ? ARC_LOCK_LOCKED : ARC_LOCK_DISABLED, 0u, ctr, salt, data);
    case ARC_LOCK_ACT_ADMIN_UNLOCK: {
        static const uint8_t zero32[32];
        if (!all_zero(salt, 16u) || !all_zero(data, 32u)) {
            return ARC_LOCK_BAD_FORMAT;
        }
        return commit(l, ARC_LOCK_NORMAL, 0u, ctr, zero32, zero32);
    }
    default: {                                       /* ARC_LOCK_ACT_SET_TOWER */
        char id[ARC_LOCK_ID_MAX + 1u];
        size_t n = 0u;
        while (n < 32u && data[n] != 0u) {
            n++;
        }
        if (kind != ARC_LOCK_TGT_BOARD || n == 0u || n > ARC_LOCK_ID_MAX || !printable_id(data, n) ||
            !all_zero(data + n, 32u - n) || !all_zero(salt, 16u)) {
            return ARC_LOCK_BAD_FORMAT;
        }
        memcpy(id, data, n);
        id[n] = '\0';
        if (l->p->store_tower == NULL || l->p->store_tower(l->p->ctx, id) != ARC_OK) {
            return ARC_LOCK_STORAGE;
        }
        copy_id(l->tower_id, id);
        return commit(l, l->state, l->fails, ctr, l->salt, l->unlock_pub);   /* consume the counter */
    }
    }
}

void arc_lock_proof_message(const char *board_id, const uint8_t nonce[16], uint32_t ctr,
                            uint8_t out[ARC_LOCK_PROOF_SIZE])
{
    memset(out, 0, ARC_LOCK_PROOF_SIZE);
    memcpy(out, "ZUNLOCK1", 8);
    size_t n = strlen(board_id);
    memcpy(out + 8, board_id, (n > ARC_LOCK_ID_MAX) ? ARC_LOCK_ID_MAX : n);
    memcpy(out + 40, nonce, 16);
    wr32(out + 56, ctr);
}

arc_lock_result_t arc_lock_challenge(arc_lock_t *l, uint8_t salt[16], uint8_t nonce[16])
{
    uint32_t now = l->p->uptime_ms(l->p->ctx);

    if (l->state == ARC_LOCK_NORMAL) {
        return ARC_LOCK_BAD_STATE;
    }
    if (all_zero(l->unlock_pub, 32u)) {
        return ARC_LOCK_NO_UNLOCK_KEY;
    }
    if ((int32_t)(now - l->penalty_until_ms) < 0) {
        return ARC_LOCK_THROTTLED;
    }
    l->p->random(l->p->ctx, l->nonce, 16u);
    l->pending = true;
    l->challenge_deadline_ms = now + CHALLENGE_TTL_MS;
    memcpy(salt, l->salt, 16);
    memcpy(nonce, l->nonce, 16);
    return ARC_LOCK_OK;
}

arc_lock_result_t arc_lock_unlock(arc_lock_t *l, const uint8_t sig[64])
{
    uint32_t now = l->p->uptime_ms(l->p->ctx);
    uint8_t msg[ARC_LOCK_PROOF_SIZE];

    if (l->state == ARC_LOCK_NORMAL) {
        return ARC_LOCK_BAD_STATE;
    }
    if (!l->pending || (int32_t)(now - l->challenge_deadline_ms) > 0) {
        l->pending = false;
        return ARC_LOCK_NO_CHALLENGE;
    }
    l->pending = false;                              /* a challenge answers once, right or wrong */
    if ((int32_t)(now - l->penalty_until_ms) < 0) {
        return ARC_LOCK_THROTTLED;
    }
    arc_lock_proof_message(l->board_id, l->nonce, l->ctr, msg);
    if (crypto_ed25519_check(sig, l->unlock_pub, msg, sizeof(msg)) == 0) {
        static const uint8_t zero32[32];
        return commit(l, ARC_LOCK_NORMAL, 0u, l->ctr, zero32, zero32);
    }
    uint32_t fails = (l->fails < MAX_FAILS) ? l->fails + 1u : MAX_FAILS;
    (void)commit(l, l->state, fails, l->ctr, l->salt, l->unlock_pub);   /* best effort: also counts after a reboot */
    l->penalty_until_ms = now + penalty_ms(fails);
    return ARC_LOCK_BAD_PROOF;
}
