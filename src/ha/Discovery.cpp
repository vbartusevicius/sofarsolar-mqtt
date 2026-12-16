#include "Discovery.h"
#include <ESP8266WiFi.h>
#include <ArduinoJson.h>
#include "Tuning.h"
#include "control/Mode.h"
#include "inverter/TelemetrySchema.h"
#include "util/ChunkedWriter.h"
#include "Version.h"

namespace {

struct HaSensor {
    const char* id;
    const char* name;
    const char* unit;
    const char* devClass;   // HA device_class  (nullptr = omit)
    const char* stateClass; // "measurement" | "total_increasing" | nullptr
};

#define HA_INT_ROW(k, m, n, u, dc, sc)      { k, n, u, dc, sc },
#define HA_FLT_ROW(k, m, dec, n, u, dc, sc) { k, n, u, dc, sc },

const HaSensor SENSORS[] = {
    SOFAR_TELEMETRY_INT_FIELDS(HA_INT_ROW)
    SOFAR_TELEMETRY_FLOAT_FIELDS(HA_FLT_ROW)
    { "battery_save_target", "Battery Save Target", "W", "power", "measurement" },
    { "firmware",            "Firmware Version",    "",  nullptr, nullptr },
    { "run_state_name",      "Run State Name",      "",  nullptr, nullptr },
    { "working_mode_name",   "Working Mode Name",   "",  nullptr, nullptr },
};

#undef HA_INT_ROW
#undef HA_FLT_ROW

struct HaDeviceCtx {
    unsigned    chipId;
    const char* deviceName;
    char        nodeId[24];
    char        statTopic[80];
    char        configUrl[32];

