#include <gtest/gtest.h>
#include "control/SaverAlgorithm.h"
#include "inverter/Derived.h"

static constexpr int32_t MIN_DELTA = 100;
static constexpr uint32_t KEEPALIVE = 45000;
static constexpr uint32_t LAPSE = 600000;

TEST(SaverAccumulate, ClampsToZero) {
    EXPECT_EQ(saverAccumulateTarget(500, -800, 20000), 0);
}

TEST(SaverAccumulate, ClampsToMax) {
    EXPECT_EQ(saverAccumulateTarget(19900, 500, 20000), 20000);
}

TEST(SaverAccumulate, AccumulatesExport) {
    EXPECT_EQ(saverAccumulateTarget(1000, 250, 20000), 1250);
}

TEST(SaverShouldSend, FirstCycleAfterEnable) {
    // lastSentTarget = -1 sentinel: zero crossing (0 vs -1) must send 0 W
    EXPECT_TRUE(saverShouldSend(0, -1, 3000, 0, true, 3000, MIN_DELTA, KEEPALIVE, LAPSE));
}

TEST(SaverShouldSend, SmallDriftSuppressed) {
    // target 1000 → 1050: below 100 W hysteresis, keep-alive not due
    EXPECT_FALSE(saverShouldSend(1050, 1000, 100000, 90000, false, 0, MIN_DELTA, KEEPALIVE, LAPSE));
}

TEST(SaverShouldSend, DriftBeyondHysteresisSends) {
    EXPECT_TRUE(saverShouldSend(1150, 1000, 100000, 90000, false, 0, MIN_DELTA, KEEPALIVE, LAPSE));
}

TEST(SaverShouldSend, NegativeDriftBeyondHysteresisSends) {
    EXPECT_TRUE(saverShouldSend(850, 1000, 100000, 90000, false, 0, MIN_DELTA, KEEPALIVE, LAPSE));
}

TEST(SaverShouldSend, ZeroCrossingDownAlwaysSends) {
    // any transition to exactly 0 W matters (stops charging)
    EXPECT_TRUE(saverShouldSend(0, 50, 100000, 90000, true, 100000, MIN_DELTA, KEEPALIVE, LAPSE));
}

TEST(SaverShouldSend, ZeroCrossingUpAlwaysSends) {
    EXPECT_TRUE(saverShouldSend(50, 0, 100000, 90000, false, 0, MIN_DELTA, KEEPALIVE, LAPSE));
}

TEST(SaverShouldSend, KeepaliveResendsUnchangedTarget) {
    EXPECT_TRUE(saverShouldSend(1000, 1000, 200000, 150000, false, 0, MIN_DELTA, KEEPALIVE, LAPSE));
}

TEST(SaverShouldSend, IdleLapseStopsAllWritesAtZero) {
    // 10+ min at 0 W: no keep-alive, no writes at all (night-time)
    EXPECT_FALSE(saverShouldSend(0, 0, 800000, 700000, true, 100000, MIN_DELTA, KEEPALIVE, LAPSE));
}

TEST(SaverShouldSend, WithinLapseWindowKeepaliveStillRuns) {
    EXPECT_TRUE(saverShouldSend(0, 0, 300000, 200000, true, 100000, MIN_DELTA, KEEPALIVE, LAPSE));
}

TEST(SaverShouldSend, MillisWraparoundKeepalive) {
    // lastSent just before wrap, now after wrap — 50 s elapsed
    EXPECT_TRUE(saverShouldSend(1000, 1000, 5000, UINT32_MAX - 40000, false, 0, MIN_DELTA, KEEPALIVE, LAPSE));
}

// millis() returns 0 at boot and again every 49.7 days. A zeroStart of 0 with
// timing active must still suppress writes, which the old "zeroStart != 0"
// sentinel could not express.
TEST(SaverShouldSend, IdleLapseWorksWhenZeroStartIsZero) {
    EXPECT_FALSE(saverShouldSend(0, 0, LAPSE + 1000, LAPSE, true, 0,
                                 MIN_DELTA, KEEPALIVE, LAPSE));
}

// Same instant, but nothing is being timed: keep-alive must still run.
TEST(SaverShouldSend, ZeroStartZeroWithoutTimingStillKeepalives) {
    const uint32_t now = LAPSE + 1000;
    EXPECT_TRUE(saverShouldSend(0, 0, now, now - KEEPALIVE - 1, false, 0,
                                MIN_DELTA, KEEPALIVE, LAPSE));
}

// Idle window spanning the wraparound must not restart the lapse timer.
TEST(SaverShouldSend, IdleLapseSpansMillisWraparound) {
    EXPECT_FALSE(saverShouldSend(0, 0, 5000, UINT32_MAX - 600000, true,
                                 UINT32_MAX - 600000,
                                 MIN_DELTA, KEEPALIVE, LAPSE));
}

