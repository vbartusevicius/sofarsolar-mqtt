#include "BatterySaver.h"
#include "Config.h"
#include "SaverAlgorithm.h"
#include "util/AppLog.h"
#include "util/Clamp.h"

void BatterySaver::setMinDelta(int32_t w) {
    _minDelta = clampVal<int32_t>(w, BSAVE_DELTA_MIN, BSAVE_DELTA_MAX);
}

void BatterySaver::setMaxPower(int32_t w) {
    _maxPower = clampVal<int32_t>(w, 0, BSAVE_MAX_POWER);
}

void BatterySaver::setIdleLapse(uint32_t ms) {
    _idleLapseMs = clampVal<uint32_t>(ms, BSAVE_LAPSE_MIN_MS, BSAVE_LAPSE_MAX_MS);
}

void BatterySaver::setSocRange(uint8_t minPct, uint8_t maxPct) {
    uint8_t prevMin = _socMin;
    _socMin = minPct;
    _socMax = maxPct;
    saverNormalizeSocRange(_socMin, _socMax);
    if (prevMin > 0 && _socMin == 0) {
        _socPhase = BSAVE_SOC_HOLD;
        resetSolarStrategy();
    }
}

void BatterySaver::setSocMin(uint8_t pct) {
    setSocRange(pct, _socMax);
}

void BatterySaver::setSocMax(uint8_t pct) {
    setSocRange(_socMin, pct);
}

void BatterySaver::setTopupPower(int32_t w) {
    int32_t next = clampVal<int32_t>(w, 0, BSAVE_MAX_POWER);
    if (next == 0 && _topupPower > 0 && _socPhase == BSAVE_SOC_RECHARGE) {
        resetSolarStrategy();
    }
    _topupPower     = next;
    _topupSymmetric = false;
}

const char* BatterySaver::socPhaseName() const {
    if (!_active) return "off";
    switch (_socPhase) {
    case BSAVE_SOC_HOLD:     return "hold";
    case BSAVE_SOC_RECHARGE: return "recharge";
    }
    return "off";
}

const char* BatterySaver::strategyName() const {
    if (!_active) return "off";
    if (_socPhase == BSAVE_SOC_RECHARGE && _topupPower > 0) return "topup";
    switch (_strategy) {
    case BSAVE_PROBING: return "probing";
    case BSAVE_NATIVE:  return "native";
    case BSAVE_LOOP:    return "loop";
    }
    return "off";
}

void BatterySaver::resetSolarStrategy() {
    _targetPower      = 0;
    _lastSentTarget   = -1;
    _lastSentAt       = 0;
    _zeroTiming       = false;
    _lastSampleSeq    = 0;
    _strategy         = BSAVE_PROBING;
    _probeFailures    = 0;
    _nativeFailStreak = 0;
}

void BatterySaver::enable() {
    _active         = true;
    _socPhase       = BSAVE_SOC_HOLD;
    _topupSymmetric = false;
    resetSolarStrategy();
}

void BatterySaver::disable() {
    _active      = false;
    _targetPower = 0;
    _socPhase    = BSAVE_SOC_HOLD;
}

void BatterySaver::enterLoopFallback(const char* reason) {
    _strategy       = BSAVE_LOOP;
    _targetPower    = 0;
    _lastSentTarget = -1;
    _lastSampleSeq  = 0;
    appLog.add("BSV", reason);
}

// Returns true when handled (stay in probing/native), false to fall through
// immediately into software-loop mode.
bool BatterySaver::stepProbing(const InverterData& d) {
    // An FC16 ACK from 0x1187 confirms the inverter accepted the 6-register
    // [Gdes=0, Blo=0, Bup=_maxPower] write. Retry up to 3 times before
    // concluding the inverter rejected the asymmetric window, so a single
    // RS485 turnaround timeout at boot does not force software-loop mode.
    if (_inv.sendPassiveRange(0, _maxPower)) {
        _strategy         = BSAVE_NATIVE;
        _targetPower      = _maxPower;
        _lastSampleSeq    = d.sampleSeq;
        _nativeFailStreak = 0;
        appLog.add("BSV", "native [0..max] window active");
        return true;
    }
    if (++_probeFailures < BSAVE_PROBE_RETRIES) return true;
    enterLoopFallback("native window write rejected 3x, using software loop");
    return false;
}