    explicit HaDeviceCtx(const char* name)
        : chipId((unsigned)ESP.getChipId()), deviceName(name)
    {
        snprintf(nodeId,    sizeof(nodeId),    "sofar_%x", chipId);
        snprintf(statTopic, sizeof(statTopic), "%s/state", deviceName);
        IPAddress ip = WiFi.localIP();
        snprintf(configUrl, sizeof(configUrl), "http://%u.%u.%u.%u",
                 ip[0], ip[1], ip[2], ip[3]);
    }
};

void publishRetainedJson(PubSubClient& mqtt, const char* topic,
                         const JsonDocument& doc)
{
    size_t len = measureJson(doc);
    if (mqtt.beginPublish(topic, len, true)) {
        ChunkedWriter<PubSubClient, 256> out(mqtt);
        serializeJson(doc, out);
        // beginPublish() fails fast once disconnected, so the remaining
        // ~50 configs cost nothing instead of one socket timeout each.
        if (!out.finish()) mqtt.disconnect();
        else mqtt.endPublish();
    }
    yield();
}

void initEntity(JsonDocument& doc, const HaDeviceCtx& ctx,
                const char* component, const char* id, const char* name,
                char* topicOut, size_t topicCap)
{
    char uid[48];
    snprintf(uid,      sizeof(uid), "sofar_%x_%s", ctx.chipId, id);
    snprintf(topicOut, topicCap,    "homeassistant/%s/sofar_%x/%s/config",
             component, ctx.chipId, id);

    doc["name"]    = name;
    doc["uniq_id"] = uid;
    doc["stat_t"]  = ctx.statTopic;

    JsonObject dev = doc["dev"].to<JsonObject>();
    JsonArray ids = dev["ids"].to<JsonArray>();
    ids.add(ctx.nodeId);
    dev["name"] = ctx.deviceName;
    dev["mf"]   = "Sofar Solar";
    dev["mdl"]  = "HYD 20 KTL";
    dev["sw"]   = FW_VERSION;
    dev["cu"]   = ctx.configUrl;
}

void publishSensor(PubSubClient& mqtt, const HaDeviceCtx& ctx,
                   const HaSensor& s)
{
    char topic[80], valTpl[48];
    snprintf(valTpl, sizeof(valTpl), "{{ value_json.%s }}", s.id);

    JsonDocument doc;
    initEntity(doc, ctx, "sensor", s.id, s.name, topic, sizeof(topic));
    doc["val_tpl"] = valTpl;
    if (s.unit && s.unit[0]) doc["unit_of_meas"] = s.unit;
    if (s.devClass)          doc["dev_cla"]      = s.devClass;
    if (s.stateClass)        doc["stat_cla"]     = s.stateClass;

    publishRetainedJson(mqtt, topic, doc);
}

void publishSwitch(PubSubClient& mqtt, const HaDeviceCtx& ctx) {
    char topic[80], cmdT[80];
    snprintf(cmdT, sizeof(cmdT), "%s/set/battery_save", ctx.deviceName);

    JsonDocument doc;
    initEntity(doc, ctx, "switch", "battery_save", "Battery Saver", topic, sizeof(topic));
    doc["val_tpl"] = "{{ 'ON' if value_json.battery_save else 'OFF' }}";
    doc["cmd_t"]   = cmdT;
    doc["pl_on"]   = "on";
    doc["pl_off"]  = "off";
    doc["icon"]    = "mdi:battery-sync";

    publishRetainedJson(mqtt, topic, doc);
}

void publishModeSelect(PubSubClient& mqtt, const HaDeviceCtx& ctx) {
    char topic[80], cmdT[80];
    snprintf(cmdT, sizeof(cmdT), "%s/set/mode", ctx.deviceName);

    JsonDocument doc;
    initEntity(doc, ctx, "select", "mode", "Inverter Mode", topic, sizeof(topic));
    doc["val_tpl"] = "{{ value_json.mode }}";
    doc["cmd_t"]   = cmdT;
    JsonArray opts = doc["ops"].to<JsonArray>();
    for (Mode m : ALL_MODES) opts.add(modeName(m));
    doc["icon"]    = "mdi:solar-power";

    publishRetainedJson(mqtt, topic, doc);
}

void publishNumber(PubSubClient& mqtt, const HaDeviceCtx& ctx,
                   const char* id, const char* name,
                   int32_t minVal, int32_t maxVal, int32_t stepVal,
                   const char* unit, const char* icon,
                   const char* cmdSuffix)
{
    char topic[80], valTpl[48], cmdT[80];
    snprintf(valTpl, sizeof(valTpl), "{{ value_json.%s }}", id);
    snprintf(cmdT,   sizeof(cmdT),   "%s%s", ctx.deviceName, cmdSuffix);

    JsonDocument doc;
    initEntity(doc, ctx, "number", id, name, topic, sizeof(topic));
    doc["val_tpl"]      = valTpl;
    doc["cmd_t"]        = cmdT;
    doc["min"]          = minVal;
    doc["max"]          = maxVal;
    doc["step"]         = stepVal;
    doc["unit_of_meas"] = unit;
    doc["icon"]         = icon;

    publishRetainedJson(mqtt, topic, doc);
}

} // namespace

void publishHADiscovery(PubSubClient& mqtt, const char* deviceName) {
    if (!mqtt.connected()) return;

    HaDeviceCtx ctx(deviceName);
    for (const HaSensor& s : SENSORS) publishSensor(mqtt, ctx, s);
    publishSwitch(mqtt, ctx);
    publishModeSelect(mqtt, ctx);
    publishNumber(mqtt, ctx,
                  "charge_power", "Charge Power",
                  -BSAVE_MAX_POWER, BSAVE_MAX_POWER, 100, "W",
                  "mdi:battery-charging", "/set/charge");
    publishNumber(mqtt, ctx,
                  "auto_limit", "Auto Power Limit",
                  AUTO_LIMIT_MIN, BSAVE_MAX_POWER, 100, "W",
                  "mdi:gauge", "/set/auto");
    publishNumber(mqtt, ctx,
                  "bsave_soc_min", "Battery Saver Min SOC",
                  0, BSAVE_SOC_MIN_MAX, 1, "%",
                  "mdi:battery-low", "/set/soc_min");
    publishNumber(mqtt, ctx,
                  "bsave_soc_max", "Battery Saver Max SOC",
                  BSAVE_SOC_HYST_MIN, 100, 1, "%",
                  "mdi:battery-high", "/set/soc_max");
    publishNumber(mqtt, ctx,
                  "bsave_topup_w", "Battery Saver Recharge W",
                  0, BSAVE_MAX_POWER, 100, "W",
                  "mdi:battery-charging-high", "/set/topup_power");
}
