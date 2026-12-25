#include "kinit.h"
#include <arc/arch/cpu.h>
#include <arc/heap.h>
#include <arc/irq.h>
#include <arc/kernel.h>
#include <arc/klog.h>
#include <arc/panic.h>
#include <arc/task.h>
#include <arc/soc/soc.h>
#include <arc/time.h>
#include <arc/lib/string.h>
#include <arc/adc.h>
#include <arc/config.h>
#include <arc/security.h>
#include <arc/station.h>
#include <arc/uart_port.h>
#include <arc/sensor.h>
#include <arc/timer.h>
#include <arc/wdt.h>
#include <arc/zarc.h>
#include "board.h"
/* Sensor configuration embedded from the board's sensors.cfg at build time. */
extern const char arc_sensors_cfg_text[];

/* Heap bounds from the linker script. */
extern uint8_t _arc_heap_start[];
extern uint8_t _arc_heap_end[];
#ifndef ARC_TICK_HZ
#define ARC_TICK_HZ 100u
#endif
/* Hardware watchdog timeout in ms (0 = off). The supervisor feeds it every 100 ms while healthy. */
#ifndef ARC_HW_WDT_MS
#define ARC_HW_WDT_MS 3000u
#endif
/* Debug aid: hang the system with interrupts off after N seconds to watch the watchdog reset it. */
#ifndef ARC_DEMO_HANG_AFTER_S
#define ARC_DEMO_HANG_AFTER_S 0u
#endif
/* Seconds between uptime heartbeat lines. */
#ifndef ARC_HEARTBEAT_SECONDS
#define ARC_HEARTBEAT_SECONDS 1u
#endif
/*
 * Kernel entry, reached from the boot stage only after the image signature and
 * payload hash were verified.
 */
void arc_kernel_entry(void)
{
    arc_soc_early_init();
    arc_board_early_init();
    arc_soc_clock_init();               /* measures the CPU clock; interrupts are still off */
    arc_kernel_print_banner();
    arc_kernel_print_platform();
    if (arc_heap_init(_arc_heap_start, (size_t)(_arc_heap_end - _arc_heap_start)) != ARC_OK) {
        arc_panic("heap init failed");
    }
    {
        arc_heap_stats_t hs;
        arc_heap_get_stats(&hs);
        ARC_LOGI("kernel", "heap     : %u bytes at %p", (unsigned)hs.arena_bytes, (void *)_arc_heap_start);
    }
    arc_irq_init();
    if (arc_tick_init(ARC_TICK_HZ) != ARC_OK) {
        arc_panic("system tick init failed");
    }
    if (arc_sched_init() != ARC_OK) {
        arc_panic("scheduler init failed");
    }
    if (arc_timer_service_start() != ARC_OK) {
        arc_panic("timer service start failed");
    }
    if (arc_wdt_init(ARC_HW_WDT_MS) != ARC_OK) {
        arc_panic("watchdog init failed");
    }
    arc_arch_irq_enable_all();
    ARC_LOGI("kernel", "tick     : %u Hz, cpu %u MHz (%s, raw %u kHz)", (unsigned)arc_tick_hz(),
             (unsigned)(arc_soc_cpu_freq_hz() / 1000000u), arc_soc_cpu_freq_source(),
             (unsigned)(arc_soc_cpu_freq_raw_hz() / 1000u));
    arc_config_init();
    (void)arc_security_init();
    (void)arc_wx_init();                             /* weather station configuration */                       /* Z-Lock: admin lock state, from the config store */

#ifdef ARC_HW_UART_TEST                            /* build with -DARC_HW_UART_TEST=1: no wiring needed */
    {
        static const uint8_t msg[] = "ZARC-UART-LOOPBACK";
        uint8_t back[32] = { 0 };
        arc_status_t urc = arc_uart_port_open(2u, 17u, 16u, 115200u);
        int32_t got = -1;
        if (urc == ARC_OK) {
            arc_uart_port_set_loopback(2u, true);
            arc_uart_port_flush_rx(2u);
            urc = arc_uart_port_write(2u, msg, sizeof(msg) - 1u);
            got = arc_uart_port_read(2u, back, sizeof(back), 200u);
        }
        bool ok = (urc == ARC_OK) && got == (int32_t)(sizeof(msg) - 1u) && memcmp(back, msg, sizeof(msg) - 1u) == 0;
        ARC_LOGI("uart", "loopback %s (%d bytes)", ok ? "PASS" : "FAIL", (int)got);
    }
#endif

    if (!arc_security_allows(ARC_CAP_SENSORS)) {
        ARC_LOGW("kernel", "sensors  : disabled by administrator (board is %s)",
                 arc_lock_state_name(arc_security_state()));
    } else {
        int ns = arc_sensors_init(arc_sensors_cfg_text);
 ARC_LOGI("kernel", "sensors  : %d configured", (ns > 0) ? ns : 0);
        if (arc_sensors_start() != ARC_OK) {
            arc_panic("sensor task start failed");
        }
        (void)arc_wx_start();                        /* the weather station runs whenever sensing is allowed */
    }

    (void)arc_security_start();
    if (arc_security_allows(ARC_CAP_APPS)) {
        arc_zarc_boot();
    } else {
        ARC_LOGW("zarc", "apps disabled by administrator (board is %s)",
                 arc_lock_state_name(arc_security_state()));
    }                      /* admin console: accepts ZLK commands on the console UART */

#if defined(ARC_BOOT_SELFTEST) && ARC_BOOT_SELFTEST
    arc_kernel_selftest();
#endif
    arc_kernel_main();
}
void arc_kernel_main(void)
{
    uint32_t seconds = 0u;
    ARC_LOGI("kernel", "Zikriyonium Arc kernel online (preemptive scheduler, %u priorities)",
             (unsigned)ARC_PRIO_LEVELS);
    ARC_LOGI("kernel", "idle");
    for (;;) {
        arc_task_sleep_ms(1000u * ARC_HEARTBEAT_SECONDS);
        seconds += ARC_HEARTBEAT_SECONDS;
#if ARC_DEMO_HANG_AFTER_S != 0u
        if (seconds >= ARC_DEMO_HANG_AFTER_S) {
            ARC_LOGW("kernel", "demo: hanging with interrupts off, watchdog should reset the chip");
            (void)arc_arch_irq_save();
            for (;;) {
            }
        }
#endif
#ifdef ARC_ADC_PROBE_PIN
        {                                           /* wiring check: build with -DARC_ADC_PROBE_PIN=36 */
            uint32_t raw = 0u;
            arc_status_t arc = arc_adc_read_raw(ARC_ADC_PROBE_PIN, &raw);
            if (arc == ARC_OK) {
                ARC_LOGI("adc", "probe GPIO%u raw=%u", (unsigned)ARC_ADC_PROBE_PIN, (unsigned)raw);
            } else {
                ARC_LOGW("adc", "probe GPIO%u failed (error %d)", (unsigned)ARC_ADC_PROBE_PIN, (int)arc);
            }
        }
#endif
        ARC_LOGI("kernel", "uptime %u s (ticks %u, missed %u, switches %u, spurious irq %u)",
                 (unsigned)seconds, (unsigned)arc_tick_count(), (unsigned)arc_tick_missed(),
                 (unsigned)arc_sched_switch_count(), (unsigned)arc_irq_spurious_count());
    }
}
