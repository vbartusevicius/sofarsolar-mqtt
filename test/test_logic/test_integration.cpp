#include <gtest/gtest.h>
#include "inverter/TelemetrySchema.h"

// Compile the real production implementation files against our hardware fakes
// to test the full Modbus -> Inverter -> BatterySaver / ModeController stack.
#include "util/AppLog.cpp"
#include "modbus/Modbus.cpp"
#include "inverter/Inverter.cpp"
#include "control/BatterySaver.cpp"
#include "control/ModeController.cpp"
#include "telemetry/StateJson.cpp"

namespace {

struct SchemaEntry {
    const char* key;
    const char* name;
    const char* unit;
    const char* devClass;
    const char* stateClass;
    int         decimals;
};

#define SCHEMA_INT_ENTRY(k, m, n, u, dc, sc)      { k, n, u, dc, sc, 0 },
#define SCHEMA_FLT_ENTRY(k, m, dec, n, u, dc, sc) { k, n, u, dc, sc, dec },

static const SchemaEntry ALL_SCHEMA[] = {
    SOFAR_TELEMETRY_INT_FIELDS(SCHEMA_INT_ENTRY)
    SOFAR_TELEMETRY_FLOAT_FIELDS(SCHEMA_FLT_ENTRY)
};

// Simulated Sofar HYD inverter responder on the fake RS485 bus
struct FakeInverterBus {
    static int16_t  gridPowerW;
    static int16_t  battPowerW;
    static uint16_t battVoltageDeciV;
    static uint16_t batterySoc;
    static uint16_t battSoh;
    static uint16_t battCapAh066B;
    static bool     reject066B;
    static uint16_t battProto;
    static bool     rejectSysExt;
    static uint16_t insulationKohm;
    static uint16_t faultWord2;
    static uint16_t workingMode;
    static bool     corruptNextWrite;
    static bool     allowNativeWindow;
    static uint32_t fc16Count;
    static int32_t  lastMinWritten;
    static int32_t  lastMaxWritten;

    static void reset() {
        Serial.reset();
        fakeClock().now   = 10000;
        gridPowerW        = 0;
        battPowerW        = 0;
        battVoltageDeciV  = 2880;   // 288.0 V (3-module Force H2)
        batterySoc        = 75;
        battSoh           = 100;
        battCapAh066B     = 0;
        reject066B        = false;
        battProto         = 1;      // Pylontech
        rejectSysExt      = false;
        insulationKohm    = 1250;
        faultWord2        = 0;
        workingMode       = WORK_MODE_PASSIVE;
        corruptNextWrite  = false;
        allowNativeWindow = true;
        fc16Count         = 0;
        lastMinWritten    = -999999;
        lastMaxWritten    = -999999;
        Serial.onWrite    = &FakeInverterBus::onMasterTx;
    }

    static void appendCrcAndEnqueue(std::vector<uint8_t>& frame) {
        uint16_t crc = modbusCrc16(frame.data(), frame.size());
        frame.push_back((uint8_t)(crc & 0xFF));
        frame.push_back((uint8_t)(crc >> 8));
        Serial.rx.insert(Serial.rx.end(), frame.begin(), frame.end());
    }

    static int32_t readS32BE(const uint8_t* p) {
        uint32_t u = ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
                     ((uint32_t)p[2] << 8)  | (uint32_t)p[3];
        return (int32_t)u;
    }

    static void writeS32BE(uint8_t* p, int32_t v) {
        uint32_t u = (uint32_t)v;
        p[0] = (uint8_t)((u >> 24) & 0xFF);
        p[1] = (uint8_t)((u >> 16) & 0xFF);
        p[2] = (uint8_t)((u >>  8) & 0xFF);
        p[3] = (uint8_t)( u        & 0xFF);
    }

