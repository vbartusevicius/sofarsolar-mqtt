#include "web/SofarWebServer.h"
#include <ArduinoJson.h>
#include <Updater.h>
#include <WiFiUdp.h>
#include "Config.h"
#include "config/EEConfig.h"
#include "inverter/Derived.h"
#include "inverter/Inverter.h"
#include "control/BatterySaver.h"
#include "network/MqttManager.h"
#include "control/Command.h"
#include "control/ModeController.h"
#include "display/Display.h"
#include "telemetry/LinkStatusNow.h"
#include "telemetry/StateJson.h"
#include "WebPage.gz.h"   // generated into the build dir by tools/embed_web.py
#include "util/AppLog.h"
#include "util/ChunkedWriter.h"
#include "Version.h"

SofarWebServer::SofarWebServer(EEConfig& cfg, Inverter& inv,
                               BatterySaver& bs, MqttManager& mqtt,
                               ModeController& ctrl, Display& disp)
    : _server(80), _cfg(cfg), _inv(inv), _bs(bs), _mqtt(mqtt), _ctrl(ctrl),
      _disp(disp)
{}

void SofarWebServer::sendJson(const JsonDocument& doc) {
    _server.setContentLength(measureJson(doc));
    _server.send(200, "application/json", "");
    ChunkedWriter<WiFiClient, 256> out(_server.client());
    serializeJson(doc, out);
    out.finish();
}

void SofarWebServer::begin() {
    _server.on("/", [this]() {
        _server.sendHeader("Content-Encoding", "gzip");
        _server.send_P(200, "text/html", (PGM_P)PAGE_GZ, PAGE_GZ_LEN);
    });

    // Streamed straight to the socket: the web UI polls this every 5 s, and a
    // ~1.5 kB String per poll churned the heap for as long as a tab was open.
    _server.on("/json", [this]() {
        JsonDocument doc;
        fillStateJson(doc, _inv, _bs, _ctrl, linkStatusNow(_mqtt.connected(), _cfg.battCapWh()));
        sendJson(doc);
    });

    _server.on("/settings",   [this]() { handleSettings(); });
    _server.on("/command",    [this]() { handleCommand(); });
    registerControlRoutes();
    _server.on("/api/tuning", [this]() { handleTuning(); });

    // Starts the on-screen wizard; the result is persisted by the callback
    // Display was given in setup(), so nothing to do here but kick it off.
    _server.on("/api/touch_cal", HTTP_POST, [this]() {
        _disp.startCalibration();
        _server.send(200, "application/json",
                     "{\"status\":\"ok\",\"message\":\"tap the 3 crosshairs on the LCD\"}");
    });

    _server.on("/log", [this]() { handleLog(); });

    // Firmware upload: POST a .bin built by CI (or `pio run`) here.
    _server.on("/api/upload", HTTP_POST,
        [this]() {
            bool ok = !Update.hasError();
            _server.sendHeader("Connection", "close");
            _server.send(ok ? 200 : 500, "application/json",
                         ok ? "{\"status\":\"ok\"}"
                            : "{\"status\":\"error\"}");
            if (ok) {
                appLog.add("FW", "upload applied, restarting");
                delay(500);
                ESP.restart();
            }
        },
        [this]() { handleFirmwareUpload(); });

    _server.begin();
}

void SofarWebServer::handleSettings() {
    JsonDocument doc;
    doc["mqtthost"]        = _cfg.mqttHost();
    doc["mqttport"]        = _cfg.mqttPort();
    doc["mqttuser"]        = _cfg.mqttUser();
    doc["mqttpass"]        = _cfg.mqttPass();
    doc["deviceName"]      = _cfg.name();
    doc["serialNumber"]    = _inv.serialNumber();
    doc["firmware"]        = FW_VERSION;
    doc["touch_cal"]       = _disp.touchCal().valid;
    doc["bsDelta"]         = _bs.minDelta();
    doc["bsMaxPower"]      = _bs.maxPower();
    doc["bsSocMin"]        = _bs.socMin();
    doc["bsSocMax"]        = _bs.socMax();
    doc["bsTopupW"]        = _bs.topupPower();
    const InverterData& id = _inv.data();
    float    refV   = id.battVoltage > 1.0f ? id.battVoltage : (id.hasBatt2() ? id.batt2Voltage : 0.0f);
    uint16_t refSoh = id.battSOH > 0 ? id.battSOH : (id.hasBatt2() ? id.batt2SOH : 0);
    doc["battCapWh"]       = _cfg.battCapWh();
    doc["invCapAh"]        = _inv.battCapAh();
    doc["invCapWh"]        = resolveBatteryCapWh(0, _inv.battCapAh(), _inv.battProto(), refV, refSoh);
    doc["passiveTimeoutS"] = _inv.passiveTimeoutS();
    doc["timeoutAction"]   = _inv.timeoutAction();
    doc["keepaliveS"]      = _inv.keepaliveMs() / 1000;
    doc["idleLapseMin"]    = _bs.idleLapseMs() / 60000;
    sendJson(doc);
}