// Keep-alive disabled (inverter passive timeout == 0): a steady target must
// produce no writes at all, however long it runs.
TEST(SaverShouldSend, KeepaliveZeroSuppressesPeriodicResend) {
    EXPECT_FALSE(saverShouldSend(1000, 1000, 3600UL * 1000, 0, false, 0,
                                 MIN_DELTA, 0, LAPSE));
    EXPECT_FALSE(saverShouldSend(1000, 1000, UINT32_MAX, 0, false, 0,
                                 MIN_DELTA, 0, LAPSE));
}

// Real changes and zero crossings are still written with keep-alive disabled.
TEST(SaverShouldSend, KeepaliveZeroStillSendsOnChange) {
    EXPECT_TRUE(saverShouldSend(1200, 1000, 100000, 0, false, 0,
                                MIN_DELTA, 0, LAPSE));
    EXPECT_TRUE(saverShouldSend(0, 1000, 100000, 0, false, 0,
                                MIN_DELTA, 0, LAPSE));
}

// A single sensor reading (same sampleSeq) must never be integrated twice when
// BatterySaver::update() runs between sensor polls.
TEST(SaverIntegrateSample, IntegratesEachSampleAtMostOnce) {
    uint32_t lastSeq = 0;
    int32_t target = 1000;
    // Sample #1 (+300 W export) arrives
    target = saverIntegrateSample(target, 300, 20000, 1, lastSeq);
    EXPECT_EQ(target, 1300);
    EXPECT_EQ(lastSeq, 1u);
    // update() called again before next sensor read -> no double count
    target = saverIntegrateSample(target, 300, 20000, 1, lastSeq);
    EXPECT_EQ(target, 1300);
    // Sample #2 (+200 W export) arrives -> integrated once
    target = saverIntegrateSample(target, 200, 20000, 2, lastSeq);
    EXPECT_EQ(target, 1500);
    EXPECT_EQ(lastSeq, 2u);
}

TEST(SaverIntegrateSample, IgnoresUninitializedSampleZero) {
    uint32_t lastSeq = 0;
    EXPECT_EQ(saverIntegrateSample(500, 400, 20000, 0, lastSeq), 500);
    EXPECT_EQ(lastSeq, 0u);
}

TEST(NativeWindowCheck, DetectsUncommandedDischargeAndIgnoredSurplus) {
    // Healthy: grid near 0, battery charging 1500 W at 60% SOC
    EXPECT_FALSE(saverNativeWindowViolated(40, 1500, 60, 20000, 100));
    // Violation 1: discharging > 300 W despite Blo = 0
    EXPECT_TRUE(saverNativeWindowViolated(0, -450, 60, 20000, 100));
    // Violation 2: exporting 600 W while SOC < 95% and battery not charging
    EXPECT_TRUE(saverNativeWindowViolated(600, 0, 60, 20000, 100));
    // Not a violation when battery is already nearly full (SOC >= 95%)
    EXPECT_FALSE(saverNativeWindowViolated(600, 0, 96, 20000, 100));
}

TEST(NativeWindowCheck, FallbackRequiresConsecutiveSampleViolations) {
    uint32_t lastSeq = 0;
    uint8_t streak = 0;
    for (uint32_t seq = 1; seq < BSAVE_NATIVE_FAIL_STREAK; seq++) {
        EXPECT_FALSE(saverNativeShouldFallback(600, 0, 60, 20000, 100,
                                               seq, lastSeq, streak));
    }
    // Same sampleSeq repeated must not advance streak
    EXPECT_FALSE(saverNativeShouldFallback(600, 0, 60, 20000, 100,
                                           BSAVE_NATIVE_FAIL_STREAK - 1,
                                           lastSeq, streak));
    // 10th fresh violating sample triggers fallback to Option B
    EXPECT_TRUE(saverNativeShouldFallback(600, 0, 60, 20000, 100,
                                          BSAVE_NATIVE_FAIL_STREAK,
                                          lastSeq, streak));
}

TEST(SaverHelpers, EffectiveBatteryPowerAndSocHandleSingleAndDualPacks) {
    EXPECT_EQ(saverEffectiveBattPower(1200, 0), 1200);
    EXPECT_EQ(saverEffectiveBattPower(1200, 800), 2000);
    EXPECT_EQ(saverEffectiveBattSoc(61, 0), 61u);
    EXPECT_EQ(saverEffectiveBattSoc(0, 61), 61u);
    EXPECT_EQ(saverEffectiveBattSoc(60, 80), 70u);
    EXPECT_EQ(saverEffectiveBattSoc(0, 0), 0u);
}

