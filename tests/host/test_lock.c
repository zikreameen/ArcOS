/*
 * Host tests for Z-Lock: signed lock/disable/unlock commands, unlock challenge, replay protection,
 * rate limiting, persistence, fail-closed behaviour and the console text protocol.
 * The golden vector at the top was produced by tools/zarc_admin.py (scrypt-derived unlock key,
 * cryptography's Ed25519): it proves the Python tool and the firmware agree byte for byte.
 */
#include <arc/lock.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "monocypher.h"
#include "monocypher-ed25519.h"

static int g_failures;
#define CHECK(c, m) do { if (!(c)) { printf("FAIL %s (line %d)\n", m, __LINE__); g_failures++; } } while (0)


static const uint8_t k_gold_admin_pub[32] = { 0x79, 0xb5, 0x56, 0x2e, 0x8f, 0xe6, 0x54, 0xf9, 0x40, 0x78, 0xb1, 0x12, 0xe8, 0xa9, 0x8b, 0xa7, 0x90, 0x1f, 0x85, 0x3a, 0xe6, 0x95, 0xbe, 0xd7, 0xe0, 0xe3, 0x91, 0x0b, 0xad, 0x04, 0x96, 0x64 };
static const uint8_t k_gold_salt[16] = { 0xa0, 0xa1, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7, 0xa8, 0xa9, 0xaa, 0xab, 0xac, 0xad, 0xae, 0xaf };
static const uint8_t k_gold_unlock_pub[32] = { 0x12, 0xb7, 0x85, 0x0a, 0x5a, 0x33, 0xc3, 0x3b, 0x97, 0x67, 0x64, 0x0f, 0x38, 0x1d, 0xcf, 0x43, 0xfc, 0xa5, 0x55, 0xb2, 0x3a, 0x58, 0x58, 0xf3, 0xa0, 0xae, 0x1a, 0x61, 0x39, 0x1a, 0x02, 0xc2 };
static const uint8_t k_gold_nonce[16] = { 0x40, 0x41, 0x42, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4a, 0x4b, 0x4c, 0x4d, 0x4e, 0x4f };
static const uint8_t k_gold_cmd[156] = { 0x5a, 0x4c, 0x4b, 0x31, 0x01, 0x01, 0x01, 0x16, 0xe8, 0x03, 0x00, 0x00, 0xa0, 0xa1, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7, 0xa8, 0xa9, 0xaa, 0xab, 0xac, 0xad, 0xae, 0xaf, 0x12, 0xb7, 0x85, 0x0a, 0x5a, 0x33, 0xc3, 0x3b, 0x97, 0x67, 0x64, 0x0f, 0x38, 0x1d, 0xcf, 0x43, 0xfc, 0xa5, 0x55, 0xb2, 0x3a, 0x58, 0x58, 0xf3, 0xa0, 0xae, 0x1a, 0x61, 0x39, 0x1a, 0x02, 0xc2, 0x41, 0x52, 0x43, 0x2d, 0x45, 0x53, 0x50, 0x33, 0x32, 0x2d, 0x41, 0x41, 0x42, 0x42, 0x43, 0x43, 0x44, 0x44, 0x45, 0x45, 0x46, 0x46, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xdf, 0x2e, 0xb6, 0xbf, 0xe6, 0x4b, 0x97, 0xc1, 0xc8, 0x49, 0x1f, 0x85, 0xba, 0x44, 0x95, 0x9d, 0x7b, 0xab, 0x92, 0xb4, 0xdf, 0x33, 0xf7, 0xf5, 0xe4, 0xf4, 0x84, 0xb2, 0x4b, 0xda, 0xc4, 0x7c, 0x2e, 0x33, 0xe6, 0xeb, 0x08, 0x7a, 0xd8, 0x29, 0x8e, 0x18, 0xcc, 0x97, 0x27, 0x5d, 0xab, 0xa9, 0x5b, 0x7d, 0x9e, 0x16, 0x7d, 0x83, 0xf9, 0xb0, 0x3f, 0x9b, 0x60, 0x72, 0x0c, 0xa6, 0x90, 0x06 };
static const uint8_t k_gold_sig[64] = { 0x1c, 0xa3, 0xb3, 0xd3, 0x94, 0x76, 0x78, 0xbb, 0x04, 0x5c, 0x34, 0x85, 0x19, 0x06, 0xa5, 0xa6, 0xff, 0xe3, 0x96, 0x24, 0x78, 0xe1, 0x49, 0xc5, 0xd2, 0x8a, 0xed, 0x8d, 0x42, 0x11, 0x0f, 0x09, 0xe3, 0xdd, 0x59, 0x69, 0x4a, 0x74, 0xe2, 0xb2, 0xe3, 0x9b, 0xba, 0xf9, 0x74, 0x02, 0x19, 0x09, 0xb6, 0x6e, 0xb8, 0x69, 0x11, 0x55, 0x89, 0x7a, 0x8a, 0xd0, 0x10, 0x88, 0xd2, 0x97, 0xed, 0x0c };

