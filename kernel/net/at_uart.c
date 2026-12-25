/* Glue: the AT engine over one of the extra UARTs. */
#include <arc/at.h>
#include <arc/task.h>
#include <arc/uart_port.h>

static arc_status_t io_write(void *ctx, const uint8_t *d, size_t n)
{
    return arc_uart_port_write((uint32_t)(uintptr_t)ctx, d, n);
}

static int32_t io_read(void *ctx, uint8_t *dst, size_t cap, uint32_t timeout_ms)
{
    return arc_uart_port_read((uint32_t)(uintptr_t)ctx, dst, cap, timeout_ms);
}

static void io_sleep(void *ctx, uint32_t ms)
{
    (void)ctx;
    arc_task_sleep_ms(ms);
}

arc_status_t arc_at_io_uart(arc_at_io_t *io, uint32_t port)
{
    if (io == NULL || (port != 1u && port != 2u)) {
        return ARC_E_INVAL;
    }
    io->write = io_write;
    io->read = io_read;
    io->sleep_ms = io_sleep;
    io->ctx = (void *)(uintptr_t)port;
    return ARC_OK;
}