    static void onMasterTx(const uint8_t* req, size_t len) {
        if (len < 8) return;
        uint8_t slave = req[0];
        uint8_t fc    = req[1];
        uint16_t reg  = (uint16_t)((req[2] << 8) | req[3]);

        if (fc == FC_READ_HOLDING && len == 8) {
            uint8_t count = req[5];
            uint8_t bytes = (uint8_t)(count * 2);
            std::vector<uint8_t> resp = { slave, FC_READ_HOLDING, bytes };
            resp.resize(3 + bytes, 0);

            if (reg == REG_GRID_START && count == REG_GRID_COUNT) {
                int16_t rawGrid = (int16_t)(gridPowerW / 10);
                size_t off = 3 + (REG_GRID_POWER - REG_GRID_START) * 2;
                resp[off]     = (uint8_t)((rawGrid >> 8) & 0xFF);
                resp[off + 1] = (uint8_t)(rawGrid & 0xFF);
                auto putU16 = [&](uint16_t rAddr, uint16_t val) {
                    size_t o = 3 + (rAddr - REG_GRID_START) * 2;
                    resp[o]     = (uint8_t)((val >> 8) & 0xFF);
                    resp[o + 1] = (uint8_t)(val & 0xFF);
                };
                putU16(REG_GRID_VOLTAGE, 2320); // 232.0 V
                putU16(REG_GRID_V_L2,    2345); // 234.5 V
                putU16(REG_GRID_V_L3,    2330); // 233.0 V
                putU16(REG_GRID_I_L1, 1234);   // 12.34 A
                putU16(REG_GRID_I_L2, 567);    //  5.67 A
                putU16(REG_GRID_I_L3, 890);    //  8.90 A
                putU16(REG_GRID_P_L1, (uint16_t)(int16_t)(-140)); // -1400 W
                putU16(REG_GRID_P_L2, (uint16_t)(int16_t)(-30));  //  -300 W
                putU16(REG_GRID_P_L3, (uint16_t)(int16_t)(-20));  //  -200 W
                putU16(REG_INV_POWER, (uint16_t)(int16_t)(-210)); // -2100 W AC in
                putU16(REG_LOAD_POWER, 150);                      //  1500 W load
            } else if (reg == REG_SYS_START && (count == REG_SYS_EXT_COUNT || count == REG_SYS_COUNT)) {
                if (count == REG_SYS_EXT_COUNT && rejectSysExt) {
                    Serial.rx.push_back(slave);
                    Serial.rx.push_back((uint8_t)(FC_READ_HOLDING | 0x80));
                    return;
                }
                size_t fOff = 3 + ((REG_FAULT_START + 2) - REG_SYS_START) * 2;
                resp[fOff]     = (uint8_t)((faultWord2 >> 8) & 0xFF);
                resp[fOff + 1] = (uint8_t)(faultWord2 & 0xFF);
                if (count == REG_SYS_EXT_COUNT) {
                    size_t iOff = 3 + (REG_INSULATION_K - REG_SYS_START) * 2;
                    resp[iOff]     = (uint8_t)((insulationKohm >> 8) & 0xFF);
                    resp[iOff + 1] = (uint8_t)(insulationKohm & 0xFF);
                }
            } else if (reg == REG_BATT_START && count == REG_BATT_COUNT) {
                size_t vOff = 3 + (REG_BATT_V - REG_BATT_START) * 2;
                resp[vOff]     = (uint8_t)((battVoltageDeciV >> 8) & 0xFF);
                resp[vOff + 1] = (uint8_t)(battVoltageDeciV & 0xFF);
                int16_t rawBatt = (int16_t)(battPowerW / 10);
                size_t wOff = 3 + (REG_BATT_W - REG_BATT_START) * 2;
                resp[wOff]     = (uint8_t)((rawBatt >> 8) & 0xFF);
                resp[wOff + 1] = (uint8_t)(rawBatt & 0xFF);
                size_t off = 3 + (REG_BATT_SOC - REG_BATT_START) * 2;
                resp[off]     = (uint8_t)((batterySoc >> 8) & 0xFF);
                resp[off + 1] = (uint8_t)(batterySoc & 0xFF);
                size_t sohOff = 3 + (REG_BATT_SOH - REG_BATT_START) * 2;
                resp[sohOff]     = (uint8_t)((battSoh >> 8) & 0xFF);
                resp[sohOff + 1] = (uint8_t)(battSoh & 0xFF);
            } else if (reg == REG_BATT_CAP_AH && count == 1) {
                if (reject066B) {
                    Serial.rx.push_back(slave);
                    Serial.rx.push_back((uint8_t)(FC_READ_HOLDING | 0x80));
                    return;
                }
                resp[3] = (uint8_t)((battCapAh066B >> 8) & 0xFF);
                resp[4] = (uint8_t)(battCapAh066B & 0xFF);
            } else if (reg == REG_BATT_PROTO && count == 1) {
                resp[3] = (uint8_t)((battProto >> 8) & 0xFF);
                resp[4] = (uint8_t)(battProto & 0xFF);
            } else if (reg == REG_WORKING_MODE && count == 1) {
                resp[3] = (uint8_t)((workingMode >> 8) & 0xFF);
                resp[4] = (uint8_t)(workingMode & 0xFF);
            } else if (reg == REG_PASSIVE_CTRL && count == 6) {
                int32_t retMin = allowNativeWindow ? lastMinWritten : lastMaxWritten;
                writeS32BE(&resp[3],  0);
                writeS32BE(&resp[7],  retMin);
                writeS32BE(&resp[11], lastMaxWritten);
            }
            appendCrcAndEnqueue(resp);
        } else if (fc == FC_WRITE_MULTI && reg == REG_PASSIVE_CTRL && len == 21) {
            fc16Count++;
            int32_t reqMin = readS32BE(&req[11]);
            int32_t reqMax = readS32BE(&req[15]);
            if (corruptNextWrite || (!allowNativeWindow && reqMin != reqMax)) {
                corruptNextWrite = false;
                // Enqueue a Modbus exception / corrupt frame so writeMultiple fails
                Serial.rx.push_back(slave);
                Serial.rx.push_back((uint8_t)(FC_WRITE_MULTI | 0x80));
                return;
            }
            lastMinWritten = reqMin;
            lastMaxWritten = reqMax;
            std::vector<uint8_t> resp = {
                slave, FC_WRITE_MULTI, req[2], req[3], req[4], req[5]
            };
            appendCrcAndEnqueue(resp);
        }
    }
};

int16_t  FakeInverterBus::gridPowerW        = 0;
int16_t  FakeInverterBus::battPowerW        = 0;
uint16_t FakeInverterBus::battVoltageDeciV  = 2880;
uint16_t FakeInverterBus::batterySoc        = 75;
uint16_t FakeInverterBus::battSoh           = 100;
uint16_t FakeInverterBus::battCapAh066B     = 0;
bool     FakeInverterBus::reject066B        = false;
uint16_t FakeInverterBus::battProto         = 1;
bool     FakeInverterBus::rejectSysExt      = false;
uint16_t FakeInverterBus::insulationKohm    = 1250;
uint16_t FakeInverterBus::faultWord2        = 0;
uint16_t FakeInverterBus::workingMode       = WORK_MODE_PASSIVE;
bool     FakeInverterBus::corruptNextWrite  = false;
bool     FakeInverterBus::allowNativeWindow = true;
uint32_t FakeInverterBus::fc16Count         = 0;
int32_t  FakeInverterBus::lastMinWritten    = -999999;
int32_t  FakeInverterBus::lastMaxWritten    = -999999;

} // namespace

