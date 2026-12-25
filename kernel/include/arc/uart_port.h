#ifndef ARC_UART_PORT_H
#define ARC_UART_PORT_H

#include <arc/types.h>

/*
 * Additional UARTs (the console UART0 is separate). Pins are routed through the GPIO matrix, so
 * any free pins work. Polling driver: reads drain the 128-byte hardware FIFO, so keep baud rates
 * to 115200 or below and read often (the AT engine does).
 * ESP32: ports 1 and 2.
 */
arc_status_t arc_uart_port_open(uint32_t port, uint32_t tx_pin, uint32_t rx_pin, uint32_t baud);
arc_status_t arc_uart_port_write(uint32_t port, const uint8_t *data, size_t n);
/* Returns bytes read (0 on timeout), or < 0 on error. After the first byte it keeps collecting a short burst. */
int32_t arc_uart_port_read(uint32_t port, uint8_t *dst, size_t cap, uint32_t timeout_ms);
void arc_uart_port_flush_rx(uint32_t port);
void arc_uart_port_set_loopback(uint32_t port, bool on);     /* TX wired to RX inside the chip (self-test) */

#endif /* ARC_UART_PORT_H */