bool BatterySaver::stepNative(const InverterData& d) {
    // Re-asserts only if _maxPower changed in Web UI or keep-alive is due
    _inv.sendPassiveRange(0, _maxPower);
    _targetPower = _maxPower;
    int32_t  battW = saverEffectiveBattPower(d.batteryPower, d.hasBatt2() ? d.batt2Power : 0);
    uint16_t soc   = saverEffectiveBattSoc(d.batterySOC, d.hasBatt2() ? d.batt2SOC : 0);
    if (!saverNativeShouldFallback(d.gridPower, battW, soc,
                                   _maxPower, _minDelta, d.sampleSeq,
                                   _lastSampleSeq, _nativeFailStreak)) {
        return true;
    }
    char lb[64];
    snprintf(lb, sizeof(lb), "native fallback: grid=%ld batt=%ld soc=%u",
             (long)d.gridPower, (long)battW, (unsigned)soc);
    enterLoopFallback(lb);
    return false;
}

void BatterySaver::stepLoop(const InverterData& d) {
    unsigned long now = millis();

    _targetPower = saverIntegrateSample(_targetPower, d.gridPower, _maxPower,
                                        d.sampleSeq, _lastSampleSeq);

    uint32_t zeroStart = (uint32_t)_zeroStart;
    saverUpdateZeroTimer(_targetPower, (uint32_t)now, _zeroTiming, zeroStart);
    _zeroStart = zeroStart;

    if (!saverShouldSend(_targetPower, _lastSentTarget, now, _lastSentAt,
                         _zeroTiming, _zeroStart, _minDelta,
                         _inv.keepaliveMs(), _idleLapseMs)) {
        return;
    }

    if (_inv.sendPassiveCommand(_targetPower)) {
        _lastSentTarget = _targetPower;
        _lastSentAt     = now;
    }
}

void BatterySaver::stepTopup() {
    _targetPower = _topupPower;
    int32_t hi = _maxPower >= _topupPower ? _maxPower : _topupPower;
    if (!_topupSymmetric && hi != _topupPower) {
        if (_inv.sendPassiveRange(_topupPower, hi)) return;
        _topupSymmetric = true;
        appLog.add("BSV", "asymmetric topup rejected, using fixed charge");
    }
    _inv.sendPassiveCommand(_topupPower);
}

// Option A (preferred): write the native [Blo=0, Bup=_maxPower] window once so
// the inverter preserves the battery for EPS (never discharges to home) while
// absorbing solar surplus without periodic RS485 writes.
// If socMin > 0 and SOC drops on its own (self-discharge / after EPS outage) to
// <= socMin, top up from PV + grid at topupPower until SOC >= socMax, then
// resume EPS hold [0, _maxPower].
void BatterySaver::update() {
    if (!_active) return;

    const InverterData& d = _inv.data();
    if (!d.valid) return;

    if (_socMin > 0) {
        if ((d.blockOk & BLOCK_BATT) != 0) {
            uint16_t soc = saverEffectiveBattSoc(d.batterySOC, d.hasBatt2() ? d.batt2SOC : 0);
            SaverSocPhase next = saverStepSocPhase(_socPhase, true, soc, _socMin, _socMax);
            if (next != _socPhase) {
                char lb[72];
                if (next == BSAVE_SOC_RECHARGE) {
                    snprintf(lb, sizeof(lb), "SOC %u%% <= %u%% -> topup to %u%% (%ldW)",
                             (unsigned)soc, (unsigned)_socMin, (unsigned)_socMax,
                             (long)_topupPower);
                    _topupSymmetric = false;
                } else {
                    snprintf(lb, sizeof(lb), "SOC %u%% >= %u%% -> hold (EPS reserve)",
                             (unsigned)soc, (unsigned)_socMax);
                    if (_strategy == BSAVE_NATIVE) {
                        _nativeFailStreak = 0;
                        _lastSampleSeq    = d.sampleSeq;
                    } else if (_strategy == BSAVE_LOOP) {
                        _targetPower    = 0;
                        _lastSentTarget = -1;
                        _lastSampleSeq  = 0;
                    }
                }
                appLog.add("BSV", lb);
                _socPhase = next;
            }
        }
        if (_socPhase == BSAVE_SOC_RECHARGE && _topupPower > 0) {
            stepTopup();
            return;
        }
    } else {
        _socPhase = BSAVE_SOC_HOLD;
    }

    if (_strategy == BSAVE_PROBING && stepProbing(d)) return;
    if (_strategy == BSAVE_NATIVE  && stepNative(d))  return;
    stepLoop(d);
}