TEST(TelemetrySchema, AllKeysAndNamesAreUniqueAndComplete) {
    constexpr size_t N = sizeof(ALL_SCHEMA) / sizeof(ALL_SCHEMA[0]);
    EXPECT_EQ(N, 58u);
    for (size_t i = 0; i < N; i++) {
        ASSERT_NE(ALL_SCHEMA[i].key, nullptr);
        ASSERT_NE(ALL_SCHEMA[i].name, nullptr);
        EXPECT_GT(strlen(ALL_SCHEMA[i].key), 0u);
        EXPECT_GT(strlen(ALL_SCHEMA[i].name), 0u);
        for (size_t j = i + 1; j < N; j++) {
            EXPECT_STRNE(ALL_SCHEMA[i].key, ALL_SCHEMA[j].key);
            EXPECT_STRNE(ALL_SCHEMA[i].name, ALL_SCHEMA[j].name);
        }
    }
}

// The document MQTT publishes and /json serves: every schema field exactly
// once, plus the control/status fields the web UI and HA rely on.
TEST(StateJson, CarriesEverySchemaFieldAndControlState) {
    FakeInverterBus::reset();
    FakeInverterBus::gridPowerW = -1500;
    Modbus mb;
    Inverter inv(mb);
    BatterySaver bs(inv);
    EEConfig cfg;
    cfg.begin();
    ModeController ctrl(inv, bs, cfg);
    ASSERT_TRUE(inv.pollStep());
    ctrl.setCharge(2500);

    JsonDocument doc;
    LinkStatus link;
    link.wifiOk = true;
    link.uptimeMs = 4242;
    fillStateJson(doc, inv, bs, ctrl, link);

    for (const SchemaEntry& e : ALL_SCHEMA)
        EXPECT_TRUE(doc[e.key].is<JsonVariantConst>() && !doc[e.key].isNull()) << e.key;
    EXPECT_EQ(doc["grid_power"].as<int>(), -1500);
    EXPECT_STREQ(doc["mode"].as<const char*>(), "charge");
    EXPECT_EQ(doc["charge_power"].as<int>(), 2500);
    EXPECT_FALSE(doc["battery_save"].as<bool>());
    EXPECT_STREQ(doc["bsave_strategy"].as<const char*>(), "off");
    EXPECT_STREQ(doc["working_mode_name"].as<const char*>(), "Passive");
    EXPECT_TRUE(doc["wifi_ok"].as<bool>());
    EXPECT_EQ(doc["uptime"].as<uint32_t>(), 4242u);
    EXPECT_TRUE(doc["modbus_ok"].as<bool>());
    EXPECT_FALSE(doc["data_fresh"].as<bool>());   // only GRID read so far
}

TEST(Integration, SelfPowerDerivedOnlyFromACompleteFastCycle) {
    FakeInverterBus::reset();
    FakeInverterBus::battPowerW = 2000;
    Modbus mb;
    Inverter inv(mb);
    ASSERT_TRUE(inv.pollStep());      // GRID
    EXPECT_FALSE(inv.data().fresh());
    inv.pollStep();                   // PV
    EXPECT_FALSE(inv.data().fresh());
    inv.pollStep();                   // BATT
    EXPECT_TRUE(inv.data().fresh());
    EXPECT_EQ(inv.data().blockOk & BLOCK_FAST_MASK, BLOCK_FAST_MASK);
}

TEST(Integration, OptionANativeWindowUsedWhenReadbackSucceeds) {
    FakeInverterBus::reset();
    FakeInverterBus::allowNativeWindow = true;
    FakeInverterBus::gridPowerW = 0;
    FakeInverterBus::battPowerW = 1200;

    Modbus mb;
    Inverter inv(mb);
    BatterySaver bs(inv);
    bs.setSocMin(0);   // classic solar-only hold mode
    EEConfig cfg;
    cfg.begin();
    ModeController ctrl(inv, bs, cfg);

    ctrl.setMode(Mode::BatterySaver);
    ASSERT_TRUE(inv.pollStep());   // POLL_GRID

    // First update probes Option A [0, 20000] and verifies readback -> BSAVE_NATIVE
    bs.update();
    EXPECT_EQ(bs.strategy(), BatterySaver::BSAVE_NATIVE);
    EXPECT_STREQ(bs.strategyName(), "native");
    EXPECT_EQ(FakeInverterBus::fc16Count, 1u);
    EXPECT_EQ(FakeInverterBus::lastMinWritten, 0);
    EXPECT_EQ(FakeInverterBus::lastMaxWritten, 20000);

    // Subsequent polls while inverter tracks properly cause ZERO additional writes
    for (int i = 0; i < 12; i++) {
        fakeClock().now += 1000;
        inv.pollStep();
        bs.update();
    }
    EXPECT_EQ(bs.strategy(), BatterySaver::BSAVE_NATIVE);
    EXPECT_EQ(FakeInverterBus::fc16Count, 1u);
}

