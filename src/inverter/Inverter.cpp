#include "Inverter.h"
#include "Config.h"
#include "PassiveWriteCache.h"
#include "inverter/Derived.h"
#include "util/AppLog.h"
#include "util/Clamp.h"

namespace {

struct RegView {
    const uint8_t* buf;
    uint16_t       base;

    uint16_t u16(uint16_t reg) const {
        uint16_t off = (reg - base) * 2;
        return (uint16_t)((buf[off] << 8) | buf[off + 1]);
    }
    int16_t s16(uint16_t reg) const {
        return (int16_t)u16(reg);
    }
    uint32_t u32(uint16_t reg) const {
        uint16_t off = (reg - base) * 2;
        return ((uint32_t)buf[off] << 24) | ((uint32_t)buf[off + 1] << 16) |
               ((uint32_t)buf[off + 2] << 8) | buf[off + 3];
    }
};

void putBe32(uint8_t* dst, int32_t v) {
    uint32_t u = (uint32_t)v;
    dst[0] = (uint8_t)((u >> 24) & 0xFF);
    dst[1] = (uint8_t)((u >> 16) & 0xFF);
    dst[2] = (uint8_t)((u >>  8) & 0xFF);
    dst[3] = (uint8_t)( u        & 0xFF);
}

} // namespace

bool Inverter::readBlock(uint16_t start, uint8_t count,
                         uint8_t* buf, uint8_t cap, uint8_t& sz)
{
    return _mb.readHolding(MODBUS_SLAVE_ID, start, count, buf, cap, sz);
}

bool Inverter::readGridBlock() {
    uint8_t grid[REG_GRID_COUNT * 2], sz = 0;
    if (!readBlock(REG_GRID_START, REG_GRID_COUNT, grid, sz) || sz < sizeof(grid))
        return false;
    RegView r{grid, REG_GRID_START};
    _data.gridFreq      = r.u16(REG_GRID_FREQ)    / 100.0f;
    _data.inverterPower = r.s16(REG_INV_POWER)    * 10L;
    _data.gridPower     = r.s16(REG_GRID_POWER)   * 10L;
    _data.gridVoltage   = r.u16(REG_GRID_VOLTAGE) / 10.0f;
    _data.gridVoltageL2 = r.u16(REG_GRID_V_L2)    / 10.0f;
    _data.gridVoltageL3 = r.u16(REG_GRID_V_L3)    / 10.0f;
    _data.gridCurrentL1   = r.u16(REG_GRID_I_L1)    / 100.0f;
    _data.gridCurrentL2   = r.u16(REG_GRID_I_L2)    / 100.0f;
    _data.gridCurrentL3   = r.u16(REG_GRID_I_L3)    / 100.0f;
    _data.gridPowerL1     = r.s16(REG_GRID_P_L1)    * 10L;
    _data.gridPowerL2     = r.s16(REG_GRID_P_L2)    * 10L;
    _data.gridPowerL3     = r.s16(REG_GRID_P_L3)    * 10L;
    _data.phaseImbalanceW = computePhaseImbalanceW(_data.gridPowerL1, _data.gridPowerL2, _data.gridPowerL3);
    _data.voltageSpreadV  = computeVoltageSpreadV(_data.gridVoltage, _data.gridVoltageL2, _data.gridVoltageL3);
    _data.loadPower       = r.s16(REG_LOAD_POWER)   * 10L;
    _data.sampleSeq++;
    if (_data.sampleSeq == 0) _data.sampleSeq = 1;
    return true;
}

bool Inverter::readPvBlock() {
    uint8_t pv[REG_PV_COUNT * 2], sz = 0;
    if (!readBlock(REG_PV_START, REG_PV_COUNT, pv, sz) || sz < sizeof(pv))
        return false;
    RegView r{pv, REG_PV_START};
    _data.pv1Voltage = r.u16(REG_PV1_V) / 10.0f;
    _data.pv1Current = r.u16(REG_PV1_A) / 100.0f;
    _data.pv1Power   = r.u16(REG_PV1_W) * 10L;
    _data.pv2Voltage = r.u16(REG_PV2_V) / 10.0f;
    _data.pv2Current = r.u16(REG_PV2_A) / 100.0f;
    _data.pv2Power   = r.u16(REG_PV2_W) * 10L;
    // Sum MPPT1 + MPPT2 directly (10 W resolution) instead of a second round
    // trip to 0x05C4 (100 W resolution, unsupported on some G3 firmwares).
    _data.pvPower    = _data.pv1Power + _data.pv2Power;
    return true;
}