#define BOARD "ARC-ESP32-AABBCCDDEEFF"

/* ---- fake platform ---- */
static uint8_t g_rec[64];
static size_t g_rec_len;
static bool g_have_rec, g_fail_save;
static uint32_t g_now;
static uint8_t g_rand[16];
static char g_stored_tower[32];

static arc_status_t p_load(void *c, uint8_t *buf, size_t cap, size_t *len)
{
    (void)c;
    if (!g_have_rec) { return ARC_E_INVAL; }
    memcpy(buf, g_rec, (g_rec_len < cap) ? g_rec_len : cap);
    *len = g_rec_len;
    return ARC_OK;
}
static arc_status_t p_save(void *c, const uint8_t *buf, size_t len)
{
    (void)c;
    if (g_fail_save) { return ARC_E_IO; }
    memcpy(g_rec, buf, len);
    g_rec_len = len;
    g_have_rec = true;
    return ARC_OK;
}
static arc_status_t p_tower(void *c, const char *id) { (void)c; strcpy(g_stored_tower, id); return ARC_OK; }
static void p_random(void *c, uint8_t *out, size_t n) { (void)c; memcpy(out, g_rand, n); }
static uint32_t p_uptime(void *c) { (void)c; return g_now; }
static const arc_lock_platform_t k_plat = { p_load, p_save, p_tower, p_random, p_uptime, NULL };

/* ---- C-side admin and unlock keys (independent of the golden vector) ---- */
static uint8_t g_admin_sk[64], g_admin_pk[32], g_ukey_sk[64], g_ukey_pk[32];

static void make_keys(void)
{
    uint8_t seed[32];
    for (int i = 0; i < 32; i++) { seed[i] = (uint8_t)(i * 5 + 7); }
    crypto_ed25519_key_pair(g_admin_sk, g_admin_pk, seed);
    for (int i = 0; i < 32; i++) { seed[i] = (uint8_t)(i * 11 + 3); }
    crypto_ed25519_key_pair(g_ukey_sk, g_ukey_pk, seed);
}

static void make_cmd(uint8_t out[156], uint8_t action, uint8_t kind, const char *target, uint32_t ctr,
                     const uint8_t *salt, const uint8_t *data)
{
    memset(out, 0, 156);
    memcpy(out, "ZLK1", 4);
    out[4] = 1; out[5] = action; out[6] = kind; out[7] = (uint8_t)strlen(target);
    out[8] = (uint8_t)ctr; out[9] = (uint8_t)(ctr >> 8); out[10] = (uint8_t)(ctr >> 16); out[11] = (uint8_t)(ctr >> 24);
    if (salt != NULL) { memcpy(out + 12, salt, 16); }
    if (data != NULL) { memcpy(out + 28, data, 32); }
    memcpy(out + 60, target, strlen(target));
    crypto_ed25519_sign(out + 92, g_admin_sk, out, 92);
}

static void new_lock(arc_lock_t *l, const uint8_t *admin_pub, const char *tower)
{
    CHECK(arc_lock_init(l, &k_plat, admin_pub, BOARD, tower) == ARC_OK, "init");
}

static void reset_world(void)
{
    g_have_rec = false; g_rec_len = 0; g_fail_save = false; g_now = 1000; memset(g_rand, 0x5A, 16); g_stored_tower[0] = 0;
}

