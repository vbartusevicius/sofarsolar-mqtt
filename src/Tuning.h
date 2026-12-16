#ifndef SOFAR_TUNING_H
#define SOFAR_TUNING_H

// Scheduler intervals and control defaults. Dependency-free.

#define INTERVAL_POLL_STEP 1000     // 1 Modbus block + 1 control tick per run
#define INTERVAL_DISPLAY   1000
#define INTERVAL_MQTT_PUB  10000
#define INTERVAL_MQTT_RETRY 30000
#define MQTT_ECHO_PING_MS       60000UL  // this many missed broker echoes → force reconnect
#define MQTT_ECHO_MISS_TOLERANCE 3
#define SCREEN_DIM_MS      30000

#define BSAVE_MAX_POWER     20000    // W  (20 kW for HYD 20 KTL)
#define BSAVE_MIN_DELTA     100      // W  hysteresis: ignore smaller target changes
#define BSAVE_DELTA_MIN     20       // W
#define BSAVE_DELTA_MAX     2000     // W
#define BSAVE_IDLE_LAPSE_MS 600000UL // stop writes after 10 min at 0 W (night)
#define BSAVE_LAPSE_MIN_MS  60000UL  // 1 min
#define BSAVE_LAPSE_MAX_MS  3600000UL // 60 min
#define BSAVE_PROBE_RETRIES 3        // retries before falling back to loop mode
#define BSAVE_SOC_MIN_DEFAULT     60    // %  floor: start recharging at <= X% (0 = classic hold)
#define BSAVE_SOC_MAX_DEFAULT     85    // %  target: stop recharging at >= Y%
#define BSAVE_SOC_MIN_MAX         95    // %  max allowed socMin
#define BSAVE_SOC_HYST_MIN         5    // %  minimum hysteresis gap (socMax - socMin)
#define BSAVE_TOPUP_POWER_DEFAULT 2000  // W  grid+PV recharge power (0 = solar-only)
#define BATT_CAP_WH_DEFAULT 0        // Wh (0 = unset / ETA hidden; user sets kWh)
#define BATT_CAP_WH_MAX     200000   // Wh (200 kWh upper sanity bound)
#define BATT_ETA_MIN_W      50       // W  ignore tiny trickle noise in ETA
#define BATT_ETA_MAX_MIN    5999     // min (99h 59m display cap)
#define AUTO_LIMIT_MIN      100      // W
#define AUTO_LIMIT_DEFAULT  16384    // W  symmetric passive window for "auto"

// Keep-alive is derived from the inverter's own passive timeout (0x1184), not
// assumed: the factory default is 0 = disabled, and the shortest selectable
// value is 300 s. 0 here means "never re-send an unchanged command".
#define PASSIVE_KEEPALIVE_MS 0UL
#define KEEPALIVE_MIN_MS     5000UL
#define KEEPALIVE_MAX_MS     600000UL

#endif // SOFAR_TUNING_H
