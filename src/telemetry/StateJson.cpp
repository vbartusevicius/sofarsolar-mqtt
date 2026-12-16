#include "telemetry/StateJson.h"
#include "inverter/Inverter.h"
#include "inverter/Derived.h"
#include "inverter/TelemetrySchema.h"
#include "control/SaverAlgorithm.h"
#include "control/BatterySaver.h"
#include "control/ModeController.h"
#include "Version.h"

void fillStateJson(JsonDocument& doc, const Inverter& inv,
                   const BatterySaver& bs, const ModeController& ctrl,
                   const LinkStatus& link)
{
    const InverterData& d = inv.data();
    char fb[16];

#define FILL_INT_FIELD(k, m, n, u, dc, sc)      doc[k] = d.m;
#define FILL_FLT_FIELD(k, m, dec, n, u, dc, sc) doc[k] = serialized(dtostrf(d.m, 0, dec, fb));
    SOFAR_TELEMETRY_INT_FIELDS(FILL_INT_FIELD)
    SOFAR_TELEMETRY_FLOAT_FIELDS(FILL_FLT_FIELD)
#undef FILL_INT_FIELD
#undef FILL_FLT_FIELD

    doc["run_state_name"]    = runStateName(d.runState);
    doc["working_mode_name"] = workingModeName(d.workingMode);
    doc["data_fresh"]        = d.fresh();
    float    refV   = d.battVoltage > 1.0f ? d.battVoltage : (d.hasBatt2() ? d.batt2Voltage : 0.0f);
    uint16_t refSoh = d.battSOH > 0 ? d.battSOH : (d.hasBatt2() ? d.batt2SOH : 0);
    uint32_t capWh  = resolveBatteryCapWh(link.battCapWh, inv.battCapAh(), inv.battProto(), refV, refSoh);
    uint16_t effSoc  = saverEffectiveBattSoc(d.batterySOC, d.hasBatt2() ? d.batt2SOC : 0);
    int32_t  effPow  = saverEffectiveBattPower(d.batteryPower, d.hasBatt2() ? d.batt2Power : 0);
    bool socRecharging = ctrl.saverActive() && bs.socPhase() == BSAVE_SOC_RECHARGE && bs.topupPower() > 0;
    BatteryEta eta   = computeBatteryEta(effSoc, effPow, capWh, socRecharging, bs.socMax());
    EpsBackup  eps   = computeEpsBackup(effSoc, d.loadPower, capWh);
    doc["batt_cap_wh"]      = capWh;
    doc["batt_cap_ah"]      = inv.battCapAh();
    doc["batt_eta_min"]     = eta.minutes;
    doc["batt_eta_soc"]     = eta.targetSoc;
    doc["eps_runtime_min"]  = eps.minutes;
    doc["eps_usable_kwh"]   = serialized(dtostrf(eps.usableKwh, 0, 1, fb));
    doc["conv_eff"]         = serialized(dtostrf(d.convEffPct, 0, 1, fb));
    doc["voltage_spread_v"] = serialized(dtostrf(d.voltageSpreadV, 0, 1, fb));
    doc["fault_count"]      = d.faultCount;
    // Mode & control
    doc["battery_save"]        = ctrl.saverActive();
    doc["battery_save_target"] = bs.targetPower();
    doc["bsave_strategy"]      = bs.strategyName();
    doc["bsave_soc_min"]       = bs.socMin();
    doc["bsave_soc_max"]       = bs.socMax();
    doc["bsave_topup_w"]       = bs.topupPower();
    doc["bsave_soc_phase"]     = bs.socPhaseName();
    doc["mode"]          = ctrl.modeName();
    doc["charge_power"]  = ctrl.chargePower();
    doc["auto_limit"]    = ctrl.autoLimit();
    // Status
    doc["serial_number"]   = inv.serialNumber();
    doc["firmware"]        = FW_VERSION;
    doc["modbus_ok"]       = !inv.hasError();
    doc["passive_mode_ok"] = inv.isPassiveMode();
    doc["mqtt_ok"]         = link.mqttOk;
    doc["wifi_ok"]         = link.wifiOk;
    doc["uptime"]          = link.uptimeMs;
    doc["free_heap"]       = link.freeHeap;
    doc["heap_frag"]       = link.heapFrag;
    doc["max_free_block"]  = link.maxBlock;
    // Passive-mode write policy, read from the inverter (0x1184/0x1185)
    doc["passive_timeout_s"] = inv.passiveTimeoutS();
    doc["timeout_action"]    = inv.timeoutAction();
    doc["keepalive_s"]       = inv.keepaliveMs() / 1000;
}
