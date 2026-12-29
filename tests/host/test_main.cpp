// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

// Host tests for the hardware-independent logic (run on the Mac/PC).
//   tests/host/run.sh

#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <initializer_list>

#include "doser/dosing_core.h"
#include "doser/emergency.h"
#include "doser/ramp.h"
#include "doser/tmc2209_proto.h"

static int g_fail = 0;
static int g_checks = 0;
#define CHECK(cond)                                                          \
    do {                                                                     \
        ++g_checks;                                                          \
        if (!(cond)) {                                                       \
            ++g_fail;                                                        \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);    \
        }                                                                    \
    } while (0)

using namespace doser;

static void test_crc_and_datagrams() {
    // Example from the datasheet context / TMCStepper: read access IFCNT, address 0
    uint8_t rd[4];
    tmc::build_read(rd, 0, tmc::reg::IFCNT);
    CHECK(rd[0] == 0x05 && rd[1] == 0x00 && rd[2] == 0x02);
    CHECK(rd[3] == tmc::crc8(rd, 3));
    // Known value: read GCONF address 0 -> CRC 0x48
    tmc::build_read(rd, 0, tmc::reg::GCONF);
    CHECK(rd[3] == 0x48);

    uint8_t wr[8];
    tmc::build_write(wr, 3, tmc::reg::GCONF, 0x000001C0);
    CHECK(wr[1] == 3 && wr[2] == 0x80 && wr[3] == 0 && wr[4] == 0 && wr[5] == 0x01 && wr[6] == 0xC0);
    CHECK(wr[7] == tmc::crc8(wr, 7));

    // build a reply and parse it again
    uint8_t reply[8] = {0x05, 0xFF, tmc::reg::IOIN, 0x21, 0x00, 0x01, 0x40, 0};
    reply[7] = tmc::crc8(reply, 7);
    uint32_t v = 0;
    CHECK(tmc::parse_reply(reply, tmc::reg::IOIN, &v));
    CHECK(v == 0x21000140);
    CHECK((v >> 24) == tmc::kVersion);
    reply[5] ^= 1;  // bit error
    CHECK(!tmc::parse_reply(reply, tmc::reg::IOIN, &v));
    reply[5] ^= 1;
    CHECK(!tmc::parse_reply(reply, tmc::reg::GCONF, &v));  // wrong register
}

static void test_current() {
    // Rsense 0.11 Ω (R110 on the module)
    auto c = tmc::current_scale(600, 0, 110);
    CHECK(c.vsense);
    CHECK(c.run_ma <= 600 && c.run_ma >= 560);
    CHECK(c.freewheel && c.ihold == 0 && c.hold_ma == 0);
    std::printf("  600 mA -> vsense=%d IRUN=%u => %u mA\n", c.vsense, c.irun, c.run_ma);

    auto c2 = tmc::current_scale(1000, 300, 110);
    CHECK(!c2.vsense);  // above ~979 mA only with vsense = 0
    CHECK(c2.run_ma <= 1000 && c2.run_ma > 900);
    CHECK(!c2.freewheel && c2.hold_ma <= 300 && c2.hold_ma > 200);
    std::printf("  1000/300 mA -> vsense=%d IRUN=%u IHOLD=%u => %u/%u mA\n", c2.vsense, c2.irun, c2.ihold,
                c2.run_ma, c2.hold_ma);

    auto c3 = tmc::current_scale(5000, 0, 110);
    CHECK(c3.irun == 31);

    CHECK(tmc::mres_for(16) == 4 && tmc::mres_for(32) == 3 && tmc::mres_for(256) == 0 && tmc::mres_for(1) == 8);
    CHECK(tmc::mres_for(12) == 0xFF);

    tmc::DriverSettings s;
    s.microsteps = 32;
    auto r = tmc::make_regs(s, 110, false);
    CHECK(((r.chopconf >> 24) & 0xF) == 3);
    CHECK(r.chopconf & (1u << 28));  // Interpolation
    CHECK((r.chopconf & 0xF) == 3);  // TOFF
    CHECK(r.gconf & tmc::GCONF_SHAFT);  // forward = clockwise = shaft set
    CHECK(r.gconf & tmc::GCONF_PDN_DISABLE);
    CHECK(r.gconf & tmc::GCONF_MSTEP_REG_SELECT);
    CHECK(!(r.gconf & tmc::GCONF_EN_SPREADCYCLE));
    CHECK(((r.pwmconf >> 20) & 3) == 1);  // freewheel
    CHECK(!(tmc::make_regs(s, 110, true).gconf & tmc::GCONF_SHAFT));
    s.invert = true;
    CHECK(!(tmc::make_regs(s, 110, false).gconf & tmc::GCONF_SHAFT));
    CHECK(tmc::make_regs(s, 110, true).gconf & tmc::GCONF_SHAFT);

    auto d = tmc::decode_drv_status((1u << 31) | (17u << 16) | (1u << 3));
    CHECK(d.stst && d.cs_actual == 17 && d.s2gb && d.short_circuit() && !d.ot);
}

