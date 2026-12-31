#include <arc/flog.h>
#include <arc/lib/string.h>

#define SECTOR_HDR   16u
#define MAGIC        0x474C465Au            /* "ZFLG" little endian */
#define NONE         0xFFFFFFFFu

static uint32_t crc32(const uint8_t *p, size_t n)
{
    uint32_t crc = 0xFFFFFFFFu;

    while (n-- > 0u) {
        crc ^= *p++;
        for (int k = 0; k < 8; k++) {
            crc = (crc >> 1) ^ (0xEDB88320u & (uint32_t)(-(int32_t)(crc & 1u)));
        }
    }
    return ~crc;
}

static uint32_t align4(uint32_t v) { return (v + 3u) & ~3u; }

static arc_status_t rd(const arc_flog_t *l, uint32_t sec, uint32_t off, void *dst, size_t n)
{
    return l->dev->read(l->dev->ctx, sec * l->dev->sector_size + off, dst, n);
}

/* header of a sector: returns its sequence or 0 when the sector holds no valid log data */
static uint32_t read_header(const arc_flog_t *l, uint32_t sec)
{
    uint32_t h[4];

    if (rd(l, sec, 0u, h, sizeof(h)) != ARC_OK || h[0] != MAGIC || h[2] != l->rec_size ||
        h[3] != crc32((const uint8_t *)h, 12u) || h[1] == 0u) {
        return 0u;
    }
    return h[1];
}

/* slot state: 1 = valid record (seq filled in), 0 = blank, -1 = used but damaged */
static int read_slot(const arc_flog_t *l, uint32_t sec, uint32_t slot, void *rec, uint32_t *seq)
{
    uint8_t buf[4u + ARC_FLOG_MAX_REC + 4u + 4u];
    uint32_t off = SECTOR_HDR + slot * l->slot_size;
    bool blank = true;

    if (rd(l, sec, off, buf, l->slot_size) != ARC_OK) {
        return -1;
    }
    for (uint32_t i = 0u; i < l->slot_size; i++) {
        if (buf[i] != 0xFFu) {
            blank = false;
            break;
        }
    }
    if (blank) {
        return 0;
    }
    uint32_t s;
    uint32_t c;
    memcpy(&s, buf, 4);
    memcpy(&c, buf + 4u + l->rec_size, 4);
    if (s == 0u || s == NONE || c != crc32(buf, 4u + l->rec_size)) {
        return -1;
    }
    if (rec != NULL) {
        memcpy(rec, buf + 4, l->rec_size);
    }
    *seq = s;
    return 1;
}

static void scan_sector(arc_flog_t *l, uint32_t sec, uint32_t *used_slots)
{
    uint32_t used = 0u;

    l->sector_first[sec] = 0u;
    l->sector_last[sec] = 0u;
    for (uint32_t slot = 0u; slot < l->slots_per_sector; slot++) {
        uint32_t seq = 0u;
        int st = read_slot(l, sec, slot, NULL, &seq);
        if (st == 0) {
            break;
        }
        used = slot + 1u;                       /* a damaged slot is used up too: never write over it */
        if (st > 0) {
            if (l->sector_first[sec] == 0u) {
                l->sector_first[sec] = seq;
            }
            l->sector_last[sec] = seq;
        }
    }
    *used_slots = used;
}

arc_status_t arc_flog_mount(arc_flog_t *l, const arc_flash_dev_t *dev, uint32_t rec_size)
{
    if (l == NULL || dev == NULL || dev->sector_count < 2u || dev->sector_count > ARC_FLOG_MAX_SECTORS ||
        rec_size == 0u || rec_size > ARC_FLOG_MAX_REC || (dev->sector_size & 3u) != 0u) {
        return ARC_E_INVAL;
    }
    memset(l, 0, sizeof(*l));
    l->dev = dev;
    l->rec_size = rec_size;
    l->slot_size = align4(4u + rec_size + 4u);
    l->slots_per_sector = (dev->sector_size - SECTOR_HDR) / l->slot_size;
    l->active = NONE;
    for (uint32_t s = 0u; s < dev->sector_count; s++) {
        l->sector_seq[s] = read_header(l, s);
    }
    uint32_t best = 0u;
    for (uint32_t s = 0u; s < dev->sector_count; s++) {
        uint32_t used = 0u;
        if (l->sector_seq[s] == 0u) {
            continue;
        }
        scan_sector(l, s, &used);
        if (l->sector_last[s] > l->last_seq) {
            l->last_seq = l->sector_last[s];
        }
        if (l->sector_seq[s] > best) {
            best = l->sector_seq[s];
            l->active = s;
            l->active_seq = best;
            l->next_slot = used;
        }
    }
    l->mounted = true;
    return ARC_OK;
}