TEST(Integration, OptionBFallbackAndSingleIntegrationWhenReadbackFails) {
    FakeInverterBus::reset();
    FakeInverterBus::allowNativeWindow = false;   // inverter rejects Blo != Bup
    FakeInverterBus::gridPowerW = 600;            // 600 W export

    Modbus mb;
    Inverter inv(mb);
    BatterySaver bs(inv);
    bs.setSocMin(0);   // classic solar-only hold mode
    EEConfig cfg;
    cfg.begin();
    ModeController ctrl(inv, bs, cfg);

    ctrl.setMode(Mode::BatterySaver);
    EXPECT_EQ(FakeInverterBus::fc16Count, 0u);

    // Step 1: link recovery probe + POLL_GRID -> reads 600 W export, bumps sampleSeq
    ASSERT_TRUE(inv.pollStep());
    EXPECT_TRUE(inv.isPassiveMode());
    EXPECT_EQ(inv.data().gridPower, 600);
    EXPECT_EQ(inv.data().sampleSeq, 1u);

    // Probing [0, 20000] is retried 3 times; on the 3rd rejection it falls back
    // to Option B loop in the same update() and sends (600, 600)
    bs.update();
    EXPECT_EQ(bs.strategy(), BatterySaver::BSAVE_PROBING);
    bs.update();
    EXPECT_EQ(bs.strategy(), BatterySaver::BSAVE_PROBING);
    bs.update();
    EXPECT_EQ(bs.strategy(), BatterySaver::BSAVE_LOOP);
    EXPECT_STREQ(bs.strategyName(), "loop");
    EXPECT_EQ(bs.targetPower(), 600);
    EXPECT_EQ(FakeInverterBus::fc16Count, 4u);
    EXPECT_EQ(FakeInverterBus::lastMinWritten, 600);
    EXPECT_EQ(FakeInverterBus::lastMaxWritten, 600);

    // Calling bs.update() again before the next Grid block must NOT double-integrate
    fakeClock().now += 3000;
    bs.update();
    EXPECT_EQ(bs.targetPower(), 600);
    EXPECT_EQ(FakeInverterBus::fc16Count, 4u);

    // Switching from battery_saver to charge(2500) must emit ONE write, not 0 W then 2500 W
    ctrl.setCharge(2500);
    EXPECT_EQ(FakeInverterBus::fc16Count, 5u);
    EXPECT_EQ(FakeInverterBus::lastMinWritten, 2500);
    EXPECT_EQ(FakeInverterBus::lastMaxWritten, 2500);
}

TEST(Integration, OptionAFallsBackToLoopWhenInverterIgnoresWindowAtRuntime) {
    FakeInverterBus::reset();
    FakeInverterBus::allowNativeWindow = true;
    FakeInverterBus::gridPowerW = 600;   // exporting 600 W
    FakeInverterBus::battPowerW = 0;     // ...while battery sits at 0 W (not tracking!)
    FakeInverterBus::batterySoc = 60;

    Modbus mb;
    Inverter inv(mb);
    BatterySaver bs(inv);
    bs.setSocMin(0);   // classic solar-only hold mode
    EEConfig cfg;
    cfg.begin();
    ModeController ctrl(inv, bs, cfg);

    ctrl.setMode(Mode::BatterySaver);
    ASSERT_TRUE(inv.pollStep());
    bs.update();
    ASSERT_EQ(bs.strategy(), BatterySaver::BSAVE_NATIVE);
    EXPECT_EQ(FakeInverterBus::fc16Count, 1u);

    // Run poll cycles until BSAVE_NATIVE_FAIL_STREAK fresh Grid samples arrive
    for (int i = 0; i < 60 && bs.strategy() == BatterySaver::BSAVE_NATIVE; i++) {
        fakeClock().now += 1000;
        inv.pollStep();
        bs.update();
    }
    EXPECT_EQ(bs.strategy(), BatterySaver::BSAVE_LOOP);
    EXPECT_EQ(bs.targetPower(), 600);
    EXPECT_EQ(FakeInverterBus::lastMinWritten, 600);
    EXPECT_EQ(FakeInverterBus::lastMaxWritten, 600);
}

TEST(Integration, ReconcileRetriesFailedWriteAndStopsOnceSynced) {
    FakeInverterBus::reset();
    Modbus mb;
    Inverter inv(mb);
    BatterySaver bs(inv);
    EEConfig cfg;
    cfg.begin();
    ModeController ctrl(inv, bs, cfg);

    // Bring inverter online
    ASSERT_TRUE(inv.pollStep());

    // First attempt to set auto(8000) hits an RS485 CRC/timeout glitch
    FakeInverterBus::corruptNextWrite = true;
    ctrl.setAuto(8000);
    EXPECT_EQ(FakeInverterBus::fc16Count, 1u);
    EXPECT_NE(FakeInverterBus::lastMaxWritten, 8000);

    // Next tick retries automatically and succeeds
    fakeClock().now += 3000;
    ctrl.tick();
    EXPECT_EQ(FakeInverterBus::fc16Count, 2u);
    EXPECT_EQ(FakeInverterBus::lastMinWritten, -8000);
    EXPECT_EQ(FakeInverterBus::lastMaxWritten,  8000);

    // Subsequent ticks do not write to the inverter at all
    for (int i = 0; i < 10; i++) {
        fakeClock().now += 3000;
        ctrl.tick();
    }
    EXPECT_EQ(FakeInverterBus::fc16Count, 2u);
}