struct SimResult {
    uint32_t steps;
    double seconds;
    uint32_t vmax_seen;
    double max_accel;
};

static SimResult simulate_steps(const RampParams& p) {
    Ramp r;
    r.start(p);
    SimResult s{0, 0, 0, 0};
    // Average the speed over windows of 64 steps: single
    // intervals jump by ±1 µs due to the 1 µs resolution.
    constexpr uint32_t kWin = 64;
    double win_t = 0, last_v = 0, last_t = 0;
    while (true) {
        uint32_t iv = r.next_interval_us();
        if (iv == 0) break;
        ++s.steps;
        s.seconds += iv / 1e6;
        win_t += iv / 1e6;
        if (s.steps % kWin == 0) {
            double v = kWin / win_t;
            double center = s.seconds - win_t / 2;  // middle of window
            if (v > s.vmax_seen) s.vmax_seen = static_cast<uint32_t>(v);
            if (last_v > 0) {
                double a = std::fabs(v - last_v) / (center - last_t);
                if (a > s.max_accel) s.max_accel = a;
            }
            last_v = v;
            last_t = center;
            win_t = 0;
        }
        if (s.steps > 50000000) break;
    }
    return s;
}

// Open coil: only while the motor turns in StealthChop, and only with both signs
static void test_coil_open() {
    constexpr uint32_t kStealth = 1u << 30, kStandstill = 1u << 31, kOla = 1u << 6, kOlb = 1u << 7;
    const auto open = [](uint32_t drv_status, uint32_t pwm_scale) {
        return tmc::coil_open(tmc::decode_drv_status(drv_status), pwm_scale);
    };
    CHECK(open(kStealth | kOla, 255));
    CHECK(open(kStealth | kOlb, 255));
    CHECK(open(kStealth | kOla | kOlb, 255));
    CHECK(open(kStealth | kOla, 0x01FF00FF));  // PWM_SCALE_AUTO in the upper half does not count
    CHECK(!open(kStealth | kOla, 0x01FF00FE));
    CHECK(!open(kStealth | kOla, 212));  // a motor at the largest current and speed
    CHECK(!open(kStealth, 255));
    CHECK(!open(kOla, 255));  // SpreadCycle: no such limit
    CHECK(!open(kStealth | kStandstill | kOla | kOlb, 255));
}

