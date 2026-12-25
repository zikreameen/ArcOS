/*
 * ESP32 UART1/UART2 as general serial ports (modem, GPS, RS-485 transceivers...). Register
 * layout, clock-enable bits and GPIO-matrix signal numbers are from ESP-IDF's uart_reg.h,
 * dport_reg.h and gpio_sig_map.h.
 */
#include <arc/gpio.h>
#include <arc/soc/regs.h>
#include <arc/soc/soc.h>
#include <arc/task.h>
#include <arc/time.h>
#include <arc/uart_port.h>

#define UART_BASE(i)        (0x3FF40000u + (i) * 0x10000u + (((i) > 1u) ? 0xE000u : 0u))
#define UART_FIFO(i)        (UART_BASE(i) + 0x00u)
#define UART_CLKDIV(i)      (UART_BASE(i) + 0x14u)
#define UART_STATUS(i)      (UART_BASE(i) + 0x1Cu)
#define UART_CONF0(i)       (UART_BASE(i) + 0x20u)

#define CONF0_8N1           0x1Cu                    /* 8 data bits, 1 stop bit, no parity (reset default) */
#define CONF0_RXFIFO_RST    (1u << 17)
#define CONF0_TXFIFO_RST    (1u << 18)
#define CONF0_LOOPBACK      (1u << 14)

#define DPORT_PERIP_CLK_EN  0x3FF000C0u
#define DPORT_PERIP_RST_EN  0x3FF000C4u
#define DPORT_UART1_BIT     (1u << 5)
#define DPORT_UART2_BIT     (1u << 23)

#define GPIO_BASE           0x3FF44000u
#define GPIO_FUNC_OUT_SEL(n)   (GPIO_BASE + 0x530u + 4u * (n))
#define GPIO_FUNC_IN_SEL(sig)  (GPIO_BASE + 0x130u + 4u * (sig))
#define GPIO_IN_SEL_VIA_MATRIX (1u << 7)

#define TX_FIFO_LIMIT       120u
#define BURST_IDLE_US       2000u

static bool port_ok(uint32_t port)
{
    return port == 1u || port == 2u;
}

static uint32_t tx_signal(uint32_t port) { return (port == 1u) ? 17u : 198u; }   /* U1TXD / U2TXD */
static uint32_t rx_signal(uint32_t port) { return (port == 1u) ? 17u : 198u; }   /* U1RXD / U2RXD */

static uint32_t rx_count(uint32_t port) { return arc_reg_read(UART_STATUS(port)) & 0xFFu; }
static uint32_t tx_count(uint32_t port) { return (arc_reg_read(UART_STATUS(port)) >> 16) & 0xFFu; }

arc_status_t arc_uart_port_open(uint32_t port, uint32_t tx_pin, uint32_t rx_pin, uint32_t baud)
{
    if (!port_ok(port) || baud < 1200u || baud > 921600u) {
        return ARC_E_INVAL;
    }
    uint32_t bit = (port == 1u) ? DPORT_UART1_BIT : DPORT_UART2_BIT;
    uint32_t cpu = arc_soc_cpu_freq_hz();
    uint32_t apb = (cpu <= 40000000u) ? cpu : 80000000u;
    uint32_t div = (apb + baud / 2u) / baud;
    if (div == 0u || div > 0xFFFFFu) {
        return ARC_E_INVAL;
    }

    arc_status_t rc = arc_gpio_config(tx_pin, ARC_GPIO_OUTPUT, ARC_GPIO_PULL_NONE);
    if (rc == ARC_OK) {
        rc = arc_gpio_config(rx_pin, ARC_GPIO_INPUT, ARC_GPIO_PULL_UP);
    }
    if (rc != ARC_OK) {
        return rc;
    }
    arc_reg_write(DPORT_PERIP_CLK_EN, arc_reg_read(DPORT_PERIP_CLK_EN) | bit);     /* clock on */
    arc_reg_write(DPORT_PERIP_RST_EN, arc_reg_read(DPORT_PERIP_RST_EN) | bit);     /* reset pulse */
    arc_reg_write(DPORT_PERIP_RST_EN, arc_reg_read(DPORT_PERIP_RST_EN) & ~bit);

    arc_reg_write(UART_CLKDIV(port), div);
    arc_reg_write(UART_CONF0(port), CONF0_8N1 | CONF0_RXFIFO_RST | CONF0_TXFIFO_RST);
    arc_reg_write(UART_CONF0(port), CONF0_8N1);

    arc_reg_write(GPIO_FUNC_OUT_SEL(tx_pin), tx_signal(port));                     /* UART drives the TX pad */
    arc_reg_write(GPIO_FUNC_IN_SEL(rx_signal(port)), GPIO_IN_SEL_VIA_MATRIX | rx_pin);   /* RX pad feeds the UART */
    return ARC_OK;
}

arc_status_t arc_uart_port_write(uint32_t port, const uint8_t *data, size_t n)
{
    if (!port_ok(port) || (n > 0u && data == NULL)) {
        return ARC_E_INVAL;
    }
    for (size_t i = 0u; i < n; i++) {
        uint32_t guard = 0u;
        while (tx_count(port) >= TX_FIFO_LIMIT) {
            if (++guard > 200000u) {
                return ARC_E_TIMEOUT;                /* the FIFO is not draining: baud rate or clock problem */
            }
            arc_delay_us(10u);
        }
        arc_reg_write(UART_FIFO(port), data[i]);
    }
    return ARC_OK;
}

static size_t drain(uint32_t port, uint8_t *dst, size_t cap, size_t n)
{
    while (n < cap && rx_count(port) > 0u) {
        dst[n++] = (uint8_t)(arc_reg_read(UART_FIFO(port)) & 0xFFu);
    }
    return n;
}

int32_t arc_uart_port_read(uint32_t port, uint8_t *dst, size_t cap, uint32_t timeout_ms)
{
    if (!port_ok(port) || dst == NULL || cap == 0u) {
        return -1;
    }
    uint32_t deadline = arc_tick_count32() + arc_ms_to_ticks(timeout_ms);
    for (;;) {
        size_t n = drain(port, dst, cap, 0u);
        if (n > 0u) {                                /* a message has started: collect the whole burst */
            uint32_t idle = 0u;
            while (n < cap && idle < BURST_IDLE_US) {
                size_t before = n;
                n = drain(port, dst, cap, n);
                if (n != before) {
                    idle = 0u;
                } else {
                    arc_delay_us(100u);
                    idle += 100u;
                }
            }
            return (int32_t)n;
        }
        if (timeout_ms == 0u || (int32_t)(arc_tick_count32() - deadline) >= 0) {
            return 0;
        }
        arc_task_sleep_ticks(1u);
    }
}

void arc_uart_port_flush_rx(uint32_t port)
{
    uint8_t scratch[16];

    if (!port_ok(port)) {
        return;
    }
    while (rx_count(port) > 0u) {
        (void)drain(port, scratch, sizeof(scratch), 0u);
    }
}

void arc_uart_port_set_loopback(uint32_t port, bool on)
{
    if (port_ok(port)) {
        arc_reg_write(UART_CONF0(port), CONF0_8N1 | (on ? CONF0_LOOPBACK : 0u));
    }
}