// LCD button, web toggle and the HA switch must all mean the same "off".
TEST(Integration, SaverOffFromAnySurfaceReturnsToAutoWithOneWrite) {
    for (int surface = 0; surface < 2; surface++) {
        FakeInverterBus::reset();
        Modbus mb;
        Inverter inv(mb);
        BatterySaver bs(inv);
        bs.setSocMin(0);
        EEConfig cfg;
        cfg.begin();
        ModeController ctrl(inv, bs, cfg);
        ASSERT_TRUE(inv.pollStep());

        ctrl.setMode(Mode::BatterySaver);
        ctrl.tick();
        ASSERT_EQ(bs.strategy(), BatterySaver::BSAVE_NATIVE);
        uint32_t before = FakeInverterBus::fc16Count;

        Command off;
        if (surface == 0) ctrl.toggleBatterySaver();          // LCD / web
        else { ASSERT_TRUE(parseCommand("battery_save", "off", off)); ctrl.apply(off); }  // HA

        EXPECT_EQ(ctrl.mode(), Mode::Auto);
        EXPECT_FALSE(bs.isActive());
        EXPECT_EQ(FakeInverterBus::fc16Count, before + 1);
        EXPECT_EQ(FakeInverterBus::lastMinWritten, -AUTO_LIMIT_DEFAULT);
        EXPECT_EQ(FakeInverterBus::lastMaxWritten,  AUTO_LIMIT_DEFAULT);
        EXPECT_STREQ(cfg.mode(), "auto");
    }
}

// A retained MQTT "on" re-delivered on every reconnect must not re-probe.
TEST(Integration, RepeatedSaverOnDoesNotRewrite) {
    FakeInverterBus::reset();
    Modbus mb;
    Inverter inv(mb);
    BatterySaver bs(inv);
    bs.setSocMin(0);
    EEConfig cfg;
    cfg.begin();
    ModeController ctrl(inv, bs, cfg);
    ASSERT_TRUE(inv.pollStep());

    Command on;
    ASSERT_TRUE(parseCommand("battery_save", "on", on));
    ctrl.apply(on);
    ctrl.tick();
    ASSERT_EQ(bs.strategy(), BatterySaver::BSAVE_NATIVE);
    uint32_t writes = FakeInverterBus::fc16Count;
    for (int i = 0; i < 5; i++) {
        ctrl.apply(on);
        ctrl.tick();
    }
    EXPECT_EQ(bs.strategy(), BatterySaver::BSAVE_NATIVE);
    EXPECT_EQ(FakeInverterBus::fc16Count, writes);
}

TEST(Integration, RestoreRejectsUnknownStoredMode) {
    FakeInverterBus::reset();
    Modbus mb;
    Inverter inv(mb);
    BatterySaver bs(inv);
    EEConfig cfg;
    cfg.begin();
    cfg.setMode("chargeX");
    ModeController ctrl(inv, bs, cfg);
    ctrl.restore();
    EXPECT_EQ(ctrl.mode(), Mode::Auto);
}

TEST(Integration, LinkRecoveryReassertsPassiveRangeOnce) {
    FakeInverterBus::reset();
    Modbus mb;
    Inverter inv(mb);
    BatterySaver bs(inv);
    EEConfig cfg;
    cfg.begin();
    ModeController ctrl(inv, bs, cfg);

    ASSERT_TRUE(inv.pollStep());   // link up (POLL_GRID)
    ctrl.setAuto(8000);
    ASSERT_EQ(FakeInverterBus::fc16Count, 1u);

    // Advance to POLL_BATT and drop the RS485 bus so Inverter enters _error
    inv.pollStep();                // POLL_PV
    Serial.onWrite = nullptr;      // inverter stops replying (reboot / sleep)
    EXPECT_FALSE(inv.pollStep());  // POLL_BATT fails -> _error = true
    EXPECT_TRUE(inv.hasError());

    // Inverter returns; recovery invalidates write cache so tick re-applies once
    Serial.onWrite = &FakeInverterBus::onMasterTx;
    ASSERT_TRUE(inv.pollStep());
    EXPECT_FALSE(inv.hasError());
    ctrl.tick();
    EXPECT_EQ(FakeInverterBus::fc16Count, 2u);
    EXPECT_EQ(FakeInverterBus::lastMinWritten, -8000);
    EXPECT_EQ(FakeInverterBus::lastMaxWritten,  8000);

    // Steady state after recovery produces no further writes
    ctrl.tick();
    EXPECT_EQ(FakeInverterBus::fc16Count, 2u);
}

TEST(Integration, ModeControllerClampsDirectSetterInvariants) {
    FakeInverterBus::reset();
    Modbus mb;
    Inverter inv(mb);
    BatterySaver bs(inv);
    EEConfig cfg;
    cfg.begin();
    ModeController ctrl(inv, bs, cfg);
    ASSERT_TRUE(inv.pollStep());

    ctrl.setCharge(99999);
    EXPECT_EQ(ctrl.chargePower(), BSAVE_MAX_POWER);
    ctrl.setCharge(-99999);
    EXPECT_EQ(ctrl.chargePower(), -BSAVE_MAX_POWER);
    ctrl.setAuto(10);
    EXPECT_EQ(ctrl.autoLimit(), AUTO_LIMIT_MIN);
    ctrl.setAuto(99999);
    EXPECT_EQ(ctrl.autoLimit(), BSAVE_MAX_POWER);
}