static void test_ramp_steps() {
    // 300 rpm at 3200 µsteps/rev = 16000 steps/s, ramp 32000 steps/s²
    RampParams p{100000, 16000, 1066, 32000};
    auto s = simulate_steps(p);
    CHECK(s.steps == 100000);
    CHECK(s.vmax_seen >= 15900 && s.vmax_seen <= 16100);
    // Analytic: t = s/v + (v - v0)/a  ≈ 6.25 + 0.467 s
    double expect = 100000.0 / 16000 + (16000.0 - 1066) / 32000;
    std::printf("  trapezoid: %u steps in %.3f s (expected ~%.3f s), vmax %u, amax %.0f\n", s.steps, s.seconds,
                expect, s.vmax_seen, s.max_accel);
    CHECK(std::fabs(s.seconds - expect) < 0.05);
    CHECK(s.max_accel < 32000 * 1.3);

    // Triangle: too short for full speed
    auto t = simulate_steps({500, 16000, 1066, 32000});
    CHECK(t.steps == 500);
    CHECK(t.vmax_seen < 16000);

    // minimum dose 0.02 ml ≈ 175 steps
    CHECK(simulate_steps({175, 16000, 1066, 32000}).steps == 175);
    CHECK(simulate_steps({1, 16000, 1066, 32000}).steps == 1);
    CHECK(simulate_steps({0, 16000, 1066, 32000}).steps == 0);

    // Without ramp: constant frequency, exact mean via remainder carry
    auto c = simulate_steps({30000, 3000, 0, 0});
    CHECK(c.steps == 30000);
    CHECK(std::fabs(c.seconds - 10.0) < 0.001);

    // 600 rpm at 32 µsteps = 64000 steps/s
    auto f = simulate_steps({640000, 64000, 2000, 64000});
    CHECK(f.steps == 640000);
    CHECK(f.vmax_seen >= 63000);

    // Very slow (long pauses > 32767 µs are split in the RMT encoder)
    auto sl = simulate_steps({20, 20, 16, 0});
    CHECK(sl.steps == 20);
    CHECK(std::fabs(sl.seconds - 1.0) < 0.001);
}

static void test_ramp_soft_stop() {
    Ramp r;
    r.start({1000000, 16000, 1066, 32000});
    uint32_t n = 0;
    while (n < 50000) {
        if (r.next_interval_us() == 0) break;
        ++n;
    }
    CHECK(r.velocity() >= 15900);
    r.request_stop();
    uint32_t extra = 0;
    while (r.next_interval_us() != 0) ++extra;
    // braking distance (v² - v0²)/2a ≈ 3982 steps
    std::printf("  soft stop after %u steps, braking distance %u\n", n, extra);
    CHECK(extra > 3500 && extra < 4500);
    CHECK(r.done());
    CHECK(r.position() == n + extra);
}

static void test_ramp_velocity_mode() {
    // Simulates the MCPWM channel: 1 ms control tick, position = integral of frequency
    Ramp r;
    const uint32_t total = 50000;
    r.start({total, 16000, 1066, 32000});
    double pos = 0;
    uint32_t v = 1066;
    double t = 0;
    uint32_t v_at_end = 0;
    while (pos < total && t < 30) {
        pos += v * 0.001;
        t += 0.001;
        if (pos >= total) {
            v_at_end = v;
            break;
        }
        v = r.advance(1000, static_cast<uint32_t>(pos));
        CHECK(v > 0);
    }
    std::printf("  tempo mode: target reached after %.3f s, final frequency %u steps/s\n", t, v_at_end);
    CHECK(v_at_end < 2500);  // braking ramp completed before the target
    CHECK(std::fabs(t - (total / 16000.0 + (16000.0 - 1066) / 32000)) < 0.1);
}

