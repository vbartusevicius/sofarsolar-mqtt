#ifndef SOFAR_EECONFIG_H
#define SOFAR_EECONFIG_H

#include <Arduino.h>
#include "Config.h"
#include "display/TouchCal.h"

class EEConfig {
public:
    void begin();
    bool load();
    void save();

    // Setters truncate to the persisted field length; nothing outside this
    // class writes into the buffers directly.
    void setName(const char* v)     { copyField(_name, sizeof(_name), v); }
    void setMqttHost(const char* v) { copyField(_host, sizeof(_host), v); }
    void setMqttPort(const char* v) { copyField(_port, sizeof(_port), v); }
    void setMqttUser(const char* v) { copyField(_user, sizeof(_user), v); }
    void setMqttPass(const char* v) { copyField(_pass, sizeof(_pass), v); }

    const char* name()     const { return _name; }
    const char* mqttHost() const { return _host; }
    const char* mqttPort() const { return _port; }
    const char* mqttUser() const { return _user; }
    const char* mqttPass() const { return _pass; }

    int32_t  bsaveDelta()    const { return _bsaveDelta; }
    int32_t  bsaveMaxPower() const { return _bsaveMax; }
    uint32_t idleLapseMs()   const { return (uint32_t)_idleLapseMs; }
    uint8_t  bsaveSocMin()   const { return (uint8_t)_socMin; }
    uint8_t  bsaveSocMax()   const { return (uint8_t)_socMax; }
    int32_t  bsaveTopupW()   const { return _topupPower; }
    uint32_t battCapWh()     const { return (uint32_t)_battCapWh; }
    void setBsaveDelta(int32_t w)    { _bsaveDelta  = w; }
    void setBsaveMaxPower(int32_t w) { _bsaveMax    = w; }
    void setIdleLapseMs(uint32_t ms) { _idleLapseMs = (int32_t)ms; }
    void setBsaveSocMin(uint8_t pct) { _socMin      = pct; }
    void setBsaveSocMax(uint8_t pct) { _socMax      = pct; }
    void setBsaveTopupW(int32_t w)   { _topupPower  = w; }
    void setBattCapWh(uint32_t wh)   { _battCapWh   = (int32_t)(wh > BATT_CAP_WH_MAX ? BATT_CAP_WH_MAX : wh); }

    // Control state, so a reboot (ours, yours, or the supervisor's) resumes
    // the mode that was running rather than silently falling back to auto.
    const char* mode() const           { return _mode; }
    int32_t  chargePower() const       { return _chargePower; }
    int32_t  autoLimit() const         { return _autoLimit; }
    void setMode(const char* m)        { copyField(_mode, sizeof(_mode), m); }
    void setChargePower(int32_t w)     { _chargePower = w; }
    void setAutoLimit(int32_t w)       { _autoLimit = w; }

    const TouchCal& touchCal() const     { return _touchCal; }
    void setTouchCal(const TouchCal& c)  { _touchCal = c; }

private:
    char _name[EE_NAME_LEN] = "Sofar";
    char _host[EE_HOST_LEN] = "";
    char _port[EE_PORT_LEN] = "1883";
    char _user[EE_USER_LEN] = "";
    char _pass[EE_PASS_LEN] = "";

    int32_t _bsaveDelta  = BSAVE_MIN_DELTA;
    int32_t _bsaveMax    = BSAVE_MAX_POWER;
    int32_t _idleLapseMs = BSAVE_IDLE_LAPSE_MS;
    int32_t _socMin      = BSAVE_SOC_MIN_DEFAULT;
    int32_t _socMax      = BSAVE_SOC_MAX_DEFAULT;
    int32_t _topupPower  = BSAVE_TOPUP_POWER_DEFAULT;
    int32_t _battCapWh   = BATT_CAP_WH_DEFAULT;

    TouchCal _touchCal;   // invalid until the on-screen wizard has run

    char    _mode[EE_MODE_LEN] = "auto";
    int32_t _chargePower       = 0;
    int32_t _autoLimit         = AUTO_LIMIT_DEFAULT;

    static void copyField(char* dst, size_t cap, const char* src) {
        strncpy(dst, src ? src : "", cap - 1);
        dst[cap - 1] = '\0';
    }
    static void    readEE(int off, int len, char* dst);
    static bool    writeEEByte(int off, uint8_t b);
    static bool    writeEE(int off, int len, const char* v);
    static uint32_t readEEUint(int off, uint8_t bytes);
    static bool     writeEEUint(int off, uint8_t bytes, uint32_t v);
    static int16_t readEE16(int off)            { return (int16_t)readEEUint(off, 2); }
    static bool    writeEE16(int off, int16_t v){ return writeEEUint(off, 2, (uint16_t)v); }
    static int32_t readEE32(int off)            { return (int32_t)readEEUint(off, 4); }
    static bool    writeEE32(int off, int32_t v){ return writeEEUint(off, 4, (uint32_t)v); }
};

#endif // SOFAR_EECONFIG_H