static void answer(arc_lock_t *l, uint8_t sig[64], const uint8_t sk[64], const uint8_t nonce[16])
{
    uint8_t msg[ARC_LOCK_PROOF_SIZE];
    arc_lock_proof_message(l->board_id, nonce, l->ctr, msg);
    crypto_ed25519_sign(sig, sk, msg, sizeof(msg));
}

static void test_golden(void)
{
    arc_lock_t l;
    uint8_t salt[16], nonce[16];

    reset_world();
    memcpy(g_rand, k_gold_nonce, 16);
    new_lock(&l, k_gold_admin_pub, "");
    CHECK(arc_lock_state(&l) == ARC_LOCK_NORMAL && arc_lock_allows(&l, ARC_CAP_ALL), "starts normal");
    CHECK(arc_lock_apply_command(&l, k_gold_cmd, sizeof(k_gold_cmd)) == ARC_LOCK_OK, "Python-signed LOCK accepted");
    CHECK(arc_lock_state(&l) == ARC_LOCK_LOCKED && l.ctr == 1000, "locked, counter stored");
    CHECK(memcmp(l.unlock_pub, k_gold_unlock_pub, 32) == 0 && memcmp(l.salt, k_gold_salt, 16) == 0, "unlock key + salt stored");
    CHECK(arc_lock_challenge(&l, salt, nonce) == ARC_LOCK_OK && memcmp(nonce, k_gold_nonce, 16) == 0 && memcmp(salt, k_gold_salt, 16) == 0, "challenge");
    CHECK(arc_lock_unlock(&l, k_gold_sig) == ARC_LOCK_OK && arc_lock_state(&l) == ARC_LOCK_NORMAL,
          "unlock with the Python/scrypt-derived signature");
}

static void test_command_integrity(void)
{
    arc_lock_t l;
    uint8_t cmd[156], bad[156];
    int accepted = 0;

    reset_world();
    make_keys();
    new_lock(&l, g_admin_pk, "REOTI-01");
    make_cmd(cmd, ARC_LOCK_ACT_LOCK, ARC_LOCK_TGT_BOARD, BOARD, 10, k_gold_salt, g_ukey_pk);
    for (size_t i = 0; i < sizeof(cmd); i++) {                 /* flip every single byte of the command */
        memcpy(bad, cmd, sizeof(cmd));
        bad[i] ^= 0x01;
        if (arc_lock_apply_command(&l, bad, sizeof(bad)) == ARC_LOCK_OK) { accepted++; }
    }
    CHECK(accepted == 0 && arc_lock_state(&l) == ARC_LOCK_NORMAL && l.ctr == 0, "no one-byte corruption is ever accepted");
    CHECK(arc_lock_apply_command(&l, cmd, 155) == ARC_LOCK_BAD_FORMAT && arc_lock_apply_command(&l, cmd, 157) == ARC_LOCK_BAD_FORMAT, "wrong length refused");

    uint8_t foreign_sk[64], foreign_pk[32], seed[32];
    memset(seed, 0x77, 32);
    crypto_ed25519_key_pair(foreign_sk, foreign_pk, seed);
    memcpy(bad, cmd, 156);
    crypto_ed25519_sign(bad + 92, foreign_sk, bad, 92);
    CHECK(arc_lock_apply_command(&l, bad, 156) == ARC_LOCK_BAD_SIGNATURE, "command signed by another key refused");

    /* targeting: a command for somebody else is valid but ignored and does not consume the counter */
    make_cmd(cmd, ARC_LOCK_ACT_LOCK, ARC_LOCK_TGT_BOARD, "ARC-ESP32-000000000000", 50, k_gold_salt, g_ukey_pk);
    CHECK(arc_lock_apply_command(&l, cmd, 156) == ARC_LOCK_NOT_TARGETED && l.ctr == 0, "other board's command ignored");
    make_cmd(cmd, ARC_LOCK_ACT_LOCK, ARC_LOCK_TGT_TOWER, "OTHER-TOWER", 50, k_gold_salt, g_ukey_pk);
    CHECK(arc_lock_apply_command(&l, cmd, 156) == ARC_LOCK_NOT_TARGETED, "other tower's command ignored");
    make_cmd(cmd, ARC_LOCK_ACT_LOCK, ARC_LOCK_TGT_TOWER, "REOTI-01", 20, k_gold_salt, g_ukey_pk);
    CHECK(arc_lock_apply_command(&l, cmd, 156) == ARC_LOCK_OK && arc_lock_state(&l) == ARC_LOCK_LOCKED, "tower-targeted lock works");

    arc_lock_t no_tower;
    reset_world();
    new_lock(&no_tower, g_admin_pk, "");
    CHECK(arc_lock_apply_command(&no_tower, cmd, 156) == ARC_LOCK_NOT_TARGETED, "a board without a tower id never matches a tower command");
    make_cmd(cmd, ARC_LOCK_ACT_DISABLE, ARC_LOCK_TGT_ALL, "", 21, k_gold_salt, g_ukey_pk);
    CHECK(arc_lock_apply_command(&no_tower, cmd, 156) == ARC_LOCK_OK && arc_lock_state(&no_tower) == ARC_LOCK_DISABLED, "'all' targets every board");

    /* a lock must carry an unlock key; all-zero data is refused */
    uint8_t zero[32] = { 0 };
    reset_world();
    new_lock(&l, g_admin_pk, "");
    make_cmd(cmd, ARC_LOCK_ACT_LOCK, ARC_LOCK_TGT_BOARD, BOARD, 5, k_gold_salt, zero);
    CHECK(arc_lock_apply_command(&l, cmd, 156) == ARC_LOCK_BAD_FORMAT, "lock without an unlock key refused");
    make_cmd(cmd, 9, ARC_LOCK_TGT_BOARD, BOARD, 5, NULL, NULL);
    CHECK(arc_lock_apply_command(&l, cmd, 156) == ARC_LOCK_BAD_FORMAT, "unknown action refused");
}