TEST(Integration, ModbusWriteMultipleRejectsMalformedPayload) {
    FakeInverterBus::reset();
    Modbus mb;
    uint8_t buf[4] = {0, 0, 0, 0};
    EXPECT_FALSE(mb.writeMultiple(MODBUS_SLAVE_ID, REG_PASSIVE_CTRL, 2, nullptr, 4));
    EXPECT_FALSE(mb.writeMultiple(MODBUS_SLAVE_ID, REG_PASSIVE_CTRL, 0, buf, 0));
    EXPECT_FALSE(mb.writeMultiple(MODBUS_SLAVE_ID, REG_PASSIVE_CTRL, 2, buf, 3));
    EXPECT_EQ(Serial.writeCalls, 0u);
}

TEST(Integration, SocRangeHoldsForEpsAndRechargesOnlyIfSocDropsToMin) {
    FakeInverterBus::reset();
    FakeInverterBus::batterySoc = 75;
    Modbus mb;
    Inverter inv(mb);
    BatterySaver bs(inv);
    EEConfig cfg;
    cfg.begin();
    ModeController ctrl(inv, bs, cfg);

    ctrl.setMode(Mode::BatterySaver);

    // Tick 1 (POLL_GRID only): BLOCK_BATT not read yet -> holds EPS [0, max], never falsely tops up
    ASSERT_TRUE(inv.pollStep());
    ctrl.tick();
    EXPECT_EQ(bs.socPhase(), BSAVE_SOC_HOLD);
    EXPECT_STREQ(bs.strategyName(), "native");
    EXPECT_EQ(FakeInverterBus::fc16Count, 1u);
    EXPECT_EQ(FakeInverterBus::lastMinWritten, 0);
    EXPECT_EQ(FakeInverterBus::lastMaxWritten, BSAVE_MAX_POWER);

    // Complete fast cycle (POLL_PV, POLL_BATT -> SOC 75% > 60%): stays HOLD [0, max], zero extra writes
    ASSERT_TRUE(inv.pollStep());
    ASSERT_TRUE(inv.pollStep());
    ctrl.tick();
    EXPECT_EQ(bs.socPhase(), BSAVE_SOC_HOLD);
    EXPECT_STREQ(bs.strategyName(), "native");
    EXPECT_EQ(FakeInverterBus::fc16Count, 1u);
    EXPECT_EQ(FakeInverterBus::lastMinWritten, 0);
    EXPECT_EQ(FakeInverterBus::lastMaxWritten, BSAVE_MAX_POWER);

    // Helper: advance through a full poll cycle so POLL_BATT refreshes SOC
    auto pollBatt = [&]() {
        for (int i = 0; i < 8; i++) {
            fakeClock().now += 1000;
            inv.pollStep();
        }
        ctrl.tick();
    };

    // SOC drifts to 61% on its own: still holds [0, max] (never discharges), zero new writes
    FakeInverterBus::batterySoc = 61;
    pollBatt();
    EXPECT_EQ(bs.socPhase(), BSAVE_SOC_HOLD);
    EXPECT_EQ(FakeInverterBus::fc16Count, 1u);

    // SOC drops to 60%: latches RECHARGE -> writes [+2000, +20000] once
    FakeInverterBus::batterySoc = 60;
    pollBatt();
    EXPECT_EQ(bs.socPhase(), BSAVE_SOC_RECHARGE);
    EXPECT_STREQ(bs.strategyName(), "topup");
    EXPECT_EQ(bs.targetPower(), BSAVE_TOPUP_POWER_DEFAULT);
    EXPECT_EQ(FakeInverterBus::fc16Count, 2u);
    EXPECT_EQ(FakeInverterBus::lastMinWritten, BSAVE_TOPUP_POWER_DEFAULT);
    EXPECT_EQ(FakeInverterBus::lastMaxWritten, BSAVE_MAX_POWER);

    // Climbing through 70% and 84%: stays latched in RECHARGE, zero writes
    FakeInverterBus::batterySoc = 70;
    pollBatt();
    FakeInverterBus::batterySoc = 84;
    pollBatt();
    EXPECT_EQ(bs.socPhase(), BSAVE_SOC_RECHARGE);
    EXPECT_EQ(FakeInverterBus::fc16Count, 2u);

    // SOC reaches 85%: returns to EPS HOLD -> writes [0, +20000] once (NOT negative discharge!)
    FakeInverterBus::batterySoc = 85;
    pollBatt();
    EXPECT_EQ(bs.socPhase(), BSAVE_SOC_HOLD);
    EXPECT_STREQ(bs.strategyName(), "native");
    EXPECT_EQ(FakeInverterBus::fc16Count, 3u);
    EXPECT_EQ(FakeInverterBus::lastMinWritten, 0);
    EXPECT_EQ(FakeInverterBus::lastMaxWritten, BSAVE_MAX_POWER);

    // Dips back to 80%: hysteresis keeps HOLD with zero writes
    FakeInverterBus::batterySoc = 80;
    pollBatt();
    EXPECT_EQ(bs.socPhase(), BSAVE_SOC_HOLD);
    EXPECT_EQ(FakeInverterBus::fc16Count, 3u);
}