bool Inverter::readBattBlock() {
    uint8_t bat[REG_BATT_COUNT * 2], sz = 0;
    if (!readBlock(REG_BATT_START, REG_BATT_COUNT, bat, sz) || sz < sizeof(bat))
        return false;
    RegView r{bat, REG_BATT_START};
    _data.battVoltage  = r.u16(REG_BATT_V)     / 10.0f;
    _data.battCurrent  = r.s16(REG_BATT_A)     / 100.0f;
    _data.batteryPower = r.s16(REG_BATT_W)     * 10L;
    _data.battTemp     = r.s16(REG_BATT_TEMP);
    _data.batterySOC   = r.u16(REG_BATT_SOC);
    _data.battSOH      = r.u16(REG_BATT_SOH);
    _data.battCycles   = r.u16(REG_BATT_CYC);
    _data.batt2Voltage = r.u16(REG_BATT2_V)    / 10.0f;
    _data.batt2Current = r.s16(REG_BATT2_A)    / 100.0f;
    _data.batt2Power   = r.s16(REG_BATT2_W)    * 10L;
    _data.batt2Temp    = r.s16(REG_BATT2_TEMP);
    _data.batt2SOC     = r.u16(REG_BATT2_SOC);
    _data.batt2SOH     = r.u16(REG_BATT2_SOH);
    _data.batt2Cycles  = r.u16(REG_BATT2_CYC);
    return true;
}

bool Inverter::readSysBlock() {
    uint8_t sys[REG_SYS_EXT_COUNT * 2], sz = 0;
    bool hasExt = false;
    if (_sysExtSupported &&
        readBlock(REG_SYS_START, REG_SYS_EXT_COUNT, sys, sz) &&
        sz >= REG_SYS_EXT_COUNT * 2) {
        hasExt = true;
    } else {
        sz = 0;
        if (!readBlock(REG_SYS_START, REG_SYS_COUNT, sys, sz) ||
            sz < REG_SYS_COUNT * 2) {
            return false;
        }
        _sysExtSupported = false;
    }
    RegView r{sys, REG_SYS_START};
    _data.runState     = r.u16(REG_RUNSTATE);
    _data.inverterTemp = r.s16(REG_INV_TEMP);
    _data.heatsinkTemp = r.s16(REG_HS_TEMP);
    uint16_t faults[REG_FAULT_COUNT];
    for (uint8_t i = 0; i < REG_FAULT_COUNT; i++)
        faults[i] = r.u16((uint16_t)(REG_FAULT_START + i));
    _data.faultId = decodeActiveFaults(faults, REG_FAULT_COUNT, _data.faultCount);
    _data.pvInsulationKohm = hasExt ? r.u16(REG_INSULATION_K) : 0;
    return true;
}

bool Inverter::readBattTotBlock() {
    uint8_t bt[REG_BATTTOT_COUNT * 2], sz = 0;
    if (!readBlock(REG_BATTTOT_START, REG_BATTTOT_COUNT, bt, sz) || sz < sizeof(bt))
        return false;
    RegView r{bt, REG_BATTTOT_START};
    _data.battTotalPower = r.s16(REG_BATT_TOT_W)   * 100L;
    _data.battAvgSOC     = r.u16(REG_BATT_AVG_SOC);
    _data.battAvgSOH     = r.u16(REG_BATT_AVG_SOH);
    return true;
}