static void test_replay_storage_persistence(void)
{
    arc_lock_t l, l2;
    uint8_t cmd[156], unl[156];

    reset_world();
    make_keys();
    new_lock(&l, g_admin_pk, "");
    make_cmd(cmd, ARC_LOCK_ACT_LOCK, ARC_LOCK_TGT_BOARD, BOARD, 100, k_gold_salt, g_ukey_pk);
    g_fail_save = true;
    CHECK(arc_lock_apply_command(&l, cmd, 156) == ARC_LOCK_STORAGE && arc_lock_state(&l) == ARC_LOCK_NORMAL && l.ctr == 0, "storage failure: state unchanged");
    g_fail_save = false;
    CHECK(arc_lock_apply_command(&l, cmd, 156) == ARC_LOCK_OK, "retry after the storage error works");
    CHECK(arc_lock_apply_command(&l, cmd, 156) == ARC_LOCK_REPLAY, "same command again = replay");

    make_cmd(unl, ARC_LOCK_ACT_ADMIN_UNLOCK, ARC_LOCK_TGT_BOARD, BOARD, 90, NULL, NULL);
    CHECK(arc_lock_apply_command(&l, unl, 156) == ARC_LOCK_REPLAY && arc_lock_state(&l) == ARC_LOCK_LOCKED, "older counter = replay");
    make_cmd(unl, ARC_LOCK_ACT_ADMIN_UNLOCK, ARC_LOCK_TGT_BOARD, BOARD, 101, NULL, NULL);
    CHECK(arc_lock_apply_command(&l, unl, 156) == ARC_LOCK_OK && arc_lock_state(&l) == ARC_LOCK_NORMAL && l.ctr == 101, "admin unlock");
    CHECK(arc_lock_apply_command(&l, cmd, 156) == ARC_LOCK_REPLAY, "captured old LOCK cannot be replayed after unlock");

    /* persistence across a reboot */
    make_cmd(cmd, ARC_LOCK_ACT_DISABLE, ARC_LOCK_TGT_BOARD, BOARD, 200, k_gold_salt, g_ukey_pk);
    CHECK(arc_lock_apply_command(&l, cmd, 156) == ARC_LOCK_OK, "disable");
    new_lock(&l2, g_admin_pk, "");
    CHECK(arc_lock_state(&l2) == ARC_LOCK_DISABLED && l2.ctr == 200 && !arc_lock_allows(&l2, ARC_CAP_SENSORS), "disabled state survives a reboot");
    CHECK(arc_lock_apply_command(&l2, cmd, 156) == ARC_LOCK_REPLAY, "replay protection survives a reboot");

    /* damaged record: fail closed, admin-only recovery */
    g_rec[20] ^= 0xFF;
    new_lock(&l2, g_admin_pk, "");
    uint8_t s[16], n[16];
    CHECK(arc_lock_state(&l2) == ARC_LOCK_LOCKED && arc_lock_challenge(&l2, s, n) == ARC_LOCK_NO_UNLOCK_KEY, "damaged record = locked, no unlock key");
    CHECK(arc_lock_allows(&l2, ARC_CAP_SENSORS) && !arc_lock_allows(&l2, ARC_CAP_UPLINK | ARC_CAP_SENSORS), "locked: sensing yes, uplink no");
    make_cmd(unl, ARC_LOCK_ACT_ADMIN_UNLOCK, ARC_LOCK_TGT_ALL, "", 1, NULL, NULL);
    CHECK(arc_lock_apply_command(&l2, unl, 156) == ARC_LOCK_OK && arc_lock_state(&l2) == ARC_LOCK_NORMAL, "admin can recover a damaged record");
}