TEST(Integration, SocRangeTopupFallsBackToSymmetricChargeWhenRejected) {
    FakeInverterBus::reset();
    FakeInverterBus::allowNativeWindow = false;
    FakeInverterBus::batterySoc = 58;
    Modbus mb;
    Inverter inv(mb);
    BatterySaver bs(inv);
    EEConfig cfg;
    cfg.begin();
    ModeController ctrl(inv, bs, cfg);

    ctrl.setMode(Mode::BatterySaver);
    ASSERT_TRUE(inv.pollStep());   // GRID
    ASSERT_TRUE(inv.pollStep());   // PV
    ASSERT_TRUE(inv.pollStep());   // BATT (SOC 58%)
    ctrl.tick();

    EXPECT_EQ(bs.socPhase(), BSAVE_SOC_RECHARGE);
    EXPECT_EQ(FakeInverterBus::lastMinWritten, BSAVE_TOPUP_POWER_DEFAULT);
    EXPECT_EQ(FakeInverterBus::lastMaxWritten, BSAVE_TOPUP_POWER_DEFAULT);
}

TEST(Integration, SocRangeCommandsPersistAndRetriggerRecharge) {
    FakeInverterBus::reset();
    FakeInverterBus::batterySoc = 61;
    Modbus mb;
    Inverter inv(mb);
    BatterySaver bs(inv);
    EEConfig cfg;
    cfg.begin();
    ModeController ctrl(inv, bs, cfg);

    ctrl.setMode(Mode::BatterySaver);
    ASSERT_TRUE(inv.pollStep());
    ASSERT_TRUE(inv.pollStep());
    ASSERT_TRUE(inv.pollStep());
    ctrl.tick();
    ASSERT_EQ(bs.socPhase(), BSAVE_SOC_HOLD);    // 61% > 60%: holds EPS [0, max]
    EXPECT_EQ(FakeInverterBus::lastMinWritten, 0);

    // Raising soc_min to 65% and topup_power to 3000 W persists and triggers recharge
    Command c;
    ASSERT_TRUE(parseCommand("soc_min", "65", c));     ctrl.apply(c);
    ASSERT_TRUE(parseCommand("soc_max", "90", c));     ctrl.apply(c);
    ASSERT_TRUE(parseCommand("topup_power", "3000", c)); ctrl.apply(c);
    EXPECT_EQ(cfg.bsaveSocMin(), 65u);
    EXPECT_EQ(cfg.bsaveSocMax(), 90u);
    EXPECT_EQ(cfg.bsaveTopupW(), 3000);

    ctrl.tick();
    EXPECT_EQ(bs.socPhase(), BSAVE_SOC_RECHARGE);
    EXPECT_EQ(FakeInverterBus::lastMinWritten, 3000);
    EXPECT_EQ(FakeInverterBus::lastMaxWritten, BSAVE_MAX_POWER);
}