bool Inverter::readEnergyBlock() {
    uint8_t en[REG_ENERGY_COUNT * 2], sz = 0;
    if (!readBlock(REG_ENERGY_START, REG_ENERGY_COUNT, en, sz) || sz < sizeof(en))
        return false;
    RegView r{en, REG_ENERGY_START};
    _data.todayGeneration  = r.u32(REG_GEN_TODAY) / 100.0f;
    _data.totalGeneration  = r.u32(REG_GEN_TOTAL) / 10.0f;
    _data.todayConsumption = r.u32(REG_USE_TODAY) / 100.0f;
    _data.totalConsumption = r.u32(REG_USE_TOTAL) / 10.0f;
    _data.todayImport      = r.u32(REG_IMP_TODAY) / 100.0f;
    _data.totalImport      = r.u32(REG_IMP_TOTAL) / 10.0f;
    _data.todayExport      = r.u32(REG_EXP_TODAY) / 100.0f;
    _data.totalExport      = r.u32(REG_EXP_TOTAL) / 10.0f;
    _data.todayCharged     = r.u32(REG_CHG_TODAY) / 100.0f;
    _data.totalCharged     = r.u32(REG_CHG_TOTAL) / 10.0f;
    _data.todayDischarged  = r.u32(REG_DIS_TODAY) / 100.0f;
    _data.totalDischarged  = r.u32(REG_DIS_TOTAL) / 10.0f;
    inverterDeriveEnergy(_data);
    return true;
}

bool Inverter::readWorkModeBlock() {
    uint8_t wm[2], sz = 0;
    if (!readBlock(REG_WORKING_MODE, 1, wm, sz) || sz < 2) return false;
    RegView r{wm, REG_WORKING_MODE};
    _data.workingMode = r.u16(REG_WORKING_MODE);
    return true;
}

bool Inverter::track(InverterBlock b, bool ok) {
    if (ok) _data.blockOk |= b;
    else    _data.blockOk &= (uint8_t)~b;
    return ok;
}

// Cooperative 1-block-per-tick state machine: keeps each scheduler tick under
// ~60 ms instead of blocking the loop across 4-8 back-to-back Modbus frames.
bool Inverter::pollStep() {
    bool recovered = false;
    if (_error) {
        if (!track(BLOCK_WORKMODE, readWorkModeBlock())) {
            _data.valid = false;
            return false;
        }
        _error         = false;
        _cmdCacheValid = false;   // re-assert passive range after link drop / reboot
        _pollStep      = POLL_GRID;
        _slowCycle     = inverterSlowPollDue(true, _slowTick, SLOW_POLL_DIV);
        recovered      = true;
    }

    if (!recovered && _pollStep == POLL_GRID) {
        _slowCycle = inverterSlowPollDue(false, _slowTick, SLOW_POLL_DIV);
    }

    bool stepOk = true;
    switch (_pollStep) {
    case POLL_GRID:
        stepOk = track(BLOCK_GRID, readGridBlock());
        _data.valid = stepOk;
        if (!stepOk) { _error = true; return false; }
        break;
    case POLL_PV:
        track(BLOCK_PV, readPvBlock());
        break;
    case POLL_BATT:
        stepOk = track(BLOCK_BATT, readBattBlock());
        if (!stepOk) { _error = true; return false; }
        inverterDeriveFast(_data);   // grid, PV and battery are all in
        break;
    case POLL_SYS:
        track(BLOCK_SYS, readSysBlock());
        break;
    case POLL_BATTTOT:
        track(BLOCK_BATTTOT, readBattTotBlock());
        break;
    case POLL_ENERGY:
        track(BLOCK_ENERGY, readEnergyBlock());
        break;
    case POLL_WORKMODE:
        track(BLOCK_WORKMODE, readWorkModeBlock());
        break;
    }

    _pollStep = inverterNextPollStep(_pollStep, _slowCycle);
    return stepOk;
}

bool Inverter::readSerialNumber() {
    uint8_t buf[16];
    uint8_t sz;
    if (!readBlock(REG_SN_START, REG_SN_COUNT, buf, sz) || sz < 16) {
        appLog.add("INV", "SN read failed");
        return false;
    }
    for (int i = 0; i < 16; i++) _sn[i] = (char)buf[i];
    _sn[16] = '\0';
    for (int i = 15; i >= 0; i--) {   // trim trailing NULs/spaces
        if (_sn[i] == '\0' || _sn[i] == ' ') _sn[i] = '\0';
        else break;
    }
    return _sn[0] != '\0';
}

