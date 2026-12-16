#include "network/WiFiSetup.h"
#include <ESP8266WiFi.h>
#include <WiFiManager.h>
#include "config/EEConfig.h"

namespace {

struct PortalState {
    WiFiManager          wm;
    WiFiManagerParameter pName;
    WiFiManagerParameter pHost;
    WiFiManagerParameter pPort;
    WiFiManagerParameter pUser;
    WiFiManagerParameter pPass;
    EEConfig&            cfg;

    explicit PortalState(EEConfig& c)
        : pName("device", "Device name", c.name(),     EE_NAME_LEN),
          pHost("mqtt",   "MQTT host",   c.mqttHost(), EE_HOST_LEN),
          pPort("port",   "MQTT port",   c.mqttPort(), EE_PORT_LEN),
          pUser("user",   "MQTT user",   c.mqttUser(), EE_USER_LEN),
          pPass("pass",   "MQTT pass",   c.mqttPass(), EE_PASS_LEN),
          cfg(c)
    {}

    void save() {
        cfg.setName(pName.getValue());
        cfg.setMqttHost(pHost.getValue());
        cfg.setMqttPort(pPort.getValue());
        cfg.setMqttUser(pUser.getValue());
        cfg.setMqttPass(pPass.getValue());
        cfg.save();
    }
};

PortalState* gPortal = nullptr;

} // namespace

void setupWiFi(EEConfig& cfg) {
    WiFi.hostname(cfg.name());

    static PortalState portal(cfg);
    gPortal = &portal;

    portal.wm.setSaveConfigCallback([]() {
        if (gPortal) gPortal->save();
    });
    portal.wm.setConfigPortalTimeout(180);
    portal.wm.setConnectTimeout(30);
    portal.wm.setDebugOutput(false);
    portal.wm.setConfigPortalBlocking(false);

    portal.wm.addParameter(&portal.pName);
    portal.wm.addParameter(&portal.pHost);
    portal.wm.addParameter(&portal.pPort);
    portal.wm.addParameter(&portal.pUser);
    portal.wm.addParameter(&portal.pPass);

    portal.wm.autoConnect("SofarBatterySaver");
}

void wifiLoop() {
    if (gPortal) gPortal->wm.process();
}