TEST(Integration, StateJsonSuppliesEveryWebUiField) {
    FakeInverterBus::reset();
    FakeInverterBus::batterySoc = 60;
    FakeInverterBus::battPowerW = 2000;
    FakeInverterBus::faultWord2 = (uint16_t)(1u << 9);  // ID042
    Modbus mb;
    Inverter inv(mb);
    BatterySaver bs(inv);
    EEConfig cfg;
    cfg.begin();
    ModeController ctrl(inv, bs, cfg);

    ctrl.setMode(Mode::BatterySaver);
    for (int i = 0; i < 8; i++) inv.pollStep();
    ctrl.tick();

    LinkStatus link;
    link.wifiOk = true;
    link.mqttOk = true;
    link.uptimeMs = 123456;
    link.freeHeap = 30000;
    link.maxBlock = 24000;
    link.heapFrag = 12;
    link.battCapWh = 15000;

    JsonDocument doc;
    fillStateJson(doc, inv, bs, ctrl, link);

    static const char* const REQUIRED_KEYS[] = {
        "serial_number", "firmware", "modbus_ok", "passive_mode_ok", "mqtt_ok",
        "working_mode", "working_mode_name", "run_state_name", "data_fresh",
        "mode", "bsave_strategy", "bsave_soc_min", "bsave_soc_max",
        "bsave_topup_w", "bsave_soc_phase", "battery_save_target",
        "charge_power", "auto_limit", "batt_cap_wh", "batt_cap_ah", "batt_eta_min", "batt_eta_soc",
        "eps_runtime_min", "eps_usable_kwh", "conv_eff", "voltage_spread_v",
        "pv_total", "pv1_voltage", "pv1_current", "pv1_power",
        "pv2_voltage", "pv2_current", "pv2_power", "pv_insulation",
        "grid_power", "grid_power_l1", "grid_power_l2", "grid_power_l3", "phase_imbalance_w",
        "grid_voltage", "grid_voltage_l2", "grid_voltage_l3",
        "grid_current_l1", "grid_current_l2", "grid_current_l3", "grid_freq",
        "load_power", "inverter_power", "inverter_self_w", "self_sufficiency",
        "fault_id", "fault_count",
        "batt_power", "batt_voltage", "batt_current", "batt_soc", "batt_soh", "batt_temp", "batt_cycles",
        "batt2_power", "batt2_voltage", "batt2_current", "batt2_soc", "batt2_soh", "batt2_temp", "batt2_cycles",
        "today_gen", "today_use", "today_imp", "today_exp", "today_chg", "today_dis",
        "inverter_temp", "heatsink_temp", "uptime", "free_heap", "max_free_block",
        "heap_frag", "passive_timeout_s", "timeout_action", "keepalive_s"
    };
    for (const char* key : REQUIRED_KEYS) {
        EXPECT_FALSE(doc[key].isNull()) << "Missing /json key: " << key;
    }
    EXPECT_STREQ(doc["mode"], "battery_saver");
    EXPECT_STREQ(doc["bsave_strategy"], "topup");
    EXPECT_EQ(doc["batt_cap_wh"].as<uint32_t>(), 15000u);
    EXPECT_EQ(doc["batt_eta_soc"].as<int>(), 85);
    EXPECT_EQ(doc["batt_eta_min"].as<int>(), 113);  // 25% of 15 kWh at 2000 W = 112.5 -> 113 min
    EXPECT_NEAR(inv.data().gridCurrentL1, 12.34f, 0.005f);
    EXPECT_NEAR(inv.data().gridCurrentL2,  5.67f, 0.005f);
    EXPECT_NEAR(inv.data().gridCurrentL3,  8.90f, 0.005f);
    std::string wire;
    serializeJson(doc, wire);
    EXPECT_NE(wire.find("\"grid_current_l1\":12.34"), std::string::npos);
    EXPECT_NE(wire.find("\"grid_current_l2\":5.67"),  std::string::npos);
    EXPECT_NE(wire.find("\"grid_current_l3\":8.90"),  std::string::npos);
    EXPECT_EQ(doc["grid_power_l1"].as<int32_t>(), -1400);
    EXPECT_EQ(doc["grid_power_l2"].as<int32_t>(),  -300);
    EXPECT_EQ(doc["grid_power_l3"].as<int32_t>(),  -200);
    EXPECT_EQ(doc["phase_imbalance_w"].as<int32_t>(), 1200);
    EXPECT_NE(wire.find("\"voltage_spread_v\":2.5"), std::string::npos);
    EXPECT_NE(wire.find("\"conv_eff\":95.2"), std::string::npos);
    EXPECT_EQ(doc["pv_insulation"].as<uint16_t>(), 1250u);
    EXPECT_EQ(doc["fault_id"].as<uint16_t>(), 42u);
    EXPECT_EQ(doc["fault_count"].as<uint8_t>(), 1u);
    EXPECT_EQ(doc["eps_runtime_min"].as<int>(), 300);   // (60-10)% of 15 kWh = 7.5 kWh / 1.5 kW = 300 min
    EXPECT_NE(wire.find("\"eps_usable_kwh\":7.5"), std::string::npos);

    // Older firmware rejecting 40-reg SYS block (0x0404..0x042B) falls back to 23-reg SYS block cleanly
    FakeInverterBus::reset();
    FakeInverterBus::rejectSysExt = true;
    FakeInverterBus::faultWord2   = (uint16_t)(1u << 9);
    Inverter invFallback(mb);
    for (int i = 0; i < 8; i++) invFallback.pollStep();
    EXPECT_FALSE(invFallback.hasError());
    EXPECT_EQ(invFallback.data().faultId, 42u);
    EXPECT_EQ(invFallback.data().pvInsulationKohm, 0u);
}

TEST(Integration, AutoBatteryCapacityFromInverterDrivesEta) {
    FakeInverterBus::reset();
    FakeInverterBus::battVoltageDeciV = 2880;   // 288.0 V (Pylontech Force H2 3-module)
    FakeInverterBus::battCapAh066B    = 37;     // 37 Ah -> 10,656 Wh
    FakeInverterBus::battProto        = 1;      // Pylontech
    FakeInverterBus::batterySoc       = 60;
    FakeInverterBus::battPowerW       = 2000;

    Modbus mb;
    Inverter inv(mb);
    BatterySaver bs(inv);
    EEConfig cfg;
    cfg.begin();
    ModeController ctrl(inv, bs, cfg);

    ASSERT_TRUE(inv.readBatteryCapacity());
    EXPECT_EQ(inv.battCapAh(), 37u);
    EXPECT_EQ(inv.battProto(), 1u);

    ctrl.setMode(Mode::BatterySaver);
    for (int i = 0; i < 8; i++) inv.pollStep();
    ctrl.tick();

    LinkStatus link;
    link.battCapWh = 0;   // auto-detect from inverter
    JsonDocument doc;
    fillStateJson(doc, inv, bs, ctrl, link);
    EXPECT_EQ(doc["batt_cap_ah"].as<uint16_t>(), 37u);
    EXPECT_EQ(doc["batt_cap_wh"].as<uint32_t>(), 10656u);
    EXPECT_EQ(doc["batt_eta_soc"].as<int>(), 85);
    EXPECT_EQ(doc["batt_eta_min"].as<int>(), 80);   // 25% of 10,656 Wh = 2664 Wh / 2000 W = 79.92 -> 80 min

    // Pre-V12 inverter rejecting 0x066B: disables future probes cleanly (no spam, ETA stays hidden)
    FakeInverterBus::reset();
    FakeInverterBus::reject066B = true;
    Inverter invOld(mb);
    ASSERT_TRUE(invOld.pollStep());   // mark link online (_error == false)
    uint32_t txBefore = Serial.writeCalls;
    EXPECT_FALSE(invOld.readBatteryCapacity());
    EXPECT_EQ(invOld.battCapAh(), 0u);
    uint32_t txAfterFirst = Serial.writeCalls;
    EXPECT_GT(txAfterFirst, txBefore);
    // Second call must not touch the bus again
    EXPECT_FALSE(invOld.readBatteryCapacity());
    EXPECT_EQ(Serial.writeCalls, txAfterFirst);
}