void SofarWebServer::handleCommand() {
    bool any = false;
    if (_server.hasArg("mqtthost"))   { _cfg.setMqttHost(_server.arg("mqtthost").c_str()); any = true; }
    if (_server.hasArg("mqttport"))   { _cfg.setMqttPort(_server.arg("mqttport").c_str()); any = true; }
    if (_server.hasArg("mqttuser"))   { _cfg.setMqttUser(_server.arg("mqttuser").c_str()); any = true; }
    if (_server.hasArg("mqttpass"))   { _cfg.setMqttPass(_server.arg("mqttpass").c_str()); any = true; }
    if (_server.hasArg("deviceName")) { _cfg.setName(_server.arg("deviceName").c_str());   any = true; }
    if (!any) { _server.send(400, "text/plain", "no parameters"); return; }
    _cfg.save();   // commits to flash only if a value actually changed
    _server.send(200, "text/plain", "OK");
    delay(500);
    ESP.reset();
}

void SofarWebServer::registerControlRoutes() {
    // Same keys and parser as MQTT "<device>/set/<key>": /api/<key>?v=<value>
    static const char* const CONTROL_KEYS[] = {
        "battery_save", "mode", "charge", "auto", "standby",
        "soc_min", "soc_max", "topup_power"
    };
    for (const char* key : CONTROL_KEYS) {
        char path[24];
        snprintf(path, sizeof(path), "/api/%s", key);
        _server.on(path, [this, key]() {
            Command cmd;
            String v = _server.arg("v");
            if (!parseCommand(key, v.c_str(), cmd)) {
                _server.send(400, "text/plain", "invalid value");
                return;
            }
            _ctrl.apply(cmd);
            JsonDocument doc;
            doc["mode"]          = _ctrl.modeName();
            doc["battery_save"]  = _ctrl.saverActive();
            doc["charge_power"]  = _ctrl.chargePower();
            doc["auto_limit"]    = _ctrl.autoLimit();
            doc["bsave_soc_min"] = _bs.socMin();
            doc["bsave_soc_max"] = _bs.socMax();
            doc["bsave_topup_w"] = _bs.topupPower();
            sendJson(doc);
        });
    }
}

