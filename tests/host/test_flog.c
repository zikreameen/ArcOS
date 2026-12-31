/* Host test of the flash ring log on simulated NOR flash with a power cut at every flash operation. */
#include <arc/flog.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SECTOR 4096u
#define NSEC 3u
static uint8_t g_mem[SECTOR * NSEC];
static long g_ops, g_cut;
static bool g_dead;
static int g_failures;
#define CHECK(c, m) do { if (!(c)) { printf("FAIL %s (line %d)\n", m, __LINE__); g_failures++; } } while (0)

static arc_status_t f_read(void *c, uint32_t off, void *dst, size_t n) { (void)c; if (off + n > sizeof(g_mem)) { return ARC_E_INVAL; } memcpy(dst, g_mem + off, n); return ARC_OK; }
static arc_status_t f_write(void *c, uint32_t off, const void *src, size_t n)
{
    (void)c;
    if (g_dead) { return ARC_E_IO; }
    if ((off & 3u) != 0u || (n & 3u) != 0u || off + n > sizeof(g_mem)) { printf("BAD WRITE off=%u n=%zu\n", off, n); abort(); }
    const uint8_t *s = src;
    size_t done = n;
    if (g_cut >= 0 && g_ops++ == g_cut) { done = (n / 2u) & ~3u; g_dead = true; }
    for (size_t i = 0; i < done; i++) { g_mem[off + i] &= s[i]; }
    return g_dead ? ARC_E_IO : ARC_OK;
}
static arc_status_t f_erase(void *c, uint32_t sec)
{
    (void)c;
    if (g_dead) { return ARC_E_IO; }
    if (g_cut >= 0 && g_ops++ == g_cut) {
        for (uint32_t i = 0; i < SECTOR; i++) { g_mem[sec * SECTOR + i] = (i < SECTOR / 2u) ? 0xFFu : (uint8_t)(i * 31u); }
        g_dead = true;
        return ARC_E_IO;
    }
    memset(g_mem + sec * SECTOR, 0xFF, SECTOR);
    return ARC_OK;
}
static const arc_flash_dev_t g_dev = { SECTOR, NSEC, f_read, f_write, f_erase, NULL };

#define REC 44u
static void make(uint8_t *r, uint32_t k) { for (uint32_t i = 0; i < REC; i++) { r[i] = (uint8_t)(k * 7u + i * 13u); } }

static bool check_all(arc_flog_t *l, uint32_t *n_out)
{
    arc_flog_iter_t it;
    uint8_t r[REC], want[REC];
    uint32_t seq, prev = 0, n = 0;
    arc_flog_iter_begin(l, &it, 0);
    while (arc_flog_iter_next(&it, r, &seq) == ARC_OK) {
        make(want, seq);
        if (memcmp(r, want, REC) != 0 || (prev != 0 && seq != prev + 1)) { return false; }
        prev = seq;
        n++;
    }
    *n_out = n;
    return n == 0 || prev == l->last_seq;
}

int main(void)
{
    arc_flog_t l;
    uint8_t r[REC], out[REC];
    uint32_t seq, n;

    memset(g_mem, 0xFF, sizeof(g_mem));
    g_cut = -1; g_dead = false;
    CHECK(arc_flog_mount(&l, &g_dev, REC) == ARC_OK && l.last_seq == 0 && l.slots_per_sector == (SECTOR - 16) / 52, "mount an empty log");
    arc_flog_iter_t it;
    arc_flog_iter_begin(&l, &it, 0);
    CHECK(arc_flog_iter_next(&it, out, &seq) != ARC_OK, "empty log iterates nothing");
    for (uint32_t k = 1; k <= 40; k++) { make(r, k); CHECK(arc_flog_append(&l, r) == ARC_OK && l.last_seq == k, "append"); }
    CHECK(check_all(&l, &n) && n == 40 && arc_flog_first_seq(&l) == 1, "40 records read back in order");
    arc_flog_t l2;
    CHECK(arc_flog_mount(&l2, &g_dev, REC) == ARC_OK && l2.last_seq == 40 && check_all(&l2, &n) && n == 40, "remount keeps everything");
    arc_flog_iter_begin(&l2, &it, 25);
    CHECK(arc_flog_iter_next(&it, out, &seq) == ARC_OK && seq == 25, "resume from a sequence number");
    CHECK(arc_flog_mount(&l2, &g_dev, 40) == ARC_OK && l2.last_seq == 0, "a different record size does not see the old data");
    arc_flog_mount(&l2, &g_dev, REC);
    for (uint32_t k = 41; k <= 400; k++) { make(r, k); CHECK(arc_flog_append(&l2, r) == ARC_OK, "append through many wraps"); }
    CHECK(check_all(&l2, &n) && l2.last_seq == 400 && arc_flog_first_seq(&l2) > 1 && n == l2.last_seq - arc_flog_first_seq(&l2) + 1,
          "the ring keeps the newest records, oldest are recycled");
    arc_flog_iter_begin(&l2, &it, 1);
    CHECK(arc_flog_iter_next(&it, out, &seq) == ARC_OK && seq == arc_flog_first_seq(&l2), "asking for recycled records starts at the oldest kept");
    arc_flog_iter_begin(&l2, &it, 401);
    CHECK(arc_flog_iter_next(&it, out, &seq) != ARC_OK, "nothing beyond the newest");

    /* a power cut at every flash operation of 150 appends */
    memset(g_mem, 0xFF, sizeof(g_mem));
    g_cut = 1000000; g_dead = false; g_ops = 0;
    arc_flog_mount(&l, &g_dev, REC);
    for (uint32_t k = 1; k <= 150; k++) { make(r, k); (void)arc_flog_append(&l, r); }
    long total = g_ops, checked = 0;
    for (long cut = 0; cut < total; cut++) {
        memset(g_mem, 0xFF, sizeof(g_mem));
        g_cut = cut; g_dead = false; g_ops = 0;
        arc_flog_mount(&l, &g_dev, REC);
        uint32_t acked = 0;
        for (uint32_t k = 1; k <= 150; k++) {
            make(r, l.last_seq + 1);
            if (arc_flog_append(&l, r) != ARC_OK) { break; }
            acked = l.last_seq;
        }
        g_dead = false; g_cut = -1;
        arc_flog_t rr;
        CHECK(arc_flog_mount(&rr, &g_dev, REC) == ARC_OK, "remount after a cut");
        if (!check_all(&rr, &n) || rr.last_seq < acked) { printf("  cut %ld: log inconsistent or lost acknowledged records\n", cut); g_failures++; }
        for (uint32_t k = 0; k < 90; k++) {                    /* the log keeps working, also across further wraps */
            make(r, rr.last_seq + 1);
            if (arc_flog_append(&rr, r) != ARC_OK) { printf("  cut %ld: cannot append after recovery\n", cut); g_failures++; break; }
        }
        if (!check_all(&rr, &n)) { printf("  cut %ld: inconsistent after more appends\n", cut); g_failures++; }
        checked++;
        if (g_failures > 20) { return 1; }
    }
    printf("flash log power-cut test: %ld cut points over %ld flash operations, all recovered\n", checked, total);
    printf(g_failures == 0 ? "flog host tests: ALL PASS\n" : "flog host tests: %d FAILURE(S)\n", g_failures);
    return g_failures != 0;
}