static void test_unlock_flow(void)
{
    arc_lock_t l;
    uint8_t cmd[156], sig[64], salt[16], nonce[16];

    reset_world();
    make_keys();
    new_lock(&l, g_admin_pk, "");
    CHECK(arc_lock_challenge(&l, salt, nonce) == ARC_LOCK_BAD_STATE, "no challenge while normal");
    make_cmd(cmd, ARC_LOCK_ACT_LOCK, ARC_LOCK_TGT_BOARD, BOARD, 10, k_gold_salt, g_ukey_pk);
    CHECK(arc_lock_apply_command(&l, cmd, 156) == ARC_LOCK_OK, "lock");

    CHECK(arc_lock_unlock(&l, sig) == ARC_LOCK_NO_CHALLENGE, "unlock without a challenge refused");
    CHECK(arc_lock_challenge(&l, salt, nonce) == ARC_LOCK_OK, "challenge");
    answer(&l, sig, g_ukey_sk, nonce);
    g_now += 61000;
    CHECK(arc_lock_unlock(&l, sig) == ARC_LOCK_NO_CHALLENGE && arc_lock_state(&l) == ARC_LOCK_LOCKED, "expired challenge refused");

    CHECK(arc_lock_challenge(&l, salt, nonce) == ARC_LOCK_OK, "fresh challenge");
    answer(&l, sig, g_admin_sk, nonce);                        /* wrong key (admin key is not the unlock key) */
    CHECK(arc_lock_unlock(&l, sig) == ARC_LOCK_BAD_PROOF && l.fails == 1, "wrong key refused and counted");
    CHECK(arc_lock_unlock(&l, sig) == ARC_LOCK_NO_CHALLENGE, "a challenge answers only once");

    g_rand[0] ^= 1;
    CHECK(arc_lock_challenge(&l, salt, nonce) == ARC_LOCK_OK, "another challenge");
    uint8_t old_nonce[16];
    memcpy(old_nonce, nonce, 16);
    answer(&l, sig, g_ukey_sk, old_nonce);
    g_rand[0] ^= 1;
    CHECK(arc_lock_challenge(&l, salt, nonce) == ARC_LOCK_OK && memcmp(nonce, old_nonce, 16) != 0, "new nonce");
    CHECK(arc_lock_unlock(&l, sig) == ARC_LOCK_BAD_PROOF && l.fails == 2, "a signature for an older challenge does not work (replay)");
    CHECK(arc_lock_challenge(&l, salt, nonce) == ARC_LOCK_OK, "third challenge (no delay before the third failure)");
    answer(&l, sig, g_admin_sk, nonce);
    CHECK(arc_lock_unlock(&l, sig) == ARC_LOCK_BAD_PROOF, "third wrong attempt");

    /* brute force protection: 3 failures -> 15 s wait, then longer; also across a reboot */
    CHECK(l.fails == 3, "three failures so far");
    CHECK(arc_lock_challenge(&l, salt, nonce) == ARC_LOCK_THROTTLED, "throttled after 3 failures");
    g_now += 14000;
    CHECK(arc_lock_challenge(&l, salt, nonce) == ARC_LOCK_THROTTLED, "still throttled at 14 s");
    g_now += 2000;
    CHECK(arc_lock_challenge(&l, salt, nonce) == ARC_LOCK_OK, "allowed after 15 s");
    answer(&l, sig, g_admin_sk, nonce);
    CHECK(arc_lock_unlock(&l, sig) == ARC_LOCK_BAD_PROOF && l.fails == 4, "fourth failure");
    g_now += 20000;
    CHECK(arc_lock_challenge(&l, salt, nonce) == ARC_LOCK_THROTTLED, "penalty doubled to 30 s");

    arc_lock_t rebooted;
    g_now = 5;                                                  /* power cycle: uptime restarts */
    new_lock(&rebooted, g_admin_pk, "");
    CHECK(rebooted.fails == 4 && arc_lock_challenge(&rebooted, salt, nonce) == ARC_LOCK_THROTTLED, "rebooting does not skip the delay");
    g_now += 31000;
    CHECK(arc_lock_challenge(&rebooted, salt, nonce) == ARC_LOCK_OK, "delay over");
    answer(&rebooted, sig, g_ukey_sk, nonce);
    CHECK(arc_lock_unlock(&rebooted, sig) == ARC_LOCK_OK && arc_lock_state(&rebooted) == ARC_LOCK_NORMAL && rebooted.fails == 0, "right key unlocks and resets the counter");
    CHECK(arc_lock_unlock(&rebooted, sig) == ARC_LOCK_BAD_STATE, "unlock while normal");
    arc_lock_t after;
    new_lock(&after, g_admin_pk, "");
    CHECK(arc_lock_state(&after) == ARC_LOCK_NORMAL, "unlocked state persists");
}