// Single choke point for REG_PASSIVE_CTRL writes; suppression policy is in
// passiveWriteDue + saverShouldSend (inverter NVM wear protection)
bool Inverter::sendPassiveCommand(int32_t power) {
    return sendPassiveRange(power, power);
}

void Inverter::setKeepaliveMs(uint32_t ms) {
    if (ms == 0) { _keepaliveMs = 0; return; }         // 0 = never re-send
    _keepaliveMs = clampVal<uint32_t>(ms, KEEPALIVE_MIN_MS, KEEPALIVE_MAX_MS);
}

// The passive timeout is a register, not an assumption. 0x1184 == 0 means the
// inverter never drops out of passive mode, so an unchanged command never
// needs re-sending; anything else gets re-sent at half the timeout.
bool Inverter::readPassiveTimeout() {
    uint8_t buf[2];
    uint8_t sz = 0;
    if (!readBlock(REG_PASSIVE_TIMEOUT, 1, buf, sz) || sz < 2) return false;
    _passiveTimeoutS = (uint16_t)((buf[0] << 8) | buf[1]);
    if (_passiveTimeoutS == 0xFFFF) _passiveTimeoutS = 0;   // uninitialised

    uint8_t act[2];
    sz = 0;
    if (readBlock(REG_PASSIVE_TMO_ACT, 1, act, sz) && sz >= 2) {
        _timeoutAction = (uint16_t)((act[0] << 8) | act[1]);
        if (_timeoutAction == 0xFFFF) _timeoutAction = 0;   // uninitialised
    }

    setKeepaliveMs(_passiveTimeoutS ? (uint32_t)_passiveTimeoutS * 500UL : 0);
    char lb[80];
    snprintf(lb, sizeof(lb), "passive timeout=%us action=%u keepalive=%lus",
             (unsigned)_passiveTimeoutS, (unsigned)_timeoutAction,
             (unsigned long)(_keepaliveMs / 1000));
    appLog.add("INV", lb);
    return true;
}

bool Inverter::readBatteryCapacity() {
    if (_battCapUnsupported) return false;

    // Only trust live BMS-aggregated capacity (0x066B, G3 V1.39+ / V12+).
    // Do NOT fall back to 0x104F (BatConfig_Capacity): its factory default is
    // 50 Ah even when unconfigured, which would fabricate wrong kWh/ETA on
    // older firmware. If 0x066B is rejected while the inverter is online, stop
    // probing so older firmware never gets hourly Modbus exception spam.
    uint8_t buf[2], sz = 0;
    if (!readBlock(REG_BATT_CAP_AH, 1, buf, sz) || sz < 2) {
        if (!_error) _battCapUnsupported = true;
        return false;
    }
    uint16_t cap = (uint16_t)((buf[0] << 8) | buf[1]);
    if (cap == 0 || cap == 0xFFFF) return false;

    sz = 0;
    if (readBlock(REG_BATT_PROTO, 1, buf, sz) && sz >= 2) {
        uint16_t p = (uint16_t)((buf[0] << 8) | buf[1]);
        if (p != 0xFFFF) _battProto = p;
    }

    _battCapAh = cap;
    char lb[64];
    snprintf(lb, sizeof(lb), "batt cap=%uAh proto=%u",
             (unsigned)_battCapAh, (unsigned)_battProto);
    appLog.add("INV", lb);
    return true;
}

bool Inverter::sendPassiveRange(int32_t minP, int32_t maxP) {
    unsigned long now = millis();
    if (!passiveWriteDue(_cmdCacheValid, _lastSentMin, _lastSentMax,
                         _lastSentAt, minP, maxP, now, _keepaliveMs)) {
        return true;   // unchanged and fresh enough — skip the write
    }

    uint8_t payload[12];
    putBe32(&payload[0], 0);
    putBe32(&payload[4], minP);
    putBe32(&payload[8], maxP);

    bool ok = _mb.writeMultiple(MODBUS_SLAVE_ID, REG_PASSIVE_CTRL, 6, payload, 12);
    if (ok) {
        _lastSentMin   = minP;
        _lastSentMax   = maxP;
        _lastSentAt    = now;
        _cmdCacheValid = true;
    } else {
        _cmdCacheValid = false;   // force retry on next reconcile/update tick
    }
    return ok;
}