static void test_dose_conversion() {
    using namespace dose;
    const uint32_t spr = 3200;  // 200 full steps × 16
    CHECK(ul_to_steps(270, kNominalUlPerRev, spr) == 3200);
    CHECK(ul_to_steps(20, kNominalUlPerRev, spr) == 237);  // 0.02 ml
    CHECK(steps_to_ul(3200, kNominalUlPerRev, spr) == 270);
    CHECK(ul_to_steps(1000000, kNominalUlPerRev, spr) == 11851852);
    CHECK(mrev_to_steps(250, spr) == 800);  // ¼ rev
    CHECK(mrev_to_steps(250, 6400) == 1600);
    CHECK(std::fabs(flow_ml_min(300, kNominalUlPerRev) - 81.0f) < 0.01f);
    // Calibration: 20 ml target with nominal value, collected 18.5 ml
    const uint32_t steps = ul_to_steps(20000, kNominalUlPerRev, spr);
    auto c = calibrate(steps, spr, 18500);
    CHECK(c.ok && std::fabs(c.ul_per_rev - 249.75f) < 0.1f);
    CHECK(ul_to_steps(18500, c.ul_per_rev, spr) == steps);
    // Change microsteps: calibration stays valid
    CHECK(ul_to_steps(18500, c.ul_per_rev, 6400) == 2 * steps);
    CHECK(!calibrate(steps, spr, 1000).ok);      // implausibly small
    CHECK(!calibrate(steps, spr, 400000).ok);    // implausibly large
    CHECK(!calibrate(0, spr, 1000).ok);
    // Retraction: global or per pump
    PumpSettings p;
    Engineering e;
    CHECK(retract_mrev(p, e) == 0);  // factory default: off
    p.retract_mrev = -1;
    CHECK(retract_mrev(p, e) == 250);
    p.retract_mrev = 0;
    CHECK(retract_mrev(p, e) == 0);
    p.retract_mrev = 500;
    CHECK(retract_mrev(p, e) == 500);
    CHECK(validate(e, 600) == nullptr);
    e.tier_rpm[2] = 700;
    CHECK(validate(e, 600) != nullptr);
    e.tier_rpm[2] = 150;  // not ascending
    CHECK(validate(e, 600) != nullptr);
}

// A boost beside the daily limit. The property itself, on random plans and amounts: with what
// room_beside() allows on top of the first dose every planned one still passes the limit, with 1 ul
// more one of them does not.
// More microsteps mean more steps per second for the same speed, and the step clocks have an end
static void test_speeds() {
    CHECK(max_rpm(3200) == 600 && max_rpm(6400) == 600);  // 16 and 32 microsteps: what the pump can do
    CHECK(max_rpm(12800) == 468 && max_rpm(25600) == 234 && max_rpm(51200) == 117);
    CHECK(12800 * 468 / 60 <= kMaxSps && 12800 * 469 / 60 > kMaxSps);
    CHECK(max_rpm(10000) == 600 && max_rpm(10001) == 599 && max_rpm(0) == 600);
    const auto speeds = [](uint16_t slow, uint16_t normal, uint16_t fast) {
        dose::Engineering e;
        e.tier_rpm[0] = slow, e.tier_rpm[1] = normal, e.tier_rpm[2] = fast;
        return e;
    };
    const auto usual = speeds(100, 200, 300), top = speeds(100, 200, 600);
    using dose::speeds_ok;
    CHECK(speeds_ok(usual, 3200, top, 3200) && speeds_ok(top, 3200, top, 6400));
    // higher speeds, or more microsteps
    CHECK(speeds_ok(usual, 12800, speeds(100, 200, 468), 12800) && !speeds_ok(usual, 12800, speeds(100, 200, 469), 12800));
    CHECK(speeds_ok(usual, 3200, usual, 12800) && !speeds_ok(usual, 3200, usual, 25600) && !speeds_ok(top, 3200, top, 12800));
    CHECK(!speeds_ok(usual, 51200, speeds(118, 200, 300), 51200));  // each of them counts
    // saved so before the check: stays and does not block the others; changed, it has to fit
    CHECK(speeds_ok(top, 12800, top, 12800) && speeds_ok(top, 12800, speeds(120, 250, 600), 12800));
    CHECK(!speeds_ok(top, 12800, speeds(100, 200, 500), 12800) && speeds_ok(top, 12800, usual, 12800));
    CHECK(!speeds_ok(top, 25600, top, 12800) && speeds_ok(top, 25600, top, 3200));
}

