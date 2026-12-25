/*
 * LED and buzzer patterns, one step = 100 ms. The LED always tells the highest alert level; the
 * buzzer is for warnings and severe alerts only, never in maintenance mode, and in night mode only
 * for severe alerts. Night mode also switches the idle heartbeat off.
 */
#include <arc/wx.h>

wx_outputs_t wx_indicator(uint32_t step, wx_level_t level, wx_mode_t mode, bool buzzer_allowed)
{
    wx_outputs_t o = { false, false };

    if (mode == WX_MODE_MAINTENANCE) {                       /* double blink every 2 s: "being serviced" */
        uint32_t s = step % 20u;
        o.led = (s == 0u || s == 2u);
        return o;
    }
    switch (level) {
    case WX_LVL_NONE:
        o.led = (mode == WX_MODE_NORMAL) && (step % 50u == 0u);            /* heartbeat every 5 s */
        break;
    case WX_LVL_INFO:
        o.led = (step % 20u) < 1u;
        break;
    case WX_LVL_WARNING:
        o.led = (step % 5u) < 2u;                                           /* 2 Hz */
        o.buzzer = buzzer_allowed && mode == WX_MODE_NORMAL && (step % 100u) == 0u;
        break;
    default:                                                                /* severe */
        o.led = (step % 2u) == 0u;                                          /* 5 Hz */
        {
            uint32_t s = step % 50u;
            o.buzzer = buzzer_allowed && (s == 0u || s == 2u || s == 4u);   /* three beeps every 5 s */
        }
        break;
    }
    return o;
}