static void test_set_tower_and_caps(void)
{
    arc_lock_t l;
    uint8_t cmd[156], data[32];

    reset_world();
    make_keys();
    new_lock(&l, g_admin_pk, "");
    memset(data, 0, 32);
    memcpy(data, "REOTI-07", 8);
    make_cmd(cmd, ARC_LOCK_ACT_SET_TOWER, ARC_LOCK_TGT_BOARD, BOARD, 30, NULL, data);
    CHECK(arc_lock_apply_command(&l, cmd, 156) == ARC_LOCK_OK && strcmp(l.tower_id, "REOTI-07") == 0 && strcmp(g_stored_tower, "REOTI-07") == 0, "tower id assigned and stored");
    make_cmd(cmd, ARC_LOCK_ACT_LOCK, ARC_LOCK_TGT_TOWER, "REOTI-07", 31, k_gold_salt, g_ukey_pk);
    CHECK(arc_lock_apply_command(&l, cmd, 156) == ARC_LOCK_OK, "the new tower id is usable as a target at once");
    make_cmd(cmd, ARC_LOCK_ACT_SET_TOWER, ARC_LOCK_TGT_ALL, "", 32, NULL, data);
    CHECK(arc_lock_apply_command(&l, cmd, 156) == ARC_LOCK_BAD_FORMAT, "tower id cannot be set for 'all'");
    memcpy(data, "BAD ID", 6);
    make_cmd(cmd, ARC_LOCK_ACT_SET_TOWER, ARC_LOCK_TGT_BOARD, BOARD, 33, NULL, data);
    CHECK(arc_lock_apply_command(&l, cmd, 156) == ARC_LOCK_BAD_FORMAT, "tower id with a space refused");
    CHECK(arc_lock_state(&l) == ARC_LOCK_LOCKED, "setting the tower id leaves the lock state alone");

    arc_lock_t d;
    new_lock(&d, g_admin_pk, "");
    make_cmd(cmd, ARC_LOCK_ACT_DISABLE, ARC_LOCK_TGT_ALL, "", 40, k_gold_salt, g_ukey_pk);
    CHECK(arc_lock_apply_command(&d, cmd, 156) == ARC_LOCK_OK && !arc_lock_allows(&d, ARC_CAP_SENSORS) && !arc_lock_allows(&d, ARC_CAP_APPS), "disabled: nothing allowed");
    CHECK(arc_lock_allows(&d, 0u), "an empty capability set is always allowed");
}

