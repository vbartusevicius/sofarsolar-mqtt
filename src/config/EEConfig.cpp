#include "config/EEConfig.h"
#include <EEPROM.h>

void EEConfig::begin() {
    EEPROM.begin(EE_SIZE);
}

void EEConfig::readEE(int off, int len, char* dst) {
    int i = 0;
    for (; i < len - 1; i++) {
        char c = (char)EEPROM.read(off + i);
        if (c == '\0' || c == (char)0xFF) break;   // NUL or erased flash
        dst[i] = c;
    }
    dst[i] = '\0';
}

bool EEConfig::writeEEByte(int off, uint8_t b) {
    if (EEPROM.read(off) == b) return false;
    EEPROM.write(off, b);
    return true;
}

// Writes only bytes that actually differ; returns true if anything changed.
bool EEConfig::writeEE(int off, int len, const char* v) {
    bool changed = false;
    int vlen = strlen(v);
    for (int i = 0; i < len; i++) {
        uint8_t b = i < vlen ? (uint8_t)v[i] : 0;
        changed |= writeEEByte(off + i, b);
    }
    return changed;
}

uint32_t EEConfig::readEEUint(int off, uint8_t bytes) {
    uint32_t v = 0;
    for (uint8_t i = 0; i < bytes; i++)
        v |= (uint32_t)EEPROM.read(off + i) << (8 * i);
    return v;
}

bool EEConfig::writeEEUint(int off, uint8_t bytes, uint32_t v) {
    bool changed = false;
    for (uint8_t i = 0; i < bytes; i++)
        changed |= writeEEByte(off + i, (uint8_t)(v >> (8 * i)));
    return changed;
}

bool EEConfig::load() {
    if ((char)EEPROM.read(EE_MAGIC) != '1') return false;
    readEE(EE_NAME, EE_NAME_LEN, _name);
    readEE(EE_HOST, EE_HOST_LEN, _host);
    readEE(EE_PORT, EE_PORT_LEN, _port);
    readEE(EE_USER, EE_USER_LEN, _user);
    readEE(EE_PASS, EE_PASS_LEN, _pass);
    // -1 = erased flash (field never written) → keep compiled default
    int32_t v;
    if ((v = readEE32(EE_BSAVE_DELTA))   != -1) _bsaveDelta  = v;
    if ((v = readEE32(EE_BSAVE_MAX))     != -1) _bsaveMax    = v;
    if ((v = readEE32(EE_IDLE_LAPSE_MS)) != -1) _idleLapseMs = v;
    if (EEPROM.read(EE_TOUCH_CAL) == 1) {         // 0xFF = never calibrated
        _touchCal.valid = true;
        _touchCal.swap  = EEPROM.read(EE_TOUCH_CAL + 1) != 0;
        _touchCal.xLo   = readEE16(EE_TOUCH_CAL + 2);
        _touchCal.xHi   = readEE16(EE_TOUCH_CAL + 4);
        _touchCal.yLo   = readEE16(EE_TOUCH_CAL + 6);
        _touchCal.yHi   = readEE16(EE_TOUCH_CAL + 8);
    }
    char m[EE_MODE_LEN];
    readEE(EE_MODE, EE_MODE_LEN, m);
    if (m[0] != '\0') setMode(m);
    if ((v = readEE32(EE_CHARGE_POWER)) != -1) _chargePower = v;
    if ((v = readEE32(EE_AUTO_LIMIT))   != -1) _autoLimit   = v;
    if ((v = readEE32(EE_SOC_MIN))      != -1) _socMin      = v;
    if ((v = readEE32(EE_SOC_MAX))      != -1) _socMax      = v;
    if ((v = readEE32(EE_TOPUP_POWER))  != -1) _topupPower  = v;
    if ((v = readEE32(EE_BATT_CAP_WH))  != -1) setBattCapWh(v < 0 ? 0 : (uint32_t)v);
    return true;
}

void EEConfig::save() {
    bool changed = false;
    changed |= writeEE(EE_MAGIC, 1, "1");
    changed |= writeEE(EE_NAME, EE_NAME_LEN, _name);
    changed |= writeEE(EE_HOST, EE_HOST_LEN, _host);
    changed |= writeEE(EE_PORT, EE_PORT_LEN, _port);
    changed |= writeEE(EE_USER, EE_USER_LEN, _user);
    changed |= writeEE(EE_PASS, EE_PASS_LEN, _pass);
    changed |= writeEEByte(EE_INVERTER_MODEL, 2);
    changed |= writeEEByte(EE_TFT_MODEL,      1);
    changed |= writeEE32(EE_BSAVE_DELTA,   _bsaveDelta);
    changed |= writeEE32(EE_BSAVE_MAX,     _bsaveMax);
    changed |= writeEE32(EE_IDLE_LAPSE_MS, _idleLapseMs);
    changed |= writeEEByte(EE_TOUCH_CAL,     _touchCal.valid ? 1 : 0);
    changed |= writeEEByte(EE_TOUCH_CAL + 1, _touchCal.swap  ? 1 : 0);
    changed |= writeEE16(EE_TOUCH_CAL + 2, _touchCal.xLo);
    changed |= writeEE16(EE_TOUCH_CAL + 4, _touchCal.xHi);
    changed |= writeEE16(EE_TOUCH_CAL + 6, _touchCal.yLo);
    changed |= writeEE16(EE_TOUCH_CAL + 8, _touchCal.yHi);
    changed |= writeEE(EE_MODE, EE_MODE_LEN, _mode);
    changed |= writeEE32(EE_CHARGE_POWER, _chargePower);
    changed |= writeEE32(EE_AUTO_LIMIT,   _autoLimit);
    changed |= writeEE32(EE_SOC_MIN,      _socMin);
    changed |= writeEE32(EE_SOC_MAX,      _socMax);
    changed |= writeEE32(EE_TOPUP_POWER,  _topupPower);
    changed |= writeEE32(EE_BATT_CAP_WH,  _battCapWh);
    if (changed) EEPROM.commit();   // commit rewrites a whole flash sector
}
