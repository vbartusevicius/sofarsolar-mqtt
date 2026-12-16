#ifndef SOFAR_WEB_SERVER_H
#define SOFAR_WEB_SERVER_H

#include <ESP8266WebServer.h>
#include <ArduinoJson.h>

class EEConfig;
class Inverter;
class BatterySaver;
class MqttManager;
class ModeController;
class Display;

class SofarWebServer {
public:
    SofarWebServer(EEConfig& cfg, Inverter& inv, BatterySaver& bs,
                   MqttManager& mqtt, ModeController& ctrl, Display& disp);

    void begin();
    void handleClient() { _server.handleClient(); }

private:
    ESP8266WebServer _server;
    EEConfig&        _cfg;
    Inverter&        _inv;
    BatterySaver&    _bs;
    MqttManager&     _mqtt;
    ModeController&  _ctrl;
    Display&         _disp;

    void registerControlRoutes();
    void handleSettings();
    void handleCommand();
    void handleTuning();
    void handleLog();
    void handleFirmwareUpload();
    void sendJson(const JsonDocument& doc);
};

#endif
