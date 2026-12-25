#ifndef ARC_LOCK_H
#define ARC_LOCK_H

#include <arc/types.h>

/*
 * Z-Lock: administrator control of a board.
 *
 *   NORMAL    everything runs.
 *   LOCKED    local sensing continues; uplink, app install, configuration changes are refused.
 *   DISABLED  nothing runs except the admin console (waiting to be unlocked).
 *
 * The administrator (holder of the Ed25519 admin key) signs a command naming a board id, a tower
 * id or "all". LOCK/DISABLE carry the public half of an *unlock key* derived from a secret the
 * admin chooses; unlocking later needs a signature made with that unlock key over a fresh
 * challenge, so the secret never crosses the wire and a flash dump reveals nothing reusable.
 * The admin key itself can also unlock (recovery). Commands carry a counter that must increase
 * (replay protection); wrong unlock attempts are rate limited, also across reboots.
 */
typedef enum {
    ARC_LOCK_NORMAL = 0,
    ARC_LOCK_LOCKED = 1,
    ARC_LOCK_DISABLED = 2
} arc_lock_state_t;

#define ARC_CAP_SENSORS (1u << 0)     /* sample sensors */
#define ARC_CAP_UPLINK  (1u << 1)     /* talk to the network / cloud */
#define ARC_CAP_INSTALL (1u << 2)     /* install or remove packages */
#define ARC_CAP_CONFIG  (1u << 3)     /* change configuration */
#define ARC_CAP_APPS    (1u << 4)     /* run installed applications */
#define ARC_CAP_ALL     0x1Fu

typedef enum {
    ARC_LOCK_OK = 0,
    ARC_LOCK_BAD_FORMAT,
    ARC_LOCK_BAD_SIGNATURE,
    ARC_LOCK_NOT_TARGETED,      /* valid command, but meant for another board/tower */
    ARC_LOCK_REPLAY,
    ARC_LOCK_STORAGE,           /* could not persist the new state; nothing changed */
    ARC_LOCK_BAD_STATE,         /* e.g. unlock requested while not locked */
    ARC_LOCK_THROTTLED,         /* too many wrong attempts: wait */
    ARC_LOCK_NO_CHALLENGE,      /* no (or expired) challenge outstanding */
    ARC_LOCK_BAD_PROOF,         /* unlock signature did not verify */
    ARC_LOCK_NO_UNLOCK_KEY      /* only the administrator can unlock this board */
} arc_lock_result_t;

#define ARC_LOCK_CMD_SIZE   156u
#define ARC_LOCK_ID_MAX     31u

/* Command actions. */
#define ARC_LOCK_ACT_LOCK        1u
#define ARC_LOCK_ACT_DISABLE     2u
#define ARC_LOCK_ACT_ADMIN_UNLOCK 3u
#define ARC_LOCK_ACT_SET_TOWER   4u
/* Target kinds. */
#define ARC_LOCK_TGT_ALL    0u
#define ARC_LOCK_TGT_BOARD  1u
#define ARC_LOCK_TGT_TOWER  2u

typedef struct {
    /* Persistent record of the lock state. load: ARC_OK + length, or an error when absent. */
    arc_status_t (*load)(void *ctx, uint8_t *buf, size_t cap, size_t *len);
    arc_status_t (*save)(void *ctx, const uint8_t *buf, size_t len);
    /* Persist a new tower id (so it survives reboots). */
    arc_status_t (*store_tower)(void *ctx, const char *tower_id);
    /* Fill out with n unpredictable bytes (used verbatim as the unlock challenge). */
    void (*random)(void *ctx, uint8_t *out, size_t n);
    uint32_t (*uptime_ms)(void *ctx);
    void *ctx;
} arc_lock_platform_t;

typedef struct {
    const arc_lock_platform_t *p;
    uint8_t admin_pub[32];
    char board_id[ARC_LOCK_ID_MAX + 1u];
    char tower_id[ARC_LOCK_ID_MAX + 1u];
    arc_lock_state_t state;
    uint32_t ctr;               /* highest accepted command counter */
    uint32_t fails;             /* wrong unlock attempts since the last success */
    uint8_t salt[16];           /* KDF salt the admin tool needs to derive the unlock key */
    uint8_t unlock_pub[32];     /* all zero: nobody but the admin can unlock */
    uint32_t penalty_until_ms;
    bool pending;
    uint8_t nonce[16];
    uint32_t challenge_deadline_ms;
} arc_lock_t;

arc_status_t arc_lock_init(arc_lock_t *l, const arc_lock_platform_t *p, const uint8_t admin_pub[32],
                           const char *board_id, const char *tower_id);
void arc_lock_set_tower_id(arc_lock_t *l, const char *tower_id);

arc_lock_state_t arc_lock_state(const arc_lock_t *l);
const char *arc_lock_state_name(arc_lock_state_t s);
const char *arc_lock_result_name(arc_lock_result_t r);
bool arc_lock_allows(const arc_lock_t *l, uint32_t caps);

/* Admin-signed command (exactly ARC_LOCK_CMD_SIZE bytes). */
arc_lock_result_t arc_lock_apply_command(arc_lock_t *l, const uint8_t *cmd, size_t len);
/* Unlock with the unlock key: first get a challenge, then answer it with a signature. */
arc_lock_result_t arc_lock_challenge(arc_lock_t *l, uint8_t salt[16], uint8_t nonce[16]);
arc_lock_result_t arc_lock_unlock(arc_lock_t *l, const uint8_t sig[64]);

/* Bytes the unlock signature must cover (so tools and tests build the same message). */
#define ARC_LOCK_PROOF_SIZE 60u
void arc_lock_proof_message(const char *board_id, const uint8_t nonce[16], uint32_t ctr,
                            uint8_t out[ARC_LOCK_PROOF_SIZE]);

/*
 * Text protocol for the admin console (one line in, one line out; lines not starting with
 * "ZLK " are ignored and give an empty reply):
 *   ZLK STATUS | ZLK CMD <hex> | ZLK CHAL | ZLK UNLOCK <hex signature>
 * *state_changed is set when the board must reboot to apply a new state.
 */
void arc_admin_handle_line(arc_lock_t *l, const char *line, char *reply, size_t cap, bool *state_changed);

#endif /* ARC_LOCK_H */