static void test_console(void)
{
    arc_lock_t l;
    char reply[200];
    bool changed;
    uint8_t cmd[156], sig[64];
    char line[400];

    reset_world();
    make_keys();
    memcpy(g_rand, k_gold_nonce, 16);
    new_lock(&l, k_gold_admin_pub, "REOTI-01");
    arc_admin_handle_line(&l, "some boot log line", reply, sizeof(reply), &changed);
    CHECK(reply[0] == 0 && !changed, "non-ZLK lines are ignored");
    arc_admin_handle_line(&l, "ZLK STATUS", reply, sizeof(reply), &changed);
    CHECK(strcmp(reply, "ZLK-OK state=normal board=" BOARD " tower=REOTI-01 fails=0 ctr=0") == 0 && !changed, "status line");
    arc_admin_handle_line(&l, "ZLK BOGUS", reply, sizeof(reply), &changed);
    CHECK(strcmp(reply, "ZLK-ERR unknown-command") == 0, "unknown command");
    arc_admin_handle_line(&l, "ZLK CMD 5a4c", reply, sizeof(reply), &changed);
    CHECK(strcmp(reply, "ZLK-ERR bad-format") == 0 && !changed, "short hex refused");

    strcpy(line, "ZLK CMD ");
    for (size_t i = 0; i < 156; i++) { sprintf(line + 8 + 2 * i, "%02x", k_gold_cmd[i]); }
    arc_admin_handle_line(&l, line, reply, sizeof(reply), &changed);
    CHECK(strcmp(reply, "ZLK-OK state=locked") == 0 && changed, "hex command applied, reboot requested");
    line[20] = (line[20] == '0') ? '1' : '0';
    arc_admin_handle_line(&l, line, reply, sizeof(reply), &changed);
    CHECK(strncmp(reply, "ZLK-ERR", 7) == 0 && !changed, "corrupted hex command rejected");
    line[20] = (line[20] == '0') ? '1' : '0';
    arc_admin_handle_line(&l, line, reply, sizeof(reply), &changed);
    CHECK(strcmp(reply, "ZLK-ERR replay") == 0 && !changed, "replayed command reported, no reboot");

    arc_admin_handle_line(&l, "ZLK CHAL", reply, sizeof(reply), &changed);
    CHECK(strncmp(reply, "ZLK-OK salt=a0a1a2a3a4a5a6a7a8a9aaabacadaeaf nonce=404142434445464748494a4b4c4d4e4f board=" BOARD " ctr=1000", 70) == 0, "challenge line");
    char u[200] = "ZLK UNLOCK ";
    for (size_t i = 0; i < 64; i++) { sprintf(u + 11 + 2 * i, "%02x", k_gold_sig[i]); }
    arc_admin_handle_line(&l, u, reply, sizeof(reply), &changed);
    CHECK(strcmp(reply, "ZLK-OK state=normal") == 0 && changed, "golden unlock over the text protocol");
    arc_admin_handle_line(&l, "ZLK CHAL", reply, sizeof(reply), &changed);
    CHECK(strcmp(reply, "ZLK-ERR bad-state") == 0, "challenge while normal");
    arc_admin_handle_line(&l, "ZLK UNLOCK 00", reply, sizeof(reply), &changed);
    CHECK(strcmp(reply, "ZLK-ERR bad-format") == 0, "short signature refused");

    char tiny[12];                                              /* output buffer too small must not overflow */
    arc_admin_handle_line(&l, "ZLK STATUS", tiny, sizeof(tiny), &changed);
    CHECK(strlen(tiny) < sizeof(tiny), "reply is truncated safely");
    (void)cmd; (void)sig;
}

int main(void)
{
    test_golden();
    test_command_integrity();
    test_replay_storage_persistence();
    test_unlock_flow();
    test_set_tower_and_caps();
    test_console();
    printf(g_failures == 0 ? "lock host tests: ALL PASS\n" : "lock host tests: %d FAILURE(S)\n", g_failures);
    return g_failures != 0;
}