static void test_room_beside() {
    using namespace dose;
    uint32_t seed = 11;
    const auto rnd = [&seed](uint32_t n) {
        seed = seed * 1103515245u + 12345u;
        return (seed >> 8) % n;
    };
    int spare = 0, tight = 0, broken = 0;
    for (int run = 0; run < 20000; ++run) {
        const bool rolling = rnd(2);
        const uint32_t day_start = 498000, day_end = day_start + 23 + rnd(3);  // 23 to 25 hours (DST)
        const uint32_t hour = day_start + rnd(day_end - day_start), limit = 1 + rnd(5000);
        Ledger given{};
        for (uint32_t h = hour - 25; h <= hour; ++h)
            if (!rnd(4)) given.add(h, rnd(400));
        HourAmounts planned{};
        planned[0] = 1 + rnd(300);
        for (int h = 1; h < Ledger::kBuckets; ++h)
            if (!rnd(4)) planned[h] = 1 + rnd(300);
        // as far as a window reaches that holds the first dose
        const auto all_run = [&](uint32_t extra) {
            Ledger l = given;
            for (uint32_t h = 0; h < Ledger::kBuckets; ++h) {
                const uint32_t now = hour + h, ul = planned[h] + (h ? 0 : extra);
                if (rolling ? h >= 24 : now >= day_end) break;
                if (!planned[h]) continue;
                if (uint64_t(l.sum_from(rolling ? now - 23 : day_start)) + ul > limit) return false;
                l.add(now, ul);
            }
            return true;
        };
        const LimitMode m = rolling ? LimitMode::Rolling24h : LimitMode::CalendarDay;
        const uint32_t room = room_beside(given, m, limit, hour, day_start, day_end, planned);
        const bool fits = all_run(0);
        if (fits ? !all_run(room) || all_run(room + 1) : room != 0) ++broken;
        if (room) ++spare;
        else ++tight;
    }
    CHECK(broken == 0);
    CHECK(spare > 3000 && tight > 3000);  // both really happened

    // 4 ml planned today, 1 ml of them given, 1 ml due now; limit 5 ml: 1 ml to spare
    Ledger l{};
    l.add(1000 + 8, 1000);
    HourAmounts p{};
    p[0] = p[4] = p[8] = 1000;
    p[20] = p[24] = 1000;  // tomorrow
    CHECK(room_beside(l, LimitMode::CalendarDay, 5000, 1012, 1000, 1024, p) == 1000);
    // rolling 24 h: the dose of tomorrow 08:00 comes when that of today is out of the window
    CHECK(room_beside(l, LimitMode::Rolling24h, 5000, 1012, 1000, 1024, p) == 1000);
    CHECK(room_beside(l, LimitMode::Rolling24h, 3000, 1012, 1000, 1024, p) == 0);
    // the hours of the ledger start at the full hours of local time
    const int64_t mid = 1793919600 + 3600 - (5 * 3600 + 2700);  // Nepal, +5:45
    CHECK(hour_start(ledger_hour(mid, mid), mid) == mid);
    CHECK(hour_start(ledger_hour(mid + 7199, mid), mid) == mid + 3600);
}

