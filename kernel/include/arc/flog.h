#ifndef ARC_FLOG_H
#define ARC_FLOG_H

#include <arc/flash_dev.h>

/*
 * Ring log of fixed-size records on NOR flash. Each sector starts with a header, records follow
 * as [sequence][payload][crc]. When the ring is full the oldest sector is erased and reused.
 * Sequence numbers only ever grow, so a reader can remember "the last record I have handled" and
 * resume after any restart. A power cut loses at most the record being written.
 */
#define ARC_FLOG_MAX_SECTORS 64u
#define ARC_FLOG_MAX_REC     120u

typedef struct {
    const arc_flash_dev_t *dev;
    uint32_t rec_size, slot_size, slots_per_sector;
    uint32_t active;                    /* sector being filled, or UINT32_MAX when the log is empty */
    uint32_t active_seq;                /* header sequence of the active sector */
    uint32_t next_slot;                 /* next free slot in the active sector */
    uint32_t last_seq;                  /* highest record sequence, 0 = empty */
    uint32_t sector_seq[ARC_FLOG_MAX_SECTORS];     /* 0 = sector holds nothing valid */
    uint32_t sector_first[ARC_FLOG_MAX_SECTORS];   /* lowest / highest record sequence per sector */
    uint32_t sector_last[ARC_FLOG_MAX_SECTORS];
    bool mounted;
} arc_flog_t;

typedef struct {
    arc_flog_t *log;
    uint32_t sector, slot, next_seq;
    bool done;
} arc_flog_iter_t;

arc_status_t arc_flog_mount(arc_flog_t *l, const arc_flash_dev_t *dev, uint32_t rec_size);
/* Append one record (rec_size bytes). The new record's sequence number is l->last_seq afterwards. */
arc_status_t arc_flog_append(arc_flog_t *l, const void *rec);
uint32_t arc_flog_first_seq(const arc_flog_t *l);               /* oldest record still stored (0 if empty) */
/* Iterate records with sequence >= from_seq, oldest first; arc_flog_iter_next fails at the end. */
void arc_flog_iter_begin(arc_flog_t *l, arc_flog_iter_t *it, uint32_t from_seq);
arc_status_t arc_flog_iter_next(arc_flog_iter_t *it, void *rec, uint32_t *seq);

#endif /* ARC_FLOG_H */
