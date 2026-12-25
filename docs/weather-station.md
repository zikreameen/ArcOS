# Weather station (QAWFC) - a permanent part of Zikriyonium Arc

The station is not an add-on: it starts with the OS whenever sensing is allowed (see Z-Lock), runs under the watchdog,
keeps its configuration in the flash store, and obeys the lock state of the board.

## What it does
| Stage | Module | Notes |
|---|---|---|
| Sensors | `kernel/sensors` | BMP280/BME280, rain plate (DO + AO), soil, battery divider, ... found by *what they measure* |
| Calibration + quality check | `wx_engine.c` | additive offsets (`cal.t`, `cal.rh`, `cal.p`), range checks, failed sensors raise a sensor alert |
| Derived values | `wx_calc.c` | dew point, heat index (NWS), vapour pressure deficit, sea-level pressure from altitude |
| Trend | `wx_hist.c` | pressure sampled every 15 min, 3-hour change (provisional after 1 h, full after 2 h 45 min) |
| Forecast | `wx_forecast.c` | Zambretti barometric forecaster (32 forecasts), storm/rain flags |
| Advice | `wx_forecast.c` | irrigate / hold irrigation / frost protection / fungal risk / heat stress / rain soon |
| Alerts | `wx_alert.c` | rain, heavy rain, storm, frost, heat, fog, soil dry, soil wet, battery, sensor fault |
| Summaries | `wx_hist.c` | hourly records (last 24 h) and a daily summary |
| Indicators | `wx_ind.c` | LED and buzzer patterns, night and maintenance modes |

No floating point is used anywhere (the kernel does not save FPU state on task switches): all maths is integer fixed point,
tested against double precision (dew point within 0.004 C, heat index 0.001 C, sea-level pressure 0.007 hPa).

## Sensor channel names the station looks for
`temperature` (C), `humidity` (%RH), `pressure` (hPa, station level), `moisture` (soil %), `wetness` (rain plate AO, %),
`raining` (rain plate DO, 1 = wet), `battery` (%). Example `sensors.cfg` for the Rain Sensor v2 and a battery divider:
```
sensor rain_do type=gpio pin=27 active=low channel=raining period=1000
sensor rain_ao type=adc pin=36 dry=3200 wet=1200 channel=wetness period=2000
sensor battery type=adc pin=35 dry=2000 wet=3000 channel=battery period=60000
```
(`dry`/`wet` are the raw ADC readings at 0 % and 100 %.) No hardware yet? `type=simval channel=moisture value=20` simulates a channel.

## Identity
The station id **is the tower id** set by the administrator with a signed command (`tools/zarc_admin.py set-tower`), so it cannot
be changed without the admin key. Name, village and altitude are set with `WX SET` (`WX SET name Reoti Tower`).

## Console (UART0, 115200 baud, one line per command, replies start with `WX-OK` / `WX-ERR`)
```
WX STATUS                live values, derived values, forecast, advice, alerts
WX FORECAST | ALERTS | CFG | HIST
WX SET <key> <value>     name village altitude cal.t cal.rh cal.p frost.warn frost.severe heat.warn heat.severe
                         storm.warn storm.severe soil.dry soil.wet batt.low batt.crit rain.on rain.heavy fog.rh fog.spread
                         sample hist debounce clear remind led buzzer led.pin buzzer.pin
WX MODE normal|night|maintenance
WX TIME <unix seconds>   set the clock (there is no battery-backed clock yet; do this after every power-up until a time source exists)
WX TEST led|buzzer
WX FACTORY CONFIRM
```
Changes are refused (`WX-ERR locked`) while the board is locked or disabled by the administrator, and are saved to flash at once.

## Defaults
frost alert at 2 C (severe 0 C), heat index 41 C (severe 54 C), storm warning on a 3 hPa fall in 3 h (severe 6 hPa), soil dry below 25 %,
soil wet above 85 %, battery low 20 % (critical 10 %), rain at 10 % wetness (heavy 70 %). A state change needs 30 s (raise) or 60 s (clear)
to be confirmed, hysteresis prevents flapping, active warnings are repeated every 30 min.

## Honest limits
* The forecast needs pressure history: nothing for the first hour after power-up, "provisional" until about 3 hours.
  Zambretti is a classic 6-12 hour barometric method; it is a guide, not a numerical model. Wind direction (not fitted yet) refines it.
* Hourly/daily summaries are kept in RAM (last 24 h) and are lost at restart. Writing them to a flash log, and sending data/alerts to
  ZikriyonDB, need the flash log and the network stack (modem/Wi-Fi) that come next.
* Rain "intensity" comes from the plate's wetness, not from a tipping-bucket gauge: it tells wet/dry and how wet, not millimetres.