static void test_ledger() {
    using namespace dose;
    const int64_t t0 = 1793968215;  // 2026-11-06 12:30:15 UTC
    Ledger l{};
    l.add(ledger_hour(t0, 0), 1000);
    l.add(ledger_hour(t0 + 600, 0), 500);  // same hour
    CHECK(l.sum_from(window_start_hour(LimitMode::Rolling24h, t0 + 600, 0)) == 1500);
    // Rolling 24 h: the hours started within the last 24 h. The doses of 12:30 still count until
    // 11:59:59 on the next day and no longer from 12:00, so that a dose at the same time on the
    // next day does not meet them.
    const int64_t next_noon = t0 - 1815 + 24 * 3600;  // 2026-11-07 12:00 UTC
    CHECK(l.sum_from(window_start_hour(LimitMode::Rolling24h, t0 + 23 * 3600, 0)) == 1500);
    CHECK(l.sum_from(window_start_hour(LimitMode::Rolling24h, next_noon - 1, 0)) == 1500);
    CHECK(l.sum_from(window_start_hour(LimitMode::Rolling24h, next_noon, 0)) == 0);
    l.add(ledger_hour(next_noon + 1815, 0), 800);
    CHECK(l.sum_from(window_start_hour(LimitMode::Rolling24h, next_noon + 1815, 0)) == 800);
    // Calendar day (CET): local midnight = 23:00 UTC of the previous day
    Ledger d{};
    const int64_t midnight = 1793919600;  // 2026-11-06 00:00 CET
    d.add(ledger_hour(midnight - 60, midnight), 700);  // 23:59 on the previous day
    d.add(ledger_hour(midnight + 3600, midnight), 300);
    d.add(ledger_hour(t0, midnight), 200);
    CHECK(d.sum_from(window_start_hour(LimitMode::CalendarDay, t0, midnight)) == 500);
    // Calendar day in a time zone with an offset of hh:30 or hh:45 (India +5:30, Nepal +5:45,
    // Newfoundland -3:30): the buckets start at the full local hours, so that the day starts at
    // midnight and not at the full UTC hour before it
    const int64_t offsets[] = {5 * 3600 + 1800, 5 * 3600 + 2700, -(3 * 3600 + 1800)};
    for (const int64_t offset : offsets) {
        const int64_t mid = midnight + 3600 - offset;  // 2026-11-06 00:00 local
        CHECK(ledger_hour(mid - 1, mid) + 1 == ledger_hour(mid, mid));  // a bucket starts at midnight
        Ledger z{};
        z.add(ledger_hour(mid - 300, mid), 700);  // 23:55 on the previous day
        z.add(ledger_hour(mid + 300, mid), 300);  // 00:05
        z.add(ledger_hour(mid + 86400 - 300, mid), 200);  // 23:55
        CHECK(z.sum_from(window_start_hour(LimitMode::CalendarDay, mid + 86400 - 60, mid)) == 500);
    }
    // credit on abort
    d.subtract(ledger_hour(t0, midnight), 150);
    CHECK(d.sum_from(window_start_hour(LimitMode::CalendarDay, t0, midnight)) == 350);
    // Long pause: old buckets are cleared on the next entry
    d.add(ledger_hour(t0 + 30 * 24 * 3600, midnight), 10);
    CHECK(d.sum_from(0) == 10);
    // Clock far back: nothing is lost (conservative)
    d.add(ledger_hour(t0, midnight), 5);
    CHECK(d.sum_from(window_start_hour(LimitMode::Rolling24h, t0, midnight)) == 15);
    // check before start
    PumpSettings p;
    Engineering e;
    PumpState s{};
    p.daily_limit_ul = 10000;
    CHECK(check_dose(5000, p, e, s, 5000) == nullptr);
    CHECK(std::strcmp(check_dose(5001, p, e, s, 5000), "daily_limit") == 0);
    CHECK(std::strcmp(check_dose(19, p, e, s, 0), "dose_too_small") == 0);
    CHECK(check_dose(100, p, e, s, 0) == nullptr);
    p.mode = Mode::Disabled;
    CHECK(std::strcmp(check_dose(100, p, e, s, 0), "pump_disabled") == 0);
    // empty container: pause only when set and the container is tracked
    p.mode = Mode::Auto;
    p.on_empty = OnEmpty::Pause;
    CHECK(check_dose(100, p, e, s, 0) == nullptr);  // not tracked
    p.capacity_ul = 100000;
    CHECK(std::strcmp(check_dose(100, p, e, s, 0), "container_empty") == 0);
    s.remaining_ul = 1;
    CHECK(check_dose(100, p, e, s, 0) == nullptr);  // a little left: the dose runs
    p.on_empty = OnEmpty::Continue;
    s.remaining_ul = -5;
    CHECK(check_dose(100, p, e, s, 0) == nullptr);
    OnEmpty o;
    CHECK(parse_on_empty("pause", &o) && o == OnEmpty::Pause && !std::strcmp(on_empty_str(o), "pause"));
    CHECK(parse_on_empty("continue", &o) && o == OnEmpty::Continue && !parse_on_empty("stop", &o));
}