// applies immediately, no reboot; save() commits only on real changes
void SofarWebServer::handleTuning() {
    bool any = false;
    int32_t v = 0;
    if (_server.hasArg("delta")) {
        if (!cmdParseInt(_server.arg("delta").c_str(), BSAVE_DELTA_MIN, BSAVE_DELTA_MAX, v)) {
            _server.send(400, "text/plain", "invalid delta");
            return;
        }
        _bs.setMinDelta(v);
        _cfg.setBsaveDelta(_bs.minDelta());
        any = true;
    }
    if (_server.hasArg("maxpower")) {
        if (!cmdParseInt(_server.arg("maxpower").c_str(), 0, BSAVE_MAX_POWER, v)) {
            _server.send(400, "text/plain", "invalid maxpower");
            return;
        }
        _bs.setMaxPower(v);
        _cfg.setBsaveMaxPower(_bs.maxPower());
        any = true;
    }
    if (_server.hasArg("lapse")) {
        constexpr int32_t LAPSE_MIN = (int32_t)(BSAVE_LAPSE_MIN_MS / 60000UL);
        constexpr int32_t LAPSE_MAX = (int32_t)(BSAVE_LAPSE_MAX_MS / 60000UL);
        if (!cmdParseInt(_server.arg("lapse").c_str(), LAPSE_MIN, LAPSE_MAX, v)) {
            _server.send(400, "text/plain", "invalid lapse");
            return;
        }
        _bs.setIdleLapse((uint32_t)v * 60000UL);
        _cfg.setIdleLapseMs(_bs.idleLapseMs());
        any = true;
    }
    if (_server.hasArg("socmin") || _server.hasArg("socmax")) {
        int32_t lo = _bs.socMin();
        int32_t hi = _bs.socMax();
        if (_server.hasArg("socmin") &&
            !cmdParseInt(_server.arg("socmin").c_str(), 0, BSAVE_SOC_MIN_MAX, lo)) {
            _server.send(400, "text/plain", "invalid socmin");
            return;
        }
        if (_server.hasArg("socmax") &&
            !cmdParseInt(_server.arg("socmax").c_str(), BSAVE_SOC_HYST_MIN, 100, hi)) {
            _server.send(400, "text/plain", "invalid socmax");
            return;
        }
        _bs.setSocRange((uint8_t)lo, (uint8_t)hi);
        _cfg.setBsaveSocMin(_bs.socMin());
        _cfg.setBsaveSocMax(_bs.socMax());
        any = true;
    }
    if (_server.hasArg("topup")) {
        if (!cmdParseInt(_server.arg("topup").c_str(), 0, BSAVE_MAX_POWER, v)) {
            _server.send(400, "text/plain", "invalid topup");
            return;
        }
        _bs.setTopupPower(v);
        _cfg.setBsaveTopupW(_bs.topupPower());
        any = true;
    }
    if (_server.hasArg("capwh")) {
        if (!cmdParseInt(_server.arg("capwh").c_str(), 0, BATT_CAP_WH_MAX, v)) {
            _server.send(400, "text/plain", "invalid capwh");
            return;
        }
        _cfg.setBattCapWh((uint32_t)v);
        any = true;
    }
    if (any) _cfg.save();
    JsonDocument doc;
    doc["bsDelta"]      = _bs.minDelta();
    doc["bsMaxPower"]   = _bs.maxPower();
    doc["bsSocMin"]     = _bs.socMin();
    doc["bsSocMax"]     = _bs.socMax();
    doc["bsTopupW"]     = _bs.topupPower();
    doc["battCapWh"]    = _cfg.battCapWh();
    doc["keepaliveS"]   = _inv.keepaliveMs() / 1000;
    doc["idleLapseMin"] = _bs.idleLapseMs() / 60000;
    sendJson(doc);
}

// Chunked from the ring buffer: the web UI polls this every 5 s, and a
// 2 kB String per poll fragmented the heap over long uptimes.
void SofarWebServer::handleLog() {
    _server.setContentLength(CONTENT_LENGTH_UNKNOWN);
    _server.send(200, "text/plain", "");
    char chunk[129];
    unsigned int col = 0, e = appLog.end();
    for (unsigned int i = 0; i < e; i++) {
        chunk[col++] = appLog.at(i);
        if (col < sizeof(chunk) - 1) continue;
        chunk[col] = '\0';
        _server.sendContent(chunk);
        col = 0;
    }
    if (col > 0) { chunk[col] = '\0'; _server.sendContent(chunk); }
    _server.sendContent("");
}

void SofarWebServer::handleFirmwareUpload() {
    HTTPUpload& up = _server.upload();

    if (up.status == UPLOAD_FILE_START) {
        char lb[96];
        snprintf(lb, sizeof(lb), "upload %s start free=%u blk=%u",
                 up.filename.c_str(), (unsigned)ESP.getFreeHeap(),
                 (unsigned)ESP.getMaxFreeBlockSize());
        appLog.add("FW", lb);

        // Free sockets/buffers so Update.begin() gets its contiguous block
        WiFiUDP::stopAll();
        WiFiClient::stopAllExcept(&_server.client());

        uint32_t maxSize = (ESP.getFreeSketchSpace() - 0x1000) & 0xFFFFF000;
        Update.runAsync(true);
        if (!Update.begin(maxSize, U_FLASH)) {
            snprintf(lb, sizeof(lb), "Update.begin failed: %s", Update.getErrorString().c_str());
            appLog.add("FW", lb);
        }
    }
    else if (up.status == UPLOAD_FILE_WRITE) {
        if (Update.hasError()) return;
        if (Update.write(up.buf, up.currentSize) != up.currentSize) {
            char lb[80];
            snprintf(lb, sizeof(lb), "write failed: %s", Update.getErrorString().c_str());
            appLog.add("FW", lb);
        }
    }
    else if (up.status == UPLOAD_FILE_END) {
        if (Update.hasError()) return;
        char lb[80];
        if (Update.end(true)) snprintf(lb, sizeof(lb), "flashed %u bytes", (unsigned)up.totalSize);
        else                  snprintf(lb, sizeof(lb), "end failed: %s", Update.getErrorString().c_str());
        appLog.add("FW", lb);
    }
    else if (up.status == UPLOAD_FILE_ABORTED) {
        Update.end();
        appLog.add("FW", "upload aborted");
    }
    yield();
}
