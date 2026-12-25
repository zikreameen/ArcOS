#ifndef ARC_ZARC_H
#define ARC_ZARC_H

#include <arc/types.h>

/*
 * ZARC (.zarc) — Sandboxed App Container & Bytecode VM for Zikriyonium Arc.
 * Allows third-party apps to be installed and run safely without native code or kernel rebuilds.
 */
#define ARC_ZARC_MAGIC      0x4352415Au   /* "ZARC" little-endian */
#define ARC_ZARC_VERSION    1u
#define ARC_ZARC_HDR_SIZE   32u
#define ARC_ZARC_NAME_LEN   16u
#define ARC_ZARC_STACK_MAX  64u
#define ARC_ZARC_REGS       8u

typedef enum {
    ZARC_OP_HALT     = 0x00,
    ZARC_OP_PUSH_I32 = 0x01,  /* + int32 (4B LE) */
    ZARC_OP_ADD      = 0x02,
    ZARC_OP_SUB      = 0x03,
    ZARC_OP_MUL      = 0x04,
    ZARC_OP_DIV      = 0x05,
    ZARC_OP_CMP_GT   = 0x06,
    ZARC_OP_CMP_LT   = 0x07,
    ZARC_OP_CMP_EQ   = 0x08,
    ZARC_OP_JMP      = 0x09,  /* + uint16 target offset */
    ZARC_OP_JZ       = 0x0A,  /* + uint16 target offset (pops cond) */
    ZARC_OP_LOAD_R   = 0x0B,  /* + uint8 reg (0..7) */
    ZARC_OP_STORE_R  = 0x0C,  /* + uint8 reg (0..7), pops val */
    ZARC_OP_SYSCALL  = 0x10   /* + uint8 syscall id */
} arc_zarc_op_t;

typedef enum {
    ZARC_SYS_SLEEP_MS = 0x01, /* pop ms */
    ZARC_SYS_LOG_I32  = 0x02, /* pop val */
    ZARC_SYS_GPIO_SET = 0x03, /* pop val, pop pin */
    ZARC_SYS_GPIO_GET = 0x04, /* pop pin -> push 0/1 */
    ZARC_SYS_ADC_READ = 0x05  /* pop pin -> push raw 0..4095 */
} arc_zarc_sys_t;

typedef struct {
    uint32_t magic;
    uint16_t version;
    uint16_t flags;
    uint32_t code_len;
    uint32_t crc32;
    char name[ARC_ZARC_NAME_LEN];
} arc_zarc_hdr_t;

typedef struct {
    void (*sleep_ms)(void *ctx, uint32_t ms);
    void (*log_i32)(void *ctx, const char *app_name, int32_t val);
    void (*gpio_set)(void *ctx, uint32_t pin, uint32_t val);
    int32_t (*gpio_get)(void *ctx, uint32_t pin);
    int32_t (*adc_read)(void *ctx, uint32_t pin);
    void *ctx;
} arc_zarc_host_t;

/* Verify header magic, version, bounds, and CRC32 of a .zarc binary image. */
arc_status_t arc_zarc_verify(const uint8_t *img, size_t len, arc_zarc_hdr_t *out_hdr);

/* Run a verified .zarc app in the sandboxed VM (max_steps=0 means unlimited). */
arc_status_t arc_zarc_run(const uint8_t *img, size_t len, const arc_zarc_host_t *host, uint32_t max_steps);

/* Check flash app slot (0x3E0000) and launch installed .zarc app in its own RTOS task. */
void arc_zarc_boot(void);

#endif /* ARC_ZARC_H */
