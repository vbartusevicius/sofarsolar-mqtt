#ifndef SOFAR_INVERTER_DERIVED_H
#define SOFAR_INVERTER_DERIVED_H

#include <stdint.h>
#include "Tuning.h"
#include "inverter/InverterData.h"
#include "inverter/Registers.h"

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

// Live DC/AC power-stage conversion efficiency (%).
// Returns 0 when total input power < 300 W (idle / low-load noise floor).
inline float computeConversionEfficiencyPct(int32_t pvPower, int32_t batteryPower,
                                            int32_t inverterPower)
{
    int32_t totalIn  = (pvPower > 0 ? pvPower : 0)
                     + (batteryPower < 0 ? -batteryPower : 0)
                     + (inverterPower < 0 ? -inverterPower : 0);
    int32_t totalOut = (batteryPower > 0 ? batteryPower : 0)
                     + (inverterPower > 0 ? inverterPower : 0);
    if (totalIn < 300 || totalOut <= 0) return 0.0f;
    float eff = (float)totalOut * 100.0f / (float)totalIn;
    return eff > 100.0f ? 100.0f : eff;
}

inline int32_t computePhaseImbalanceW(int32_t l1, int32_t l2, int32_t l3) {
    int32_t lo = l1 < l2 ? l1 : l2;
    if (l3 < lo) lo = l3;
    int32_t hi = l1 > l2 ? l1 : l2;
    if (l3 > hi) hi = l3;
    return hi - lo;
}

inline float computeVoltageSpreadV(float v1, float v2, float v3) {
    if (v1 < 10.0f || v2 < 10.0f || v3 < 10.0f) return 0.0f;
    float lo = v1 < v2 ? v1 : v2;
    if (v3 < lo) lo = v3;
    float hi = v1 > v2 ? v1 : v2;
    if (v3 > hi) hi = v3;
    return hi - lo;
}

// Scans Sofar fault bitfields (0x0405..0x0410 -> ID001..ID192).
// Returns the lowest active fault ID (0 if healthy) and total set bits in count.
inline uint16_t decodeActiveFaults(const uint16_t* regs, size_t n, uint8_t& count) {
    uint16_t first = 0;
    uint8_t  total = 0;
    for (size_t i = 0; i < n; i++) {
        uint16_t w = regs[i];
        if (w == 0) continue;
        for (uint8_t b = 0; b < 16; b++) {
            if (w & (uint16_t)(1u << b)) {
                if (first == 0) first = (uint16_t)(i * 16 + b + 1);
                if (total < 255) total++;
            }
        }
    }
    count = total;
    return first;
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
    int32_t effBattW    = d.batteryPower + (d.hasBatt2() ? d.batt2Power : 0);
    d.inverterSelfPower = inverterComputeSelfPower(d.pvPower, effBattW, d.inverterPower);
    d.convEffPct        = computeConversionEfficiencyPct(d.pvPower, effBattW, d.inverterPower);
}

inline void inverterDeriveEnergy(InverterData& d) {
    d.selfSufficiency = selfSufficiencyPct(d.todayConsumption, d.todayImport);
}

struct BatteryEta {
    int32_t minutes   = -1;   // -1 = unavailable (idle / unset capacity / at target)
    uint8_t targetSoc = 0;    // % goal being timed (socMax/100 chg, socMin/0 dis)
    bool    charging  = false;
};

// Resolves usable battery energy (Wh) for ETA calculations:
//   1. Explicit user setting (manualCapWh > 0) always wins.
//   2. Otherwise auto-derive from inverter Ah register (0x066B on G3 V1.39+ / V12+):
//      - Sofar BTS 5K (protocol 11): BDU boosts to ~400 V while Ah is rated at 51.2 V/module.
//      - Series HV packs (e.g. Pylontech Force H2, Amass): Ah * pack voltage.
//      Scaled by SOH when valid (50..100%).
inline uint32_t resolveBatteryCapWh(uint32_t manualCapWh, uint16_t invCapAh,
                                    uint16_t invProto, float battVoltageV,
                                    uint16_t battSoh)
{
    if (manualCapWh > 0) return manualCapWh > BATT_CAP_WH_MAX ? BATT_CAP_WH_MAX : manualCapWh;
    if (invCapAh == 0 || invCapAh >= 10000) return 0;

    float nomV = (invProto == BATT_PROTO_BTS5K) ? 51.2f : battVoltageV;
    if (nomV < 40.0f) return 0;

    float wh = (float)invCapAh * nomV;
    if (battSoh >= 50 && battSoh <= 100) wh *= (float)battSoh / 100.0f;
    if (wh < 100.0f) return 0;
    if (wh > (float)BATT_CAP_WH_MAX) return BATT_CAP_WH_MAX;
    return (uint32_t)(wh + 0.5f);
}

// Linear time-to-target/empty estimate from current SOC, net battery power, and
// usable capacity (Wh). Computed once here and published.
// During a Battery Saver top-up recharge, charging ETA targets socMax; during
// normal solar/manual charging it targets 100%, and discharging targets 0%.
inline BatteryEta computeBatteryEta(uint16_t soc, int32_t battPowerW,
                                    uint32_t capacityWh, bool socRecharging,
                                    uint8_t socMax)
{
    BatteryEta out;
    if (capacityWh == 0) return out;
    uint16_t cur = soc > 100 ? 100 : soc;
    if (battPowerW >= BATT_ETA_MIN_W) {
        uint8_t target = (socRecharging && socMax > 0 && cur < socMax) ? socMax : 100;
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
        int32_t disW = -battPowerW;
        out.targetSoc = 0;
        out.charging  = false;
        if (cur == 0) return out;
        uint64_t whLeft = ((uint64_t)cur * capacityWh) / 100ULL;
        uint64_t mins   = (whLeft * 60ULL + (uint64_t)(disW / 2)) / (uint64_t)disW;
        if (mins < 1) mins = 1;
        if (mins > BATT_ETA_MAX_MIN) mins = BATT_ETA_MAX_MIN;
        out.minutes = (int32_t)mins;
        return out;
    }
    return out;
}

struct EpsBackup {
    int32_t minutes   = -1;   // -1 = unavailable (unset capacity or load < 50 W)
    float   usableKwh = 0.0f; // usable reserve above EPS floor (kWh)
};

// Estimated EPS off-grid backup duration at current home load, reserving a
// 10% bottom safety floor so runtime never overpromises 100% -> 0%.
inline EpsBackup computeEpsBackup(uint16_t soc, int32_t loadPowerW,
                                  uint32_t capacityWh, uint8_t floorPct = 10)
{
    EpsBackup out;
    if (capacityWh == 0) return out;
    uint16_t cur   = soc > 100 ? 100 : soc;
    uint16_t avail = cur > floorPct ? (uint16_t)(cur - floorPct) : 0;
    uint64_t wh    = ((uint64_t)avail * capacityWh) / 100ULL;
    out.usableKwh  = (float)wh / 1000.0f;
    if (loadPowerW < BATT_ETA_MIN_W) return out;
    if (wh == 0) { out.minutes = 0; return out; }
    uint64_t mins = (wh * 60ULL + (uint64_t)(loadPowerW / 2)) / (uint64_t)loadPowerW;
    if (mins < 1) mins = 1;
    if (mins > BATT_ETA_MAX_MIN) mins = BATT_ETA_MAX_MIN;
    out.minutes = (int32_t)mins;
    return out;
}

#endif // SOFAR_INVERTER_DERIVED_H
