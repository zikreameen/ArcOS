#include <arc/zarc.h>
#include <arc/lib/string.h>

static uint32_t rd_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint16_t rd_u16(const uint8_t *p)
{
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t crc32_calc(const uint8_t *p, size_t n)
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

arc_status_t arc_zarc_verify(const uint8_t *img, size_t len, arc_zarc_hdr_t *out_hdr)
{
    arc_zarc_hdr_t h;

    if (img == NULL || len < ARC_ZARC_HDR_SIZE) {
        return ARC_E_INVAL;
    }
    h.magic = rd_u32(img + 0u);
    h.version = rd_u16(img + 4u);
    h.flags = rd_u16(img + 6u);
    h.code_len = rd_u32(img + 8u);
    h.crc32 = rd_u32(img + 12u);
    memcpy(h.name, img + 16u, ARC_ZARC_NAME_LEN);
    h.name[ARC_ZARC_NAME_LEN - 1u] = '\0';

    if (h.magic != ARC_ZARC_MAGIC || h.version != ARC_ZARC_VERSION ||
        h.code_len == 0u || h.code_len > len - ARC_ZARC_HDR_SIZE) {
        return ARC_E_INVAL;
    }
    if (crc32_calc(img + ARC_ZARC_HDR_SIZE, h.code_len) != h.crc32) {
        return ARC_E_IO;
    }
    if (out_hdr != NULL) {
        *out_hdr = h;
    }
    return ARC_OK;
}

arc_status_t arc_zarc_run(const uint8_t *img, size_t len, const arc_zarc_host_t *host, uint32_t max_steps)
{
    arc_zarc_hdr_t h;
    arc_status_t rc = arc_zarc_verify(img, len, &h);
    if (rc != ARC_OK) {
        return rc;
    }

    const uint8_t *code = img + ARC_ZARC_HDR_SIZE;
    int32_t stack[ARC_ZARC_STACK_MAX];
    int32_t regs[ARC_ZARC_REGS];
    uint32_t sp = 0u;
    uint32_t pc = 0u;
    uint32_t steps = 0u;

    memset(regs, 0, sizeof(regs));

    while (pc < h.code_len) {
        if (max_steps > 0u && ++steps > max_steps) {
            return ARC_E_TIMEOUT;
        }
        uint8_t op = code[pc++];
        switch (op) {
        case ZARC_OP_HALT:
            return ARC_OK;
        case ZARC_OP_PUSH_I32:
            if (pc + 4u > h.code_len || sp >= ARC_ZARC_STACK_MAX) { return ARC_E_INVAL; }
            stack[sp++] = (int32_t)rd_u32(code + pc);
            pc += 4u;
            break;
        case ZARC_OP_ADD:
        case ZARC_OP_SUB:
        case ZARC_OP_MUL:
        case ZARC_OP_DIV:
        case ZARC_OP_CMP_GT:
        case ZARC_OP_CMP_LT:
        case ZARC_OP_CMP_EQ: {
            if (sp < 2u) { return ARC_E_INVAL; }
            int32_t b = stack[--sp];
            int32_t a = stack[--sp];
            int32_t res = 0;
            if (op == ZARC_OP_ADD) { res = a + b; }
            else if (op == ZARC_OP_SUB) { res = a - b; }
            else if (op == ZARC_OP_MUL) { res = a * b; }
            else if (op == ZARC_OP_DIV) { if (b == 0) { return ARC_E_INVAL; } res = a / b; }
            else if (op == ZARC_OP_CMP_GT) { res = (a > b) ? 1 : 0; }
            else if (op == ZARC_OP_CMP_LT) { res = (a < b) ? 1 : 0; }
            else { res = (a == b) ? 1 : 0; }
            stack[sp++] = res;
            break;
        }
        case ZARC_OP_JMP:
            if (pc + 2u > h.code_len) { return ARC_E_INVAL; }
            { uint16_t tgt = rd_u16(code + pc); if (tgt >= h.code_len) { return ARC_E_INVAL; } pc = tgt; }
            break;
        case ZARC_OP_JZ:
            if (pc + 2u > h.code_len || sp < 1u) { return ARC_E_INVAL; }
            {
                uint16_t tgt = rd_u16(code + pc);
                pc += 2u;
                if (tgt >= h.code_len) { return ARC_E_INVAL; }
                if (stack[--sp] == 0) { pc = tgt; }
            }
            break;
        case ZARC_OP_LOAD_R:
            if (pc + 1u > h.code_len || sp >= ARC_ZARC_STACK_MAX) { return ARC_E_INVAL; }
            { uint8_t r = code[pc++]; if (r >= ARC_ZARC_REGS) { return ARC_E_INVAL; } stack[sp++] = regs[r]; }
            break;
        case ZARC_OP_STORE_R:
            if (pc + 1u > h.code_len || sp < 1u) { return ARC_E_INVAL; }
            { uint8_t r = code[pc++]; if (r >= ARC_ZARC_REGS) { return ARC_E_INVAL; } regs[r] = stack[--sp]; }
            break;
        case ZARC_OP_SYSCALL: {
            if (pc + 1u > h.code_len) { return ARC_E_INVAL; }
            uint8_t sys_id = code[pc++];
            if (sys_id == ZARC_SYS_SLEEP_MS) {
                if (sp < 1u) { return ARC_E_INVAL; }
                int32_t ms = stack[--sp];
                if (host != NULL && host->sleep_ms != NULL && ms > 0) { host->sleep_ms(host->ctx, (uint32_t)ms); }
            } else if (sys_id == ZARC_SYS_LOG_I32) {
                if (sp < 1u) { return ARC_E_INVAL; }
                int32_t v = stack[--sp];
                if (host != NULL && host->log_i32 != NULL) { host->log_i32(host->ctx, h.name, v); }
            } else if (sys_id == ZARC_SYS_GPIO_SET) {
                if (sp < 2u) { return ARC_E_INVAL; }
                int32_t val = stack[--sp];
                int32_t pin = stack[--sp];
                if (host != NULL && host->gpio_set != NULL && pin >= 0) { host->gpio_set(host->ctx, (uint32_t)pin, (uint32_t)(val != 0)); }
            } else if (sys_id == ZARC_SYS_GPIO_GET) {
                if (sp < 1u) { return ARC_E_INVAL; }
                int32_t pin = stack[--sp];
                int32_t v = (host != NULL && host->gpio_get != NULL && pin >= 0) ? host->gpio_get(host->ctx, (uint32_t)pin) : 0;
                stack[sp++] = v;
            } else if (sys_id == ZARC_SYS_ADC_READ) {
                if (sp < 1u) { return ARC_E_INVAL; }
                int32_t pin = stack[--sp];
                int32_t v = (host != NULL && host->adc_read != NULL && pin >= 0) ? host->adc_read(host->ctx, (uint32_t)pin) : 0;
                stack[sp++] = v;
            } else {
                return ARC_E_INVAL;
            }
            break;
        }
        default:
            return ARC_E_INVAL;
        }
    }
    return ARC_OK;
}
