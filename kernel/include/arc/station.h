#ifndef ARC_STATION_H
#define ARC_STATION_H

#include <arc/wx.h>

/*
 * The weather station service: a permanent part of the OS (QAWFC). It reads the sensors by what
 * they measure (channels named temperature, humidity, pressure, moisture, wetness, raining,
 * battery), calibrates, derives, forecasts, raises alerts, drives the LED/buzzer and answers the
 * "WX ..." console commands. Configuration lives in the flash config store.
 */
arc_status_t arc_wx_init(void);                  /* load the configuration (after arc_config_init) */
arc_status_t arc_wx_start(void);                 /* start the station task and the indicator timer */
void arc_wx_handle_line(const char *line, char *reply, size_t cap);
const wx_engine_t *arc_wx_engine(void);

#endif /* ARC_STATION_H */
