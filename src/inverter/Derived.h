#ifndef SOFAR_INVERTER_DERIVED_H
#define SOFAR_INVERTER_DERIVED_H

#include <stdint.h>
#include "Tuning.h"
#include "inverter/InverterData.h"

// Values computed from raw registers. Calculated once, here, and published,
// so the LCD, web UI and Home Assistant all show the same number.

// Inverter self-consumption + AC/DC conversion loss in Watts:
// DC input (pvPower - batteryPower) minus AC output (inverterPower), clamped >= 0.
inline int32_t inverterComputeSelfPower(int32_t pvPower, int32_t batteryPower,
                                        int32_t inverterPower)
{
    int32_t loss = pvPower - batteryPower - inverterPower;
    return loss > 0 ? loss : 0;
}

// Share of today's consumption that was not imported from the grid.
inline uint8_t selfSufficiencyPct(float todayUse, float todayImport) {
    if (todayUse <= 0.05f) return 100;
    float own = todayUse - todayImport;
    if (own <= 0) return 0;
    float pct = own * 100.0f / todayUse + 0.5f;
    return pct >= 100.0f ? 100 : (uint8_t)pct;
}

inline const char* runStateName(uint16_t s) {
    static const char* const names[] = {
        "Waiting", "Detection", "Grid-Connected", "EPS Off-Grid",
        "Recoverable Fault", "Permanent Fault", "Upgrading", "Self-Charging",
    };
    return s < sizeof(names) / sizeof(names[0]) ? names[s] : "Unknown";
}

inline const char* workingModeName(uint16_t m) {
    static const char* const names[] = {
        "Self Use", "Time of Use", "Timing", "Passive",
        "Peak Shaving", "Off-Grid", "Generator", "Export Priority",
    };
    return m < sizeof(names) / sizeof(names[0]) ? names[m] : "Unknown";
}

// Called once all three fast blocks are in for this cycle, so self power is
// never computed from one fresh and two stale readings of a failed block.
inline void inverterDeriveFast(InverterData& d) {
    if (!d.fresh()) return;
    d.inverterSelfPower = inverterComputeSelfPower(d.pvPower, d.batteryPower,
                                                   d.inverterPower);
}

inline void inverterDeriveEnergy(InverterData& d) {
    d.selfSufficiency = selfSufficiencyPct(d.todayConsumption, d.todayImport);
}

struct BatteryEta {
    int32_t minutes   = -1;   // -1 = unavailable (idle / unset capacity / at target)
    uint8_t targetSoc = 0;    // % goal being timed (socMax/100 chg, socMin/0 dis)
    bool    charging  = false;
};

// Linear time-to-target/floor estimate from current SOC, net battery power, and
// user-configured usable capacity (Wh). Computed once here and published.
inline BatteryEta computeBatteryEta(uint16_t soc, int32_t battPowerW,
                                    uint32_t capacityWh, bool saverActive,
                                    uint8_t socMin, uint8_t socMax)
{
    BatteryEta out;
    if (capacityWh == 0) return out;
    uint16_t cur = soc > 100 ? 100 : soc;
    if (battPowerW >= BATT_ETA_MIN_W) {
        uint8_t target = (saverActive && socMin > 0 && cur < socMax) ? socMax : 100;
        out.targetSoc = target;
        out.charging  = true;
        if (cur >= target) return out;
        uint64_t whLeft = ((uint64_t)(target - cur) * capacityWh) / 100ULL;
        uint64_t mins   = (whLeft * 60ULL + (uint64_t)(battPowerW / 2)) / (uint64_t)battPowerW;
        if (mins < 1) mins = 1;
        if (mins > BATT_ETA_MAX_MIN) mins = BATT_ETA_MAX_MIN;
        out.minutes = (int32_t)mins;
        return out;
    }
    if (battPowerW <= -BATT_ETA_MIN_W) {
        int32_t disW  = -battPowerW;
        uint8_t floor = (saverActive && socMin > 0 && cur > socMin) ? socMin : 0;
        out.targetSoc = floor;
        out.charging  = false;
        if (cur <= floor) return out;
        uint64_t whLeft = ((uint64_t)(cur - floor) * capacityWh) / 100ULL;
        uint64_t mins   = (whLeft * 60ULL + (uint64_t)(disW / 2)) / (uint64_t)disW;
        if (mins < 1) mins = 1;
        if (mins > BATT_ETA_MAX_MIN) mins = BATT_ETA_MAX_MIN;
        out.minutes = (int32_t)mins;
        return out;
    }
    return out;
}

#endif // SOFAR_INVERTER_DERIVED_H