TEST(SaverHelpers, ZeroTimerLatchesStartAndClearsOnNonZero) {
    bool timing = false;
    uint32_t start = 999;
    saverUpdateZeroTimer(0, 0, timing, start);
    EXPECT_TRUE(timing);
    EXPECT_EQ(start, 0u);

    saverUpdateZeroTimer(0, 5000, timing, start);
    EXPECT_TRUE(timing);
    EXPECT_EQ(start, 0u);   // keeps original latch time

    saverUpdateZeroTimer(250, 6000, timing, start);
    EXPECT_FALSE(timing);
}

TEST(SaverSocRange, NormalizeClampsAndEnforcesHysteresis) {
    uint8_t lo = 0, hi = 85;
    saverNormalizeSocRange(lo, hi);
    EXPECT_EQ(lo, 0u);
    EXPECT_EQ(hi, 85u);

    lo = 60; hi = 60;
    saverNormalizeSocRange(lo, hi);
    EXPECT_EQ(lo, 60u);
    EXPECT_EQ(hi, 65u);   // minimum 5% hysteresis

    lo = 99; hi = 120;
    saverNormalizeSocRange(lo, hi);
    EXPECT_EQ(lo, (uint8_t)BSAVE_SOC_MIN_MAX);
    EXPECT_EQ(hi, 100u);
}

TEST(SaverSocRange, HysteresisCycleHoldsAboveMinThenRechargesToMax) {
    SaverSocPhase p = BSAVE_SOC_HOLD;
    p = saverStepSocPhase(p, true, 75, 60, 85); EXPECT_EQ(p, BSAVE_SOC_HOLD);
    p = saverStepSocPhase(p, true, 61, 60, 85); EXPECT_EQ(p, BSAVE_SOC_HOLD);
    p = saverStepSocPhase(p, true, 60, 60, 85); EXPECT_EQ(p, BSAVE_SOC_RECHARGE);
    p = saverStepSocPhase(p, true, 61, 60, 85); EXPECT_EQ(p, BSAVE_SOC_RECHARGE);
    p = saverStepSocPhase(p, true, 84, 60, 85); EXPECT_EQ(p, BSAVE_SOC_RECHARGE);
    p = saverStepSocPhase(p, true, 85, 60, 85); EXPECT_EQ(p, BSAVE_SOC_HOLD);
    p = saverStepSocPhase(p, true, 84, 60, 85); EXPECT_EQ(p, BSAVE_SOC_HOLD);
    p = saverStepSocPhase(p, true, 59, 60, 85); EXPECT_EQ(p, BSAVE_SOC_RECHARGE);
}

TEST(SaverSocRange, IgnoresStaleZeroSocBeforeBatteryBlockValid) {
    EXPECT_EQ(saverStepSocPhase(BSAVE_SOC_HOLD, false, 0, 60, 85), BSAVE_SOC_HOLD);
    EXPECT_EQ(saverStepSocPhase(BSAVE_SOC_RECHARGE, false, 100, 60, 85), BSAVE_SOC_RECHARGE);
    EXPECT_EQ(saverStepSocPhase(BSAVE_SOC_RECHARGE, true, 50, 0, 85), BSAVE_SOC_HOLD);
}

TEST(BatteryEta, ChargingAndDischargingTargets) {
    // 15 kWh pack, top-up recharging 60% -> 85% at +2000 W => 3750 Wh / 2000 W = 112.5 -> 113 min
    BatteryEta e = computeBatteryEta(60, 2000, 15000, true, 85);
    EXPECT_EQ(e.minutes, 113);
    EXPECT_EQ(e.targetSoc, 85u);
    EXPECT_TRUE(e.charging);

    // Solar charging while holding (not in grid top-up) -> time to 100%
    e = computeBatteryEta(75, 1500, 15000, false, 85);
    EXPECT_EQ(e.minutes, 150);
    EXPECT_EQ(e.targetSoc, 100u);
    EXPECT_TRUE(e.charging);

    // Already >= socMax while charging -> time to 100%
    e = computeBatteryEta(90, 1500, 15000, true, 85);
    EXPECT_EQ(e.minutes, 60);
    EXPECT_EQ(e.targetSoc, 100u);

    // Discharging (e.g. Auto / EPS off-grid) -> time to 0%
    e = computeBatteryEta(50, -1500, 15000, false, 85);
    EXPECT_EQ(e.minutes, 300);
    EXPECT_EQ(e.targetSoc, 0u);
    EXPECT_FALSE(e.charging);
}

TEST(BatteryEta, GuardsIdleAndUnsetCapacity) {
    EXPECT_EQ(computeBatteryEta(60, 2000, 0, true, 85).minutes, -1);
    EXPECT_EQ(computeBatteryEta(60, 40, 15000, true, 85).minutes, -1);
    EXPECT_EQ(computeBatteryEta(60, -40, 15000, true, 85).minutes, -1);
    EXPECT_EQ(computeBatteryEta(100, 2000, 15000, false, 85).minutes, -1);
    EXPECT_EQ(computeBatteryEta(0, -2000, 15000, false, 85).minutes, -1);
}