static arc_status_t open_next_sector(arc_flog_t *l)
{
    uint32_t next = (l->active == NONE) ? 0u : (l->active + 1u) % l->dev->sector_count;
    uint32_t seq = l->active_seq + 1u;
    uint32_t h[4] = { MAGIC, seq, l->rec_size, 0u };
    arc_status_t rc = l->dev->erase(l->dev->ctx, next);

    h[3] = crc32((const uint8_t *)h, 12u);
    if (rc == ARC_OK) {
        rc = l->dev->write(l->dev->ctx, next * l->dev->sector_size, h, sizeof(h));
    }
    if (rc != ARC_OK) {
        l->sector_seq[next] = 0u;
        return rc;
    }
    l->active = next;
    l->active_seq = seq;
    l->next_slot = 0u;
    l->sector_seq[next] = seq;
    l->sector_first[next] = 0u;
    l->sector_last[next] = 0u;
    return ARC_OK;
}

arc_status_t arc_flog_append(arc_flog_t *l, const void *rec)
{
    uint8_t buf[4u + ARC_FLOG_MAX_REC + 4u + 4u];

    if (l == NULL || !l->mounted || rec == NULL) {
        return ARC_E_INVAL;
    }
    if (l->active == NONE || l->next_slot >= l->slots_per_sector) {
        arc_status_t rc = open_next_sector(l);
        if (rc != ARC_OK) {
            return rc;
        }
    }
    uint32_t seq = l->last_seq + 1u;
    uint32_t c;
    memset(buf, 0xFF, sizeof(buf));
    memcpy(buf, &seq, 4);
    memcpy(buf + 4, rec, l->rec_size);
    c = crc32(buf, 4u + l->rec_size);
    memcpy(buf + 4u + l->rec_size, &c, 4);
    uint32_t off = l->active * l->dev->sector_size + SECTOR_HDR + l->next_slot * l->slot_size;
    l->next_slot++;                                             /* a failed write leaves a damaged slot behind: do not reuse it */
    arc_status_t rc = l->dev->write(l->dev->ctx, off, buf, l->slot_size);
    if (rc != ARC_OK) {
        return rc;
    }
    l->last_seq = seq;
    if (l->sector_first[l->active] == 0u) {
        l->sector_first[l->active] = seq;
    }
    l->sector_last[l->active] = seq;
    return ARC_OK;
}

uint32_t arc_flog_first_seq(const arc_flog_t *l)
{
    uint32_t first = 0u;

    for (uint32_t s = 0u; s < l->dev->sector_count; s++) {
        if (l->sector_seq[s] != 0u && l->sector_first[s] != 0u && (first == 0u || l->sector_first[s] < first)) {
            first = l->sector_first[s];
        }
    }
    return first;
}

void arc_flog_iter_begin(arc_flog_t *l, arc_flog_iter_t *it, uint32_t from_seq)
{
    uint32_t first = arc_flog_first_seq(l);

    it->log = l;
    it->done = (l->last_seq == 0u) || from_seq > l->last_seq;
    it->next_seq = (from_seq < first) ? first : from_seq;
    it->sector = NONE;
    it->slot = 0u;
    if (it->done) {
        return;
    }
    /* the sector with the smallest header sequence that still holds a record >= next_seq */
    uint32_t best = 0u;
    for (uint32_t s = 0u; s < l->dev->sector_count; s++) {
        if (l->sector_seq[s] != 0u && l->sector_last[s] >= it->next_seq && (best == 0u || l->sector_seq[s] < best)) {
            best = l->sector_seq[s];
            it->sector = s;
        }
    }
    it->done = (it->sector == NONE);
}

arc_status_t arc_flog_iter_next(arc_flog_iter_t *it, void *rec, uint32_t *seq)
{
    arc_flog_t *l = it->log;

    while (!it->done) {
        while (it->slot < l->slots_per_sector) {
            uint32_t s = 0u;
            int st = read_slot(l, it->sector, it->slot, rec, &s);
            it->slot++;
            if (st == 0) {
                it->slot = l->slots_per_sector;                  /* rest of this sector is blank */
            } else if (st > 0 && s >= it->next_seq) {
                it->next_seq = s + 1u;
                *seq = s;
                return ARC_OK;
            }
        }
        uint32_t want = l->sector_seq[it->sector] + 1u;           /* the sector filled right after this one */
        uint32_t nxt = NONE;
        for (uint32_t k = 0u; k < l->dev->sector_count; k++) {
            if (l->sector_seq[k] == want) {
                nxt = k;
            }
        }
        if (nxt == NONE) {
            it->done = true;
        } else {
            it->sector = nxt;
            it->slot = 0u;
        }
    }
    return ARC_E_INVAL;
}
