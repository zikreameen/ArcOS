/* Text front-end of Z-Lock for the admin console. Pure logic: no I/O, easy to test on the host. */
#include <arc/lock.h>
#include <arc/lib/printf.h>
#include <arc/lib/string.h>

static int hex_val(char c)
{
    if (c >= '0' && c <= '9') { return c - '0'; }
    if (c >= 'a' && c <= 'f') { return c - 'a' + 10; }
    if (c >= 'A' && c <= 'F') { return c - 'A' + 10; }
    return -1;
}

/* Decode exactly n bytes of hex (2n chars, then end of string). */
static bool hex_decode(const char *s, uint8_t *out, size_t n)
{
    for (size_t i = 0u; i < n; i++) {
        int hi = hex_val(s[2u * i]);
        int lo = (hi < 0) ? -1 : hex_val(s[2u * i + 1u]);
        if (hi < 0 || lo < 0) {
            return false;
        }
        out[i] = (uint8_t)((hi << 4) | lo);
    }
    return s[2u * n] == '\0';
}

static void hex_encode(const uint8_t *in, size_t n, char *out)
{
    static const char digits[] = "0123456789abcdef";

    for (size_t i = 0u; i < n; i++) {
        out[2u * i] = digits[in[i] >> 4];
        out[2u * i + 1u] = digits[in[i] & 0xFu];
    }
    out[2u * n] = '\0';
}

static void reply_result(const arc_lock_t *l, arc_lock_result_t r, char *reply, size_t cap)
{
    if (r == ARC_LOCK_OK) {
        (void)arc_snprintf(reply, cap, "ZLK-OK state=%s", arc_lock_state_name(l->state));
    } else {
        (void)arc_snprintf(reply, cap, "ZLK-ERR %s", arc_lock_result_name(r));
    }
}

void arc_admin_handle_line(arc_lock_t *l, const char *line, char *reply, size_t cap, bool *state_changed)
{
    *state_changed = false;
    reply[0] = '\0';
    if (strncmp(line, "ZLK ", 4) != 0) {
        return;
    }
    const char *cmd = line + 4;

    if (strcmp(cmd, "STATUS") == 0) {
        (void)arc_snprintf(reply, cap, "ZLK-OK state=%s board=%s tower=%s fails=%u ctr=%u",
                           arc_lock_state_name(l->state), l->board_id, (l->tower_id[0] != '\0') ? l->tower_id : "-",
                           (unsigned)l->fails, (unsigned)l->ctr);
    } else if (strncmp(cmd, "CMD ", 4) == 0) {
        uint8_t buf[ARC_LOCK_CMD_SIZE];
        arc_lock_state_t before = l->state;
        uint32_t ctr_before = l->ctr;
        if (!hex_decode(cmd + 4, buf, sizeof(buf))) {
            (void)arc_snprintf(reply, cap, "ZLK-ERR bad-format");
            return;
        }
        arc_lock_result_t r = arc_lock_apply_command(l, buf, sizeof(buf));
        reply_result(l, r, reply, cap);
        *state_changed = (r == ARC_LOCK_OK) && (l->state != before || l->ctr != ctr_before);
    } else if (strcmp(cmd, "CHAL") == 0) {
        uint8_t salt[16];
        uint8_t nonce[16];
        arc_lock_result_t r = arc_lock_challenge(l, salt, nonce);
        if (r != ARC_LOCK_OK) {
            reply_result(l, r, reply, cap);
            return;
        }
        char hs[33];
        char hn[33];
        hex_encode(salt, 16u, hs);
        hex_encode(nonce, 16u, hn);
        (void)arc_snprintf(reply, cap, "ZLK-OK salt=%s nonce=%s board=%s ctr=%u", hs, hn, l->board_id,
                           (unsigned)l->ctr);
    } else if (strncmp(cmd, "UNLOCK ", 7) == 0) {
        uint8_t sig[64];
        if (!hex_decode(cmd + 7, sig, sizeof(sig))) {
            (void)arc_snprintf(reply, cap, "ZLK-ERR bad-format");
            return;
        }
        arc_lock_result_t r = arc_lock_unlock(l, sig);
        reply_result(l, r, reply, cap);
        *state_changed = (r == ARC_LOCK_OK);
    } else {
        (void)arc_snprintf(reply, cap, "ZLK-ERR unknown-command");
    }
}