static void test_since_empty() {
    using namespace dose;
    PumpState s{};
    s.remaining_ul = 1500;
    take_dose(s, 1000);
    CHECK(s.remaining_ul == 500 && s.empty_doses == 0 && since_empty_ul(s) == 0);
    take_dose(s, 2000);  // the dose that empties it counts with its part below 0
    CHECK(s.remaining_ul == -1500 && s.empty_doses == 1 && since_empty_ul(s) == 1500);
    take_dose(s, 0);
    CHECK(s.empty_doses == 1);
    for (int i = 0; i < 300; ++i) take_dose(s, 10);
    CHECK(s.empty_doses == 255 && since_empty_ul(s) == 4500);
    take_dose(s, kMaxContainerUl);
    take_dose(s, kMaxContainerUl);
    CHECK(s.remaining_ul == -int32_t(kMaxContainerUl) && since_empty_ul(s) == kMaxContainerUl);
    // into the measuring cup: down to 0, never since empty
    take_aside(s, 1000);
    CHECK(s.remaining_ul == -int32_t(kMaxContainerUl));
    refill(s, 3000);
    CHECK(s.remaining_ul == 3000 && s.empty_doses == 0);
    take_aside(s, 1000);
    CHECK(s.remaining_ul == 2000);
    take_aside(s, 5000);
    CHECK(s.remaining_ul == 0 && s.empty_doses == 0);
    static_assert(sizeof(PumpSettings) == 56 && offsetof(PumpSettings, on_empty) == 47);
}

static void test_records() {
    using namespace dose;
    CHECK(crc32("123456789", 9) == 0xCBF43926u);  // standard check value
    PumpState s{};
    s.remaining_ul = 123456;
    s.tube_ms = 3600000;
    Record a, b;
    seal(a, 7, s);
    s.remaining_ul = 120000;
    seal(b, 8, s);
    CHECK(valid(a) && valid(b) && a.seq == 7 && b.seq == 8);
    b.state.remaining_ul ^= 1;  // bit error / half written
    CHECK(!valid(b));
    // the running dose and the dose alarm are part of the record; firmware up to 0.1.7 wrote 0 there
    CHECK(running_dose(a).ul == 0 && dose_alarm(a) == 0 && a.beside == 0);
    for (const RunningDose d : {RunningDose{}, RunningDose{20, 0, false}, RunningDose{kMaxDoseUl, 4, true}})
        for (const uint8_t alarm : {0, 1, 255}) {
            Record r;
            seal(r, 9, s, d, alarm);
            const RunningDose back = running_dose(r);
            CHECK(valid(r) && back.ul == d.ul && back.trigger == d.trigger && back.timed == d.timed);
            CHECK(dose_alarm(r) == alarm && std::memcmp(&r.state, &s, sizeof(s)) == 0);
            r.beside ^= 1;
            CHECK(!valid(r));  // covered by the checksum
        }
    CHECK(a.copy == 0);
    a.copy = 1;  // the mark of the copy in NVS is not part of the checksum
    CHECK(valid(a) && !valid(Record{}));
}

