#include "display/TouchInput.h"
#include "util/AppLog.h"

#define TS_POLL_MS 30

void TouchInput::begin() {
    _ts.begin();
    _ts.setRotation(1);
    _lastTouch = millis();
}

void TouchInput::startCalibration() {
    _calStep  = CAL_A;
    _calRetry = false;
    _cal.valid = false;
    // If the wizard was started by a long press, the finger is still down:
    // that press must not be mistaken for the first target tap.
    _calIgnorePress    = _gesture.downPrev;
    _gesture.calNotice = false;
    appLog.add("TCH", "calibration started");
}

uint8_t TouchInput::poll(bool screenOn) {
    unsigned long now = millis();
    if (now - _lastPollAt < TS_POLL_MS) return 0;
    _lastPollAt = now;

    bool rawContact = _ts.touched();
    if (calibrating()) {
        bool down = touchDebouncedDown(rawContact, _gesture.downPrev,
                                       (uint32_t)now, _gesture.lastContact);
        return calPoll(down, now);
    }

    bool hadNotice = _gesture.calNotice;
    TouchEvent gev = touchGestureStep(_gesture, rawContact, screenOn, (uint32_t)now);
    if (_gesture.downPrev) _lastTouch = now;

    uint8_t ev = (hadNotice && !_gesture.calNotice) ? TE_HINT : 0;
    switch (gev) {
    case TG_NONE:
        return ev;
    case TG_WAKE:
        _tapX = _tapY = -1;
        return TE_WAKE;
    case TG_PRESS: {
        _tapX = _tapY = -1;
        TS_Point p = _ts.getPoint();
        if (_cal.valid) {
            touchCalApply(_cal, p.x, p.y, _tapX, _tapY);
            snprintf(_dbg, sizeof(_dbg), "raw %d,%d -> %d,%d",
                     (int)p.x, (int)p.y, (int)_tapX, (int)_tapY);
        } else {
            snprintf(_dbg, sizeof(_dbg), "raw %d,%d (uncal)",
                     (int)p.x, (int)p.y);
        }
        appLog.add("TCH", _dbg);
        return ev;
    }
    case TG_LONG_HOLD:
        return ev | TE_LONG;
    case TG_CAL_NOTICE:
        return ev | TE_HINT;
    case TG_CAL_START:
        startCalibration();
        return ev | TE_CAL_START;
    case TG_SHORT_TAP:
        return ev | TE_TAP;
    }
    return ev;
}

// Averages the readings taken while the finger is down: a single sample is
// noisy, and the first few counts arrive while contact is still settling.
uint8_t TouchInput::calPoll(bool down, unsigned long now) {
    if (_calIgnorePress) {
        if (down) { _lastTouch = now; return 0; }
        _calIgnorePress   = false;
        _gesture.downPrev = false;
        return 0;
    }
    if (down) {
        _lastTouch = now;
        if (!_gesture.downPrev) {
            _gesture.downPrev   = true;
            _gesture.pressStart = (uint32_t)now;
            _calSumX = _calSumY = 0;
            _calCount = 0;
            return 0;
        }
        if ((uint32_t)now - _gesture.pressStart >= 60) { // let the contact settle first
            TS_Point p = _ts.getPoint();
            _calSumX += p.x;
            _calSumY += p.y;
            _calCount++;
        }
        return 0;
    }
    if (!_gesture.downPrev) return 0;
    _gesture.downPrev = false;
    if (_calCount < 2) return 0;                 // too brief to trust

    _calRaw[_calStep].x = (int16_t)(_calSumX / _calCount);
    _calRaw[_calStep].y = (int16_t)(_calSumY / _calCount);
    snprintf(_dbg, sizeof(_dbg), "cal %d raw %d,%d n=%d",
             _calStep + 1, (int)_calRaw[_calStep].x, (int)_calRaw[_calStep].y,
             (int)_calCount);
    appLog.add("TCH", _dbg);

    if (_calStep < CAL_C) { _calStep++; return TE_CAL_REDRAW; }

    TouchCal built;
    if (!touchCalBuild(_calRaw[0], _calRaw[1], _calRaw[2], built)) {
        appLog.add("TCH", "calibration rejected: no usable travel");
        _calStep  = CAL_A;
        _calRetry = true;
        return TE_CAL_REDRAW;
    }
    _cal     = built;
    _calStep = CAL_DONE;
    snprintf(_dbg, sizeof(_dbg), "cal ok swap=%u x %d..%d y %d..%d",
             (unsigned)(_cal.swap ? 1 : 0), (int)_cal.xLo, (int)_cal.xHi,
             (int)_cal.yLo, (int)_cal.yHi);
    appLog.add("TCH", _dbg);
    if (_calSaved) _calSaved(_cal);
    return TE_CAL_DONE;
}