TEST(BatteryCapResolve, AutoDerivesForPylontechForceH2AndBts5kWithManualOverride) {
    // Pylontech Force H2 (proto=1, series HV, 37 Ah): 2/3/4 modules at 192/288/384 V
    EXPECT_EQ(resolveBatteryCapWh(0, 37, 1, 192.0f, 100), 7104u);
    EXPECT_EQ(resolveBatteryCapWh(0, 37, 1, 288.0f, 100), 10656u);
    EXPECT_EQ(resolveBatteryCapWh(0, 37, 1, 384.0f, 100), 14208u);
    // SOH scales auto capacity when in valid range
    EXPECT_EQ(resolveBatteryCapWh(0, 37, 1, 384.0f, 95), 13498u);

    // Sofar BTS 5K (proto=11): BDU bus is ~400 V, Ah is rated at 51.2 V/module
    EXPECT_EQ(resolveBatteryCapWh(0, 300, BATT_PROTO_BTS5K, 400.0f, 100), 15360u);

    // Manual override always wins over inverter Ah
    EXPECT_EQ(resolveBatteryCapWh(14200, 37, 1, 384.0f, 95), 14200u);

    // Missing voltage or bogus Ah returns 0
    EXPECT_EQ(resolveBatteryCapWh(0, 37, 1, 0.0f, 100), 0u);
    EXPECT_EQ(resolveBatteryCapWh(0, 0, 1, 384.0f, 100), 0u);
    EXPECT_EQ(resolveBatteryCapWh(0, 0xFFFF, 1, 384.0f, 100), 0u);
}

TEST(DerivedMetrics, ConversionEfficiencyPhaseImbalanceFaultsAndEpsBackup) {
    // Solar -> AC: 5000 W in, 4850 W out => 97.0%
    EXPECT_NEAR(computeConversionEfficiencyPct(5000, 0, 4850), 97.0f, 0.05f);
    // Grid -> Battery top-up: 2100 W AC in, 2000 W batt out => 95.24%
    EXPECT_NEAR(computeConversionEfficiencyPct(0, 2000, -2100), 95.24f, 0.05f);
    // Idle (< 300 W) => 0% (hidden)
    EXPECT_FLOAT_EQ(computeConversionEfficiencyPct(0, 0, -90), 0.0f);

    // Phase imbalance & voltage spread (single-phase guard)
    EXPECT_EQ(computePhaseImbalanceW(-1400, -300, -200), 1200);
    EXPECT_NEAR(computeVoltageSpreadV(232.0f, 234.5f, 233.0f), 2.5f, 0.01f);
    EXPECT_FLOAT_EQ(computeVoltageSpreadV(232.0f, 0.0f, 0.0f), 0.0f);

    // Active fault bitfield decoder (0x0405..0x0410 -> ID001..ID192)
    uint16_t regs[12] = {};
    uint8_t cnt = 99;
    EXPECT_EQ(decodeActiveFaults(regs, 12, cnt), 0u);
    EXPECT_EQ(cnt, 0u);
    // ID042 = reg index 2 (0x0407), bit 9 (2*16 + 9 + 1 = 42)
    regs[2] = (uint16_t)(1u << 9);
    EXPECT_EQ(decodeActiveFaults(regs, 12, cnt), 42u);
    EXPECT_EQ(cnt, 1u);
    // Add ID001 (reg 0 bit 0) -> lowest is 1, count is 2
    regs[0] = 1u;
    EXPECT_EQ(decodeActiveFaults(regs, 12, cnt), 1u);
    EXPECT_EQ(cnt, 2u);

    // EPS backup runtime (10% bottom reserve floor)
    EpsBackup eps = computeEpsBackup(75, 1000, 15000);
    EXPECT_NEAR(eps.usableKwh, 9.75f, 0.01f);
    EXPECT_EQ(eps.minutes, 585);
    // Unset capacity -> unavailable
    EXPECT_EQ(computeEpsBackup(75, 1000, 0).minutes, -1);
    // Low/zero load -> runtime hidden, usable kWh still reported
    eps = computeEpsBackup(75, 20, 15000);
    EXPECT_EQ(eps.minutes, -1);
    EXPECT_NEAR(eps.usableKwh, 9.75f, 0.01f);
    // At or below 10% floor -> 0 min, 0 kWh
    eps = computeEpsBackup(10, 1000, 15000);
    EXPECT_EQ(eps.minutes, 0);
    EXPECT_FLOAT_EQ(eps.usableKwh, 0.0f);
}