static void test_emergency() {
    using namespace emergency;
    // The memory holds anything after power on: that counts as nothing
    for (const Memory& odd : {Memory{0, 0}, Memory{3, 0}, Memory{4, 4}, Memory{0xFFFFFFFF, 0xFFFFFFFF}}) {
        Memory m = odd;
        CHECK(!begin(m, Start::Crash));  // the first crash it knows of
        CHECK(!begin(m, Start::Crash));
        CHECK(begin(m, Start::Crash));
    }

    // Three crashes: emergency mode. A restart on purpose changes nothing, a power cut ends it
    Memory m{};
    CHECK(!begin(m, Start::Other));
    CHECK(!begin(m, Start::Crash));
    CHECK(!begin(m, Start::Restart));
    CHECK(!begin(m, Start::Crash));
    CHECK(!begin(m, Start::Restart));
    CHECK(begin(m, Start::Crash));
    CHECK(begin(m, Start::Restart));
    CHECK(!begin(m, Start::Other));
    CHECK(!begin(m, Start::Crash));  // counts from the start again

    // Crashes with a longer time in between are none in a row
    clear(m);
    for (int i = 0; i < 10; ++i) {
        CHECK(!begin(m, Start::Crash));
        CHECK(!poll(m, false, kStableS - 1, false));
        CHECK(!poll(m, false, kStableS, true));
    }
    // … a moment less, and they are
    clear(m);
    for (int i = 1; i <= 3; ++i) {
        CHECK(begin(m, Start::Crash) == (i == 3));
        if (i < 3) CHECK(!poll(m, false, kStableS - 1, false));
    }

    // After an hour it tries the network again, but not in the middle of a dose
    CHECK(!poll(m, true, kStableS, false));
    CHECK(!poll(m, true, kRetryS - 1, false));
    CHECK(!poll(m, true, kRetryS, true));
    CHECK(poll(m, true, kRetryS + 5, false));
    CHECK(!begin(m, Start::Restart));
    CHECK(begin(m, Start::Crash));  // still the same: back at once
    CHECK(poll(m, true, kRetryS, false));
    CHECK(!begin(m, Start::Restart));
    CHECK(!poll(m, false, kStableS, false));  // this time it holds: all is forgotten
    CHECK(!begin(m, Start::Crash));
    CHECK(!begin(m, Start::Crash));
    CHECK(begin(m, Start::Crash));

    // Three more crashes without the network: that was not the cause
    CHECK(begin(m, Start::Crash));
    CHECK(begin(m, Start::Crash));
    CHECK(!begin(m, Start::Crash));
    CHECK(!begin(m, Start::Crash));
    CHECK(!begin(m, Start::Crash));
    CHECK(begin(m, Start::Crash));

    // The button and a factory reset: a normal start
    clear(m);
    CHECK(!begin(m, Start::Restart));
}

// A device that crashes after net_s seconds with the network and after off_s without it (0 = never)
struct Life {
    int crashes = 0;
    int64_t net_s = 0, off_s = 0;  // time spent in each mode
};
static Life live(int net_s, int off_s, int64_t total_s) {
    using namespace emergency;
    Memory m{};
    Life l;
    Start start = Start::Other;
    for (int64_t t = 0; t < total_s;) {
        const bool em = begin(m, start);
        const int crash = em ? off_s : net_s;
        for (int64_t up = 0;; ++up, ++t) {
            ++(em ? l.off_s : l.net_s);
            start = Start::Crash;
            if (crash && up >= crash) break;
            start = Start::Restart;
            if (poll(m, em, up, false) || t >= total_s) break;
        }
        if (start == Start::Crash) ++l.crashes;
    }
    return l;
}

static void test_emergency_day() {
    constexpr int64_t kDay = 24 * 3600;
    // Nothing wrong: always with the network
    Life l = live(0, 0, kDay);
    CHECK(l.crashes == 0 && l.off_s == 0);
    // The network brings it down after 20 s: without it nearly all day, one try per hour
    l = live(20, 0, kDay);
    CHECK(l.crashes >= 24 && l.crashes <= 27);
    CHECK(l.off_s > kDay * 99 / 100);
    // Crashes that have nothing to do with the network: it stays reachable for half of the time
    l = live(20, 20, kDay);
    CHECK(l.net_s > kDay * 49 / 100 && l.off_s > kDay * 49 / 100);
    // A crash now and then changes nothing
    l = live(3600, 0, kDay);
    CHECK(l.off_s == 0 && l.crashes >= 23);
}

int main() {
    std::printf("TMC2209 protocol\n");
    test_crc_and_datagrams();
    std::printf("Current calculation\n");
    test_current();
    test_coil_open();
    std::printf("Ramp (step mode)\n");
    test_ramp_steps();
    test_ramp_soft_stop();
    std::printf("Ramp (tempo mode)\n");
    test_ramp_velocity_mode();
    std::printf("Dosing: conversion, calibration\n");
    test_dose_conversion();
    std::printf("Speeds and microsteps\n");
    test_speeds();
    std::printf("Emergency mode\n");
    test_emergency();
    test_emergency_day();
    std::printf("Daily limit\n");
    test_ledger();
    test_room_beside();
    std::printf("Container since empty\n");
    test_since_empty();
    std::printf("EEPROM records\n");
    test_records();
    std::printf("\n%d checks, %d failures\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
