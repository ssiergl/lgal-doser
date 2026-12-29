// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

// Host simulation of the dosing engine (components/doser_app/src/dosing.cpp).
// Motor, clock and storage are simulated; the engine runs
// unchanged. Checks the flows retraction/compensation, booking, abort,
// priming dead-man, calibration and error cases.

#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <limits>

static int g_fail = 0;
static int g_checks = 0;
bool g_log_verbose = false;
#define CHECK(cond)                                                          \
    do {                                                                     \
        ++g_checks;                                                          \
        if (!(cond)) {                                                       \
            ++g_fail;                                                        \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);    \
        }                                                                    \
    } while (0)
// evaluates `a` once (it may be a call that starts a job)
#define CHECK_STR(a, b)                                                                                     \
    do {                                                                                                    \
        ++g_checks;                                                                                         \
        const char* got_ = (a);                                                                             \
        if (!got_ || std::strcmp(got_, (b)) != 0) {                                                         \
            ++g_fail;                                                                                       \
            std::printf("FAIL %s:%d: %s = %s, expected %s\n", __FILE__, __LINE__, #a, got_ ? got_ : "null", \
                        (b));                                                                               \
        }                                                                                                   \
    } while (0)

#include "doser/alarms.h"
#include "esp_task_wdt.h"
#include "sim.h"

// ---------------------------------------------------------------------------
constexpr uint32_t kSpr = 3200;
constexpr uint32_t kRetract = 800;  // ¼ rev

static uint32_t steps_for(uint32_t ul, float upr = dose::kNominalUlPerRev) { return dose::ul_to_steps(ul, upr, kSpr); }

static void test_dose_and_retract() {
    sim::reset();
    auto& m = sim::motor[0];
    // 1. Dose without previous retraction: main move, then retraction
    CHECK(dosing::dose(0, 1000, dosing::Trigger::Manual) == nullptr);
    CHECK(sim::stored[0].ledger.sum_from(0) == 1000);  // booked and saved before the move
    CHECK(sim::run_until_idle(0));
    CHECK(m.moves.size() == 2 && m.moves[0] == int32_t(steps_for(1000)) && m.moves[1] == -int32_t(kRetract));
    auto s = dosing::status(0);
    CHECK_STR(s.last_result, "success");
    CHECK(s.last_done_ul == 1000 && s.state.retracted_mrev == 250 && s.state.total_ul == 1000);
    CHECK(s.last_at > 0 && s.last_dose_at == s.last_at);  // a dose by hand is the last dose
    // history: one dose entry, manual, success
    auto* ev = sim::last_event(history::Kind::Dose, 1);
    CHECK(sim::events.size() == 1 && ev && ev->source == history::Source::Manual);
    CHECK(ev && std::strcmp(history::code_str(ev->code), "success") == 0 && ev->target_ul == 1000 && ev->done_ul == 1000);
    CHECK(sim::stored[0].retracted_mrev == 250);
    // 2. Second dose: compensate retraction first, then pump, then retract
    m.moves.clear();
    CHECK(dosing::dose(0, 500, dosing::Trigger::Manual) == nullptr);
    CHECK(dosing::status(0).phase == dosing::Phase::Unretract);
    CHECK(sim::run_until_idle(0));
    CHECK(m.moves.size() == 3 && m.moves[0] == int32_t(kRetract) && m.moves[1] == int32_t(steps_for(500)) &&
          m.moves[2] == -int32_t(kRetract));
    s = dosing::status(0);
    CHECK(s.used_today_ul == 1500 && s.state.tube_ms > 0);
    // 3. Busy: second job is rejected
    CHECK(dosing::dose(0, 500, dosing::Trigger::Manual) == nullptr);
    CHECK_STR(dosing::dose(0, 500, dosing::Trigger::Manual), "pump_busy");
    CHECK_STR(dosing::prime_start(0), "pump_busy");
    CHECK(sim::run_until_idle(0));
}

static void test_abort_and_container() {
    sim::reset();
    const int p = 1;
    CHECK(dosing::set_container(p, -1, 500000) == nullptr);  // new container 500 ml, full
    CHECK(dosing::status(p).state.remaining_ul == 500000);
    auto* c = sim::last_event(history::Kind::Container, 2);
    CHECK(c && c->value == 500000 && c->target_ul == 500000 && std::strcmp(history::code_str(c->code), "refilled") == 0);
    CHECK(dosing::dose(p, 2000, dosing::Trigger::Api) == nullptr);
    CHECK(dosing::status(p).state.remaining_ul == 498000);  // booked at once
    CHECK(sim::run_until_idle(p));
    CHECK(dosing::status(p).state.remaining_ul == 498000);
    // Abort in the middle of the main move: credit the amount not pumped
    const uint32_t used_before = dosing::status(p).used_today_ul;
    CHECK(dosing::dose(p, 20000, dosing::Trigger::Api) == nullptr);
    for (int i = 0; i < 100; ++i) sim::tick();  // 2 s
    CHECK(dosing::status(p).phase == dosing::Phase::Main);
    dosing::stop(p);
    CHECK(sim::run_until_idle(p));
    auto s = dosing::status(p);
    CHECK_STR(s.last_result, "aborted");
    CHECK(s.last_done_ul > 0 && s.last_done_ul < 20000);
    CHECK(s.used_today_ul == used_before + s.last_done_ul);
    CHECK(s.state.remaining_ul == int32_t(498000 - s.last_done_ul));
    CHECK(s.state.retracted_mrev == 250);  // retraction executed anyway
    CHECK(sim::motor[p].moves.back() == -int32_t(kRetract));
    auto* d = sim::last_event(history::Kind::Dose, 2);
    CHECK(d && d->source == history::Source::Api && std::strcmp(history::code_str(d->code), "aborted") == 0);
    CHECK(d && d->target_ul == 20000 && d->done_ul == s.last_done_ul);
    // changing the container while moving is locked
    CHECK(dosing::dose(p, 1000, dosing::Trigger::Api) == nullptr);
    CHECK_STR(dosing::set_container(p, 100000, -1), "pump_busy");
    CHECK(sim::run_until_idle(p));
    CHECK_STR(dosing::set_container(p, 600000, -1), "invalid_param");  // > capacity
    // at most 100 l, also while the container is not tracked (the state holds an int32_t)
    CHECK_STR(dosing::set_container(p, -1, dose::kMaxContainerUl + 1), "invalid_param");
    CHECK(dosing::set_container(p, -1, 0) == nullptr);
    CHECK_STR(dosing::set_container(p, 3000000000LL, -1), "invalid_param");
    CHECK_STR(dosing::set_container(p, dose::kMaxContainerUl + 1, -1), "invalid_param");
    CHECK(dosing::set_container(p, dose::kMaxContainerUl, -1) == nullptr);
    CHECK(dosing::status(p).state.remaining_ul == int32_t(dose::kMaxContainerUl));
    CHECK(dosing::set_container(p, -1, 500000) == nullptr);  // back to 500 ml, full
    // a forgotten refill: the dose still runs, below 0 ml the amount counts as since empty
    CHECK(dosing::set_container(p, 1500, -1) == nullptr);
    CHECK(dosing::dose(p, 2000, dosing::Trigger::Api) == nullptr);
    CHECK(dosing::status(p).state.remaining_ul == -500 && dosing::status(p).state.empty_doses == 1);
    CHECK(sim::run_until_idle(p));
    s = dosing::status(p);
    CHECK(s.state.remaining_ul == -500 && dose::since_empty_ul(s.state) == 500 && s.state.empty_doses == 1);
    auto* d2 = sim::last_event(history::Kind::Dose, 2);
    CHECK(d2 && (d2->value & history::kDoseFromEmpty) && (d2->value & 0xFF) == 0);
    CHECK(dosing::dose(p, 1000, dosing::Trigger::Api) == nullptr);
    CHECK(sim::run_until_idle(p));
    s = dosing::status(p);
    CHECK(s.state.remaining_ul == -1500 && s.state.empty_doses == 2);
    // refilled: the history entry names the amount since empty, the count starts again
    CHECK(dosing::set_container(p, -1, 500000) == nullptr);
    c = sim::last_event(history::Kind::Container, 2);
    CHECK(c && c->done_ul == 1500 && c->value == 500000 && std::strcmp(history::code_str(c->code), "refilled") == 0);
    s = dosing::status(p);
    CHECK(s.state.remaining_ul == 500000 && s.state.empty_doses == 0);
    CHECK(dosing::dose(p, 1000, dosing::Trigger::Api) == nullptr);
    CHECK(sim::run_until_idle(p));
    d2 = sim::last_event(history::Kind::Dose, 2);
    CHECK(d2 && !(d2->value & history::kDoseFromEmpty));
    // aborted with less pumped than was left: the rest comes back, nothing counts as since empty
    CHECK(dosing::set_container(p, 15000, -1) == nullptr);
    CHECK(dosing::dose(p, 20000, dosing::Trigger::Api) == nullptr);
    CHECK(dosing::status(p).state.remaining_ul == -5000 && dosing::status(p).state.empty_doses == 1);
    for (int i = 0; i < 100; ++i) sim::tick();
    dosing::stop(p);
    CHECK(sim::run_until_idle(p));
    s = dosing::status(p);
    CHECK(s.last_done_ul < 15000 && s.state.remaining_ul == int32_t(15000 - s.last_done_ul));
    CHECK(s.state.empty_doses == 0);
    d2 = sim::last_event(history::Kind::Dose, 2);
    CHECK(d2 && !(d2->value & history::kDoseFromEmpty));
    // aborted after more than was left: only the pumped part counts
    CHECK(dosing::set_container(p, 1000, -1) == nullptr);
    CHECK(dosing::dose(p, 20000, dosing::Trigger::Api) == nullptr);
    for (int i = 0; i < 100; ++i) sim::tick();
    dosing::stop(p);
    CHECK(sim::run_until_idle(p));
    s = dosing::status(p);
    CHECK(s.last_done_ul > 1000 && s.state.remaining_ul == int32_t(1000 - s.last_done_ul) && s.state.empty_doses == 1);
    // the pump pauses at an empty container: no dose, priming still works
    auto set = dosing::settings(p);
    set.on_empty = dose::OnEmpty::Pause;
    CHECK(dosing::set_settings(p, set, history::Source::Api) == nullptr);
    auto* ch = sim::last_event(history::Kind::Settings, 2);
    CHECK(ch && ch->value == history::kChOnEmpty);
    CHECK_STR(dosing::dose(p, 1000, dosing::Trigger::Api), "container_empty");
    const int32_t before = dosing::status(p).state.remaining_ul;
    dosing::count_missed(p, 1000);  // a skipped scheduled dose
    s = dosing::status(p);
    CHECK(s.state.remaining_ul == before - 1000 && s.state.empty_doses == 2);
    CHECK(dosing::prime_start(p) == nullptr);
    dosing::prime_stop(p);
    CHECK(sim::run_until_idle(p));
    CHECK(dosing::status(p).state.remaining_ul == before - 1000);
    // refilled: it doses again
    CHECK(dosing::set_container(p, 10000, -1) == nullptr);
    CHECK(dosing::dose(p, 1000, dosing::Trigger::Api) == nullptr);
    CHECK(sim::run_until_idle(p));
    set.on_empty = dose::OnEmpty::Continue;
    CHECK(dosing::set_settings(p, set, history::Source::Api) == nullptr);
    CHECK(dosing::set_container(p, -1, 500000) == nullptr);
}

static void test_stop_during_unretract() {
    sim::reset();
    const int p = 2;
    CHECK(dosing::dose(p, 1000, dosing::Trigger::Manual) == nullptr);
    CHECK(sim::run_until_idle(p));
    const uint32_t used = dosing::status(p).used_today_ul;
    auto& m = sim::motor[p];
    m.moves.clear();
    CHECK(dosing::dose(p, 1000, dosing::Trigger::Manual) == nullptr);
    sim::tick();  // compensate partially
    dosing::stop(p);
    CHECK(sim::run_until_idle(p));
    auto s = dosing::status(p);
    CHECK_STR(s.last_result, "aborted");
    CHECK(s.used_today_ul == used);                 // nothing pumped, fully credited
    CHECK(s.state.retracted_mrev == 250);           // back in retracted position
    CHECK(m.moves.size() == 2 && m.moves[0] == int32_t(kRetract) && m.moves[1] < 0 && -m.moves[1] < int32_t(kRetract));
}

// A dose is booked in full at its start; the reported counters (used today, total)
// count it only at its end, with what it delivered, so that they never drop
static void test_reported_counters() {
    sim::reset();
    const int p = 2;
    const auto b = dosing::status(p);
    CHECK(b.total_ul == b.state.total_ul && b.used_today_ul == b.state.ledger.sum_from(0));
    CHECK(dosing::dose(p, 1000, dosing::Trigger::Manual) == nullptr);
    auto s = dosing::status(p);
    CHECK(s.state.total_ul == b.total_ul + 1000);  // booked at once
    CHECK(s.state.ledger.sum_from(0) == b.used_today_ul + 1000);
    CHECK(s.total_ul == b.total_ul && s.used_today_ul == b.used_today_ul);
    for (int i = 0; i < 1000 && dosing::status(p).phase != dosing::Phase::Retract; ++i) sim::tick();
    s = dosing::status(p);
    CHECK(s.phase == dosing::Phase::Retract);  // pumped, not ended yet
    CHECK(s.total_ul == b.total_ul && s.used_today_ul == b.used_today_ul);
    CHECK(sim::run_until_idle(p));
    s = dosing::status(p);
    CHECK(s.total_ul == b.total_ul + 1000 && s.used_today_ul == b.used_today_ul + 1000);
    // aborted: the counters stay while it runs and then grow by the pumped part
    CHECK(dosing::dose(p, 20000, dosing::Trigger::Manual) == nullptr);
    for (int i = 0; i < 100; ++i) sim::tick();  // 2 s
    s = dosing::status(p);
    CHECK(s.phase == dosing::Phase::Main && s.state.total_ul == b.total_ul + 21000);
    CHECK(s.total_ul == b.total_ul + 1000 && s.used_today_ul == b.used_today_ul + 1000);
    dosing::stop(p);
    CHECK(sim::run_until_idle(p));
    s = dosing::status(p);
    CHECK(s.last_done_ul > 0 && s.last_done_ul < 20000);
    CHECK(s.total_ul == b.total_ul + 1000 + s.last_done_ul);
    CHECK(s.used_today_ul == b.used_today_ul + 1000 + s.last_done_ul);
    CHECK(s.total_ul == s.state.total_ul && s.used_today_ul == s.state.ledger.sum_from(0));
}

static void test_limits_and_checks() {
    sim::reset();
    const int p = 3;
    auto set = dosing::settings(p);
    set.daily_limit_ul = 5000;
    CHECK(dosing::set_settings(p, set) == nullptr);
    CHECK(dosing::dose(p, 4000, dosing::Trigger::Manual) == nullptr);
    CHECK(sim::run_until_idle(p));
    CHECK_STR(dosing::dose(p, 1001, dosing::Trigger::Manual), "daily_limit");
    CHECK(dosing::dose(p, 1000, dosing::Trigger::Manual) == nullptr);  // exactly up to the limit
    CHECK(sim::run_until_idle(p));
    CHECK_STR(dosing::dose(p, 20, dosing::Trigger::Manual), "daily_limit");
    // Without a valid time the limit cannot be checked
    sim::time_valid = false;
    CHECK_STR(dosing::dose(p, 20, dosing::Trigger::Manual), "time_invalid");
    sim::time_valid = true;
    set.daily_limit_ul = 0;
    set.mode = dose::Mode::ManualOnly;
    CHECK(dosing::set_settings(p, set) == nullptr);
    CHECK_STR(dosing::dose(p, 100, dosing::Trigger::Schedule), "pump_manual_only");
    CHECK_STR(dosing::dose(p, 10, dosing::Trigger::Manual), "dose_too_small");
    // OTA lock
    sim::locked = true;
    CHECK_STR(dosing::dose(p, 100, dosing::Trigger::Manual), "locked");
    sim::locked = false;
    set.mode = dose::Mode::Disabled;
    CHECK(dosing::set_settings(p, set) == nullptr);
    CHECK_STR(dosing::dose(p, 100, dosing::Trigger::Manual), "pump_disabled");
    set.mode = dose::Mode::Auto;
    set.speed_tier = 5;
    CHECK_STR(dosing::set_settings(p, set), "invalid_param");
    // the calibration value: 0 (not calibrated) or 1/4 to 4 times the nominal value
    auto cal = dosing::settings(p);
    for (float v : {1.0f, 67.4f, 1080.5f, -1.0f, std::nanf(""), std::numeric_limits<float>::infinity()}) {
        cal.ul_per_rev = v;
        CHECK_STR(dosing::set_settings(p, cal), "invalid_param");
    }
    for (float v : {dose::kMinUlPerRev, dose::kMaxUlPerRev, 0.0f}) {
        cal.ul_per_rev = v;
        CHECK(dosing::set_settings(p, cal) == nullptr && dosing::settings(p).ul_per_rev == v);
    }
}

// "Off" does not wait for the end of what runs: the pump stops softly, the rest is credited
static void test_off_stops() {
    sim::reset();
    const int p = 2;
    const auto set_mode = [&](dose::Mode m) {
        auto set = dosing::settings(p);
        set.mode = m;
        CHECK(dosing::set_settings(p, set) == nullptr);
    };
    const auto main_running = [&](uint32_t steps) {
        for (int i = 0; i < 1000 && dosing::status(p).phase != dosing::Phase::Main; ++i) sim::tick();
        for (int i = 0; i < 1000 && sim::motor[p].position < steps; ++i) sim::tick();
        CHECK(dosing::status(p).phase == dosing::Phase::Main);
    };
    const auto before = dosing::status(p);
    CHECK(dosing::dose(p, 20000, dosing::Trigger::Schedule) == nullptr);
    main_running(3000);
    set_mode(dose::Mode::ManualOnly);  // the schedule pauses, the dose that runs goes on
    sim::tick();
    CHECK(dosing::status(p).activity == dosing::Activity::Dosing && sim::motor[p].target > 20000);
    set_mode(dose::Mode::Disabled);
    CHECK(sim::run_until_idle(p, 2));
    auto s = dosing::status(p);
    CHECK_STR(s.last_result, "aborted");
    CHECK(s.last_done_ul > 0 && s.last_done_ul < 20000 && s.total_ul == before.total_ul + s.last_done_ul);
    CHECK(sim::motor[p].moves.back() < 0);  // the retraction still runs
    CHECK_STR(dosing::dose(p, 1000, dosing::Trigger::Manual), "pump_disabled");

    // filling and a calibration run as well
    set_mode(dose::Mode::Auto);
    CHECK(dosing::prime_start(p) == nullptr);
    set_mode(dose::Mode::Disabled);
    CHECK(sim::run_until_idle(p, 0.4));  // before the heartbeat runs out
    CHECK_STR(dosing::status(p).last_result, "success");
    set_mode(dose::Mode::Auto);
    CHECK(dosing::calibrate_start(p, 10000) == nullptr);
    main_running(3000);
    set_mode(dose::Mode::Disabled);
    CHECK(sim::run_until_idle(p, 2));
    s = dosing::status(p);
    CHECK_STR(s.last_result, "aborted");
    CHECK(!s.calib_pending);

    // saved again while off: nothing runs, and the next start is not stopped by it
    set_mode(dose::Mode::Disabled);
    set_mode(dose::Mode::Auto);
    CHECK(dosing::dose(p, 1000, dosing::Trigger::Manual) == nullptr);
    CHECK(sim::run_until_idle(p));
    CHECK_STR(dosing::status(p).last_result, "success");
}

// Implausible calibration values in the storage are dropped at the start (set in main)
static void test_start_values() {
    CHECK(dosing::settings(0).ul_per_rev == 0.0f);    // not a number
    CHECK(dosing::settings(1).ul_per_rev == 0.0f);    // below 1/4 of the nominal value
    CHECK(dosing::settings(2).ul_per_rev == 0.0f);    // above 4 times
    CHECK(dosing::settings(4).ul_per_rev == 300.0f);  // plausible: kept
    auto s = dosing::settings(4);
    s.ul_per_rev = 0.0f;  // the flows below start uncalibrated
    CHECK(dosing::set_settings(4, s) == nullptr);
}

static void test_priming() {
    sim::reset();
    const int p = 4;
    CHECK(dosing::set_container(p, -1, 500000) == nullptr);
    const auto before = dosing::status(p).state;
    const int64_t dosed_at = dosing::status(p).last_dose_at;
    CHECK(dosing::prime_start(p) == nullptr);
    for (int i = 0; i < 50; ++i) {  // 1 s with heartbeat every 100 ms
        sim::tick();
        if (i % 5 == 0) CHECK(dosing::prime_beat(p) == nullptr);
    }
    CHECK(dosing::status(p).activity == dosing::Activity::Priming);
    // heartbeat stops -> stop after 500 ms
    CHECK(sim::run_until_idle(p, 5));
    auto s = dosing::status(p);
    CHECK_STR(s.last_result, "heartbeat_lost");
    CHECK(s.last_dose_at == dosed_at);  // priming is no dose
    CHECK(s.state.ledger.sum_from(0) == before.ledger.sum_from(0));  // does not count toward the limit
    CHECK(s.state.total_ul == before.total_ul);
    CHECK(s.state.tube_ms > before.tube_ms + 1000);                  // but toward the tube runtime
    CHECK(s.last_done_ul > 0 && s.state.remaining_ul == 500000);  // nor toward the container
    CHECK(s.state.retracted_mrev == 250 && sim::stored[p].retracted_mrev == 250);
    CHECK_STR(dosing::prime_beat(p), "not_priming");
    // held permanently -> maximum duration
    CHECK(dosing::prime_start(p) == nullptr);
    CHECK(sim::stored[p].retracted_mrev == 0);  // a power cut now must not bring the retraction back
    int n = 0;
    while (dosing::status(p).activity != dosing::Activity::Idle && n < 70 * 50) {
        sim::tick();
        dosing::prime_beat(p);
        ++n;
    }
    CHECK_STR(dosing::status(p).last_result, "max_duration");
    CHECK(n >= 60 * 50 && n < 62 * 50);
    // release -> regular stop
    CHECK(dosing::prime_start(p) == nullptr);
    sim::tick();
    dosing::stop(p);
    CHECK(sim::run_until_idle(p, 5));
    CHECK_STR(dosing::status(p).last_result, "success");
}

// Draining runs backwards into the container while the button is held. A new
// tube has to be calibrated again.
static void test_draining() {
    sim::reset();
    const int p = 4;
    CHECK(dosing::set_container(p, -1, 500000) == nullptr);
    const auto before = dosing::status(p).state;
    CHECK(dosing::drain_start(p) == nullptr);
    CHECK(dosing::drain_start(p) == nullptr);  // again = heartbeat
    CHECK_STR(dosing::prime_start(p), "pump_busy");
    for (int i = 0; i < 50; ++i) {  // 1 s with heartbeat every 100 ms
        sim::tick();
        if (i % 5 == 0) CHECK(dosing::drain_beat(p) == nullptr);
    }
    // a beat or stop of priming leaves it alone
    CHECK_STR(dosing::prime_beat(p), "not_priming");
    CHECK_STR(dosing::prime_stop(p), "not_priming");
    for (int i = 0; i < 10; ++i) {
        sim::tick();
        if (i % 5 == 0) CHECK(dosing::drain_beat(p) == nullptr);
    }
    auto s = dosing::status(p);
    CHECK(s.activity == dosing::Activity::Draining && s.prime_ms >= 1100);
    CHECK(dosing::service() && dosing::busy());
    CHECK(dosing::drain_stop(p) == nullptr);
    CHECK(sim::run_until_idle(p, 2));
    s = dosing::status(p);
    CHECK_STR(s.last_result, "success");
    CHECK(s.last_activity == dosing::Activity::Draining && s.last_done_ul > 0);
    // one move, backwards, no retraction compensated before it and none after it
    CHECK(sim::motor[p].moves.size() == 1 && sim::motor[p].moves[0] < 0);
    CHECK(s.state.retracted_mrev == 0 && s.state.flags == before.flags);
    CHECK(s.state.remaining_ul == before.remaining_ul && s.state.total_ul == before.total_ul);
    CHECK(s.state.ledger.sum_from(0) == before.ledger.sum_from(0));
    CHECK(s.state.tube_ms > before.tube_ms + 900);
    const auto* e = sim::last_event(history::Kind::Drain, p + 1);
    CHECK(e && e->code == history::code_of("success") && e->done_ul == s.last_done_ul);
    // the heartbeat stops: draining ends after 500 ms
    CHECK(dosing::drain_start(p) == nullptr);
    CHECK(sim::run_until_idle(p, 5));
    CHECK_STR(dosing::status(p).last_result, "heartbeat_lost");
    CHECK_STR(dosing::drain_beat(p), "not_draining");
    // a new tube: calibrate again; filling does not change that
    CHECK(dosing::set_tube_hours(p, 0) == nullptr);
    CHECK(dosing::status(p).state.flags & dose::kTubeChanged);
    CHECK(dosing::prime_start(p) == nullptr);
    sim::tick();
    CHECK(dosing::prime_stop(p) == nullptr);
    CHECK(sim::run_until_idle(p, 2));
    CHECK(dosing::status(p).state.flags & dose::kTubeChanged);
    // the calibration clears it (the pump stays uncalibrated for the tests below)
    CHECK(dosing::calibrate_start(p, 5000) == nullptr);
    CHECK(sim::run_until_idle(p));
    CHECK(dosing::calibrate_apply(p, 5000) == nullptr);
    CHECK(!(dosing::status(p).state.flags & dose::kTubeChanged));
    auto set = dosing::settings(p);
    set.ul_per_rev = 0.0f;
    CHECK(dosing::set_settings(p, set) == nullptr);
    // hours set by hand keep the tube as it is
    CHECK(dosing::set_tube_hours(p, 5) == nullptr);
    CHECK(!(dosing::status(p).state.flags & dose::kTubeChanged));
    CHECK_STR(dosing::drain_start(7), "invalid_param");
    CHECK(std::strcmp(dosing::activity_str(dosing::Activity::Draining), "draining") == 0);
}

static void test_calibration() {
    sim::reset();
    const int p = 0;
    auto& m = sim::motor[p];
    m.moves.clear();
    CHECK_STR(dosing::calibrate_apply(p, 9250), "no_calibration_run");
    CHECK(dosing::status(p).state.retracted_mrev == 250);
    CHECK(dosing::calibrate_start(p) == nullptr);  // default 10 ml
    CHECK(sim::stored[p].retracted_mrev == 0);
    CHECK(sim::run_until_idle(p));
    auto s = dosing::status(p);
    CHECK(s.calib_pending && s.calib_steps == steps_for(10000) && s.calib_target_ul == 10000);
    // retracted before (test 1) -> compensate first
    CHECK(m.moves.size() == 3 && m.moves[0] == int32_t(kRetract) && m.moves[1] == int32_t(steps_for(10000)));
    CHECK_STR(dosing::calibrate_apply(p, 500), "measured_out_of_range");
    CHECK(dosing::calibrate_apply(p, 9250) == nullptr);
    s = dosing::status(p);
    CHECK(!s.calib_pending && std::fabs(s.settings.ul_per_rev - 249.75f) < 0.1f);
    auto* run = sim::last_event(history::Kind::CalibRun, 1);
    auto* cal = sim::last_event(history::Kind::Calibration, 1);
    CHECK(run && run->target_ul == 10000 && std::strcmp(history::code_str(run->code), "success") == 0);
    CHECK(cal && cal->target_ul == 10000 && cal->done_ul == 9250 && cal->value >= 249650 && cal->value <= 249850);
    // next dose uses the new value
    m.moves.clear();
    CHECK(dosing::dose(p, 1000, dosing::Trigger::Manual) == nullptr);
    CHECK(sim::run_until_idle(p));
    CHECK(m.moves[1] == int32_t(steps_for(1000, s.settings.ul_per_rev)));
    // not while the pump runs: the measured amount comes off the container, and the credit of a
    // stopped dose would put it back
    CHECK(dosing::set_container(p, 100000, 200000) == nullptr);
    CHECK(dosing::calibrate_start(p) == nullptr);
    CHECK(sim::run_until_idle(p));
    CHECK(dosing::dose(p, 20000, dosing::Trigger::Schedule) == nullptr);
    for (int i = 0; i < 20; ++i) sim::tick();
    CHECK_STR(dosing::calibrate_apply(p, 10000), "pump_busy");
    CHECK(dosing::status(p).settings.ul_per_rev == s.settings.ul_per_rev);
    dosing::stop(p);
    CHECK(sim::run_until_idle(p));
    s = dosing::status(p);
    CHECK(s.calib_pending && s.last_done_ul > 0 && s.state.remaining_ul == 100000 - int32_t(s.last_done_ul));
    CHECK(dosing::calibrate_apply(p, 10000) == nullptr);
    CHECK(dosing::status(p).state.remaining_ul == s.state.remaining_ul - 10000);
    CHECK(dosing::set_container(p, 0, 0) == nullptr);
    // aborted calibration -> nothing to apply
    CHECK(dosing::calibrate_start(p, 5000) == nullptr);
    for (int i = 0; i < 20; ++i) sim::tick();
    dosing::stop(p);
    CHECK(sim::run_until_idle(p));
    CHECK(!dosing::status(p).calib_pending);
    CHECK_STR(dosing::status(p).last_result, "aborted");
    run = sim::last_event(history::Kind::CalibRun, 1);
    CHECK(run && std::strcmp(history::code_str(run->code), "aborted") == 0 && run->done_ul < 5000);
}

static void test_fault() {
    sim::reset();
    const int p = 1;
    const auto before = dosing::status(p);
    CHECK(dosing::dose(p, 10000, dosing::Trigger::Manual) == nullptr);
    for (int i = 0; i < 80; ++i) sim::tick();
    // driver reports short circuit: motion stops immediately
    auto& m = sim::motor[p];
    m.fault = "short_circuit";
    m.running = false;
    CHECK(sim::run_until_idle(p, 1));
    auto s = dosing::status(p);
    CHECK_STR(s.last_result, "fault");
    CHECK_STR(s.last_fault, "short_circuit");
    CHECK_STR(history::run_fault(*sim::last_event(history::Kind::Dose, p + 1)), "short_circuit");
    CHECK(s.state.retracted_mrev == 0);  // no retraction after a fault
    CHECK(s.used_today_ul == before.used_today_ul + s.last_done_ul);
    CHECK(s.last_done_ul > 0 && s.last_done_ul < 10000);
    // OTA lock during the move
    CHECK(dosing::dose(p, 10000, dosing::Trigger::Manual) == nullptr);
    for (int i = 0; i < 20; ++i) sim::tick();
    sim::locked = true;
    sim::motor[p].running = false;  // motion::lock stops immediately
    CHECK(sim::run_until_idle(p, 1));
    CHECK_STR(dosing::status(p).last_result, "locked");
    CHECK(!dosing::status(p).last_fault);  // the lock stopped it, no fault
    CHECK(!history::run_fault(*sim::last_event(history::Kind::Dose, p + 1)));
    CHECK(!dosing::busy());
}

// Pump on, without a daily limit
static void enable(int p) {
    auto s = dosing::settings(p);
    s.mode = dose::Mode::Auto;
    s.daily_limit_ul = 0;
    CHECK(dosing::set_settings(p, s) == nullptr);
}

// No motor connected: the driver shows it some revolutions after the start.
// What the steps "pumped" from its first sign on is credited again.
static void test_motor_open() {
    sim::reset();
    const int p = 3;
    enable(p);
    auto& m = sim::motor[p];
    // as the motion layer ends a move: from step `from` on the coil was open
    const auto stop_open = [&] {
        m.fault = motion::kMotorOpen;
        m.running = false;
    };
    const float upr = dose::ul_per_rev(dosing::settings(p));

    // in the main move
    CHECK(dosing::set_container(p, -1, 500000) == nullptr);
    auto before = dosing::status(p);
    CHECK(dosing::dose(p, 10000, dosing::Trigger::Schedule) == nullptr);
    m.open_from = 1000;
    for (int i = 0; i < 80; ++i) sim::tick();
    CHECK(m.position > 4000);
    stop_open();
    CHECK(sim::run_until_idle(p, 1));
    auto s = dosing::status(p);
    const uint32_t sure = dose::steps_to_ul(1000, upr, kSpr);
    CHECK_STR(s.last_result, "fault");
    CHECK_STR(s.last_fault, "motor_open");
    CHECK(sure > 0 && s.last_done_ul == sure && s.used_today_ul == before.used_today_ul + sure);
    CHECK(s.state.remaining_ul == int32_t(500000 - sure) && s.state.total_ul == before.state.total_ul + sure);
    auto* e = sim::last_event(history::Kind::Dose, p + 1);
    CHECK(e && e->target_ul == 10000 && e->done_ul == sure);
    CHECK(e && history::run_fault(*e) && std::strcmp(history::run_fault(*e), "motor_open") == 0);

    // a small dose: its main move is over before the driver is certain, that comes while retracting
    before = s;
    m.moves.clear();
    m.open_from = 300;
    CHECK(dosing::dose(p, 1000, dosing::Trigger::Schedule) == nullptr);
    while (dosing::status(p).phase == dosing::Phase::Main) sim::tick();
    CHECK(dosing::status(p).phase == dosing::Phase::Retract && m.moves.size() == 2);
    m.open_from = 0;  // the sign was there before this move started
    sim::tick();
    stop_open();
    CHECK(sim::run_until_idle(p, 1));
    s = dosing::status(p);
    const uint32_t sure2 = dose::steps_to_ul(300, upr, kSpr);
    CHECK_STR(s.last_fault, "motor_open");
    CHECK(s.last_done_ul == sure2 && s.used_today_ul == before.used_today_ul + sure2);
    CHECK(s.state.remaining_ul == before.state.remaining_ul - int32_t(sure2) && s.state.retracted_mrev == 0);

    // the same in a calibration run: there is nothing to measure
    m.open_from = 300;
    CHECK(dosing::calibrate_start(p, 1000) == nullptr);
    while (dosing::status(p).phase == dosing::Phase::Main) sim::tick();
    CHECK(dosing::status(p).calib_pending);
    m.open_from = 0;
    stop_open();
    CHECK(sim::run_until_idle(p, 1));
    CHECK(!dosing::status(p).calib_pending && dosing::status(p).last_done_ul == sure2);

    // an open load flag alone, with a motor that turns: everything counts
    before = dosing::status(p);
    m.open_from = 300;
    CHECK(dosing::dose(p, 1000, dosing::Trigger::Schedule) == nullptr);
    CHECK(sim::run_until_idle(p));
    s = dosing::status(p);
    CHECK_STR(s.last_result, "success");
    CHECK(!s.last_fault && s.last_done_ul == 1000 && s.used_today_ul == before.used_today_ul + 1000);
}

// A move that does not start (driver missing, speed refused, ...): the
// booking is undone, nothing runs and nothing is recorded
static void test_start_errors() {
    sim::reset();
    const int p = 3;
    enable(p);
    sim::events.clear();
    auto& m = sim::motor[p];
    const auto before = dosing::status(p);
    const struct {
        esp_err_t err;
        const char* code;
    } cases[] = {{ESP_ERR_NOT_FOUND, "driver_unavailable"},
                 {ESP_ERR_INVALID_ARG, "speed_out_of_range"},
                 {ESP_ERR_INVALID_STATE, "pump_busy"},
                 {ESP_FAIL, "internal_error"}};
    for (const auto& c : cases) {
        m.fail_move = static_cast<int>(m.moves.size());
        m.fail_err = c.err;
        CHECK_STR(dosing::dose(p, 1000, dosing::Trigger::Manual), c.code);
        const auto s = dosing::status(p);
        CHECK(s.activity == dosing::Activity::Idle);
        CHECK(s.used_today_ul == before.used_today_ul && s.state.total_ul == before.state.total_ul);
        CHECK(sim::stored[p].total_ul == before.state.total_ul);  // the store is set back as well
    }
    m.fail_move = static_cast<int>(m.moves.size());
    m.fail_err = ESP_ERR_NOT_FOUND;
    CHECK_STR(dosing::prime_start(p), "driver_unavailable");
    m.fail_move = static_cast<int>(m.moves.size());
    m.fail_err = ESP_FAIL;
    CHECK_STR(dosing::calibrate_start(p), "internal_error");
    CHECK(!dosing::busy() && sim::events.empty());
}

// Faults in the moves around the main move: compensation (unretract) and
// retraction, and a following move that does not start
static void test_fault_phases() {
    sim::reset();
    const int p = 3;
    auto& m = sim::motor[p];
    auto fault = [&](const char* why) {
        m.fault = why;
        m.running = false;
    };
    auto tick_to = [&](dosing::Phase ph) {
        for (int i = 0; i < 500 && dosing::status(p).phase != ph; ++i) sim::tick();
        CHECK(dosing::status(p).phase == ph);
    };
    CHECK(dosing::dose(p, 1000, dosing::Trigger::Manual) == nullptr);
    CHECK(sim::run_until_idle(p));
    CHECK(dosing::status(p).state.retracted_mrev == 250);

    // fault while compensating: nothing pumped, all credited, the position is unknown
    auto before = dosing::status(p);
    sim::run_for(2);  // ends in a later second than the dose before
    CHECK(dosing::dose(p, 1000, dosing::Trigger::Manual) == nullptr);
    CHECK(dosing::status(p).phase == dosing::Phase::Unretract);
    sim::tick();
    fault("short_circuit");
    CHECK(sim::run_until_idle(p, 1));
    auto s = dosing::status(p);
    CHECK_STR(s.last_result, "fault");
    CHECK(s.last_done_ul == 0 && s.used_today_ul == before.used_today_ul && s.state.total_ul == before.state.total_ul);
    CHECK(before.last_dose_at == before.last_at && s.last_dose_at == before.last_dose_at);  // nothing pumped: no dose
    CHECK(s.state.retracted_mrev == 0);
    auto* ev = sim::last_event(history::Kind::Dose, p + 1);
    CHECK(ev && std::strcmp(history::code_str(ev->code), "fault") == 0 && ev->done_ul == 0);

    // the main move does not start after the compensation
    CHECK(dosing::dose(p, 1000, dosing::Trigger::Manual) == nullptr);
    CHECK(sim::run_until_idle(p));
    before = dosing::status(p);
    CHECK(before.state.retracted_mrev == 250);
    m.fail_move = static_cast<int>(m.moves.size()) + 1;
    CHECK(dosing::dose(p, 1000, dosing::Trigger::Manual) == nullptr);
    CHECK(sim::run_until_idle(p));
    s = dosing::status(p);
    CHECK_STR(s.last_result, "fault");
    CHECK_STR(s.last_fault, "internal_error");
    CHECK(s.used_today_ul == before.used_today_ul && s.state.retracted_mrev == 0);

    // fault while retracting: the main move counts, the retraction only partly
    before = s;
    CHECK(dosing::dose(p, 1000, dosing::Trigger::Manual) == nullptr);
    tick_to(dosing::Phase::Retract);
    sim::tick();
    CHECK(m.running && m.position > 0 && m.position < kRetract);
    const uint32_t moved = m.position;
    fault("overtemperature");
    CHECK(sim::run_until_idle(p, 1));
    s = dosing::status(p);
    CHECK_STR(s.last_result, "fault");
    CHECK(s.last_done_ul == 1000 && s.used_today_ul == before.used_today_ul + 1000);
    CHECK(s.state.retracted_mrev == 250 * moved / kRetract);
    CHECK(sim::stored[p].retracted_mrev == s.state.retracted_mrev);

    // the retraction does not start: the dose is done, no retraction to compensate
    before = s;
    m.fail_move = static_cast<int>(m.moves.size()) + (before.state.retracted_mrev ? 2 : 1);
    CHECK(dosing::dose(p, 1000, dosing::Trigger::Manual) == nullptr);
    CHECK(sim::run_until_idle(p));
    s = dosing::status(p);
    CHECK_STR(s.last_result, "success");
    CHECK(s.last_done_ul == 1000 && s.state.retracted_mrev == 0);

    // stopped while compensating and the way back does not start: credited, position unknown
    CHECK(dosing::dose(p, 1000, dosing::Trigger::Manual) == nullptr);
    CHECK(sim::run_until_idle(p));
    before = dosing::status(p);
    CHECK(dosing::dose(p, 1000, dosing::Trigger::Manual) == nullptr);
    dosing::stop(p);
    m.fail_move = static_cast<int>(m.moves.size());
    CHECK(sim::run_until_idle(p));
    s = dosing::status(p);
    CHECK_STR(s.last_result, "aborted");
    CHECK(s.used_today_ul == before.used_today_ul && s.state.retracted_mrev == 0);
}

// The rest of the interface: stop priming, cancel a calibration, tube hours,
// service state, names
static void test_interface() {
    sim::reset();
    const int p = 4;
    enable(p);
    CHECK_STR(dosing::prime_stop(7), "invalid_param");
    CHECK_STR(dosing::drain_stop(7), "invalid_param");
    CHECK_STR(dosing::prime_stop(p), "not_priming");
    CHECK_STR(dosing::drain_stop(p), "not_draining");
    CHECK(dosing::prime_start(p) == nullptr);
    CHECK(dosing::prime_start(p) == nullptr);  // again = heartbeat
    CHECK(dosing::service() && dosing::busy());
    // a beat or stop of draining leaves priming alone
    CHECK_STR(dosing::drain_beat(p), "not_draining");
    CHECK_STR(dosing::drain_stop(p), "not_draining");
    for (int i = 0; i < 10; ++i) {
        sim::tick();
        if (i % 5 == 0) CHECK(dosing::prime_beat(p) == nullptr);
    }
    CHECK(dosing::status(p).activity == dosing::Activity::Priming);
    CHECK(dosing::prime_stop(p) == nullptr);
    CHECK(sim::run_until_idle(p, 2));
    CHECK_STR(dosing::status(p).last_result, "success");
    CHECK(!dosing::service());
    // a priming stop that comes late leaves a dose and a calibration run that started since alone
    CHECK(dosing::dose(p, 1000, dosing::Trigger::Schedule) == nullptr);
    sim::tick();
    CHECK_STR(dosing::prime_stop(p), "not_priming");
    CHECK(sim::run_until_idle(p));
    CHECK_STR(dosing::status(p).last_result, "success");
    CHECK(dosing::status(p).last_done_ul == 1000);
    CHECK(dosing::calibrate_start(p, 5000) == nullptr);
    sim::tick();
    CHECK_STR(dosing::prime_stop(p), "not_priming");
    CHECK(sim::run_until_idle(p));
    CHECK(dosing::status(p).calib_pending && dosing::status(p).last_done_ul == 5000);
    dosing::calibrate_cancel(p);
    // stop_all ends every job
    CHECK(dosing::prime_start(p) == nullptr);
    CHECK(dosing::dose(0, 20000, dosing::Trigger::Manual) == nullptr);
    sim::tick();
    dosing::stop_all();
    CHECK(sim::run_until_idle(p, 2) && sim::run_until_idle(0, 2));
    CHECK(!dosing::busy());
    // a cancelled calibration run cannot be applied
    CHECK(dosing::calibrate_start(p, 5000) == nullptr);
    CHECK(sim::run_until_idle(p));
    CHECK(dosing::status(p).calib_pending);
    dosing::calibrate_cancel(p);
    dosing::calibrate_cancel(9);
    CHECK_STR(dosing::calibrate_apply(p, 5000), "no_calibration_run");
    // tube hours: 0 = new tube
    CHECK_STR(dosing::set_tube_hours(p, 100001), "invalid_param");
    CHECK_STR(dosing::set_tube_hours(9, 1), "invalid_param");
    CHECK(dosing::set_tube_hours(p, 12) == nullptr);
    CHECK(sim::stored[p].tube_ms == 12 * 3600000ULL && !(sim::stored[p].flags & dose::kTubeChanged));
    CHECK(dosing::set_tube_hours(p, 0) == nullptr);
    CHECK(sim::stored[p].tube_ms == 0 && (sim::stored[p].flags & dose::kTubeChanged));
    const auto* tube = sim::last_event(history::Kind::Tube, p + 1);
    CHECK(tube && tube->value == 0);
    // names in the API and in the log
    CHECK_STR(dosing::activity_str(dosing::Activity::Calibrating), "calibrating");
    CHECK_STR(dosing::activity_str(dosing::Activity::Idle), "idle");
    CHECK_STR(dosing::phase_str(dosing::Phase::Unretract), "unretract");
    CHECK_STR(dosing::phase_str(dosing::Phase::None), "none");
    CHECK_STR(dosing::trigger_str(dosing::Trigger::Mqtt), "mqtt");
    CHECK_STR(dosing::trigger_str(dosing::Trigger::Manual), "manual");
}

// The switch of Home Assistant changes the mode and nothing else
static void test_set_automatic() {
    sim::reset();
    const int p = 2;
    const auto before = dosing::settings(p);
    CHECK(before.mode == dose::Mode::Auto);
    const auto only_mode = [&](dose::Mode m) {
        auto s = dosing::settings(p);
        const bool same = s.mode == m;
        s.mode = before.mode;
        return same && std::memcmp(&s, &before, sizeof(s)) == 0;
    };
    using history::Source;
    CHECK(dosing::set_automatic(p, false, Source::Mqtt) == nullptr && only_mode(dose::Mode::ManualOnly));
    const auto* e = sim::last_event(history::Kind::Mode, p + 1);
    CHECK(e && e->source == Source::Mqtt && e->value == static_cast<int32_t>(dose::Mode::ManualOnly));
    // sent again: nothing to save, no entry
    const size_t events = sim::events.size();
    sim::settings_err = ESP_FAIL;
    CHECK(dosing::set_automatic(p, false, Source::Mqtt) == nullptr && sim::events.size() == events);
    CHECK_STR(dosing::set_automatic(p, true, Source::Mqtt), "storage_error");
    CHECK(only_mode(dose::Mode::ManualOnly) && sim::events.size() == events);
    sim::settings_err = ESP_OK;
    // switched off: stays off
    auto s = dosing::settings(p);
    s.mode = dose::Mode::Disabled;
    CHECK(dosing::set_settings(p, s) == nullptr);
    CHECK_STR(dosing::set_automatic(p, true, Source::Mqtt), "pump_disabled");
    CHECK_STR(dosing::set_automatic(p, false, Source::Mqtt), "pump_disabled");
    CHECK(only_mode(dose::Mode::Disabled) && sim::events.size() == events);
    s.mode = dose::Mode::ManualOnly;
    CHECK(dosing::set_settings(p, s) == nullptr);
    CHECK(dosing::set_automatic(p, true, Source::Mqtt) == nullptr && only_mode(dose::Mode::Auto));
    CHECK_STR(dosing::set_automatic(5, true, Source::Mqtt), "invalid_param");
}

// What cannot be saved does not take effect: the next start would bring the old value back
static void test_storage_error() {
    sim::reset();
    const int p = 4;
    enable(p);
    CHECK(dosing::set_container(p, 400000, 500000) == nullptr);
    CHECK(dosing::calibrate_start(p, 5000) == nullptr);
    CHECK(sim::run_until_idle(p));
    const auto before = dosing::status(p);
    const size_t events = sim::events.size();
    const auto unchanged = [&] {
        const auto s = dosing::status(p);
        return std::memcmp(&s.settings, &before.settings, sizeof(s.settings)) == 0 &&
               std::memcmp(&s.state, &before.state, sizeof(s.state)) == 0 && sim::events.size() == events;
    };
    sim::settings_err = sim::eng_err = ESP_FAIL;
    CHECK_STR(dosing::calibrate_apply(p, 4000), "storage_error");
    CHECK(unchanged() && dosing::status(p).calib_pending);  // can be applied again
    CHECK_STR(dosing::set_container(p, -1, 800000), "storage_error");
    CHECK(unchanged());
    // a dose runs on: the mode "off" is not in effect
    CHECK(dosing::dose(p, 10000, dosing::Trigger::Manual) == nullptr);
    auto s = before.settings;
    std::strcpy(s.name, "KH");
    s.mode = dose::Mode::Disabled;
    CHECK_STR(dosing::set_settings(p, s, history::Source::Manual), "storage_error");
    s = dosing::settings(p);
    CHECK(std::memcmp(&s, &before.settings, sizeof(s)) == 0 && sim::events.size() == events);
    CHECK(sim::run_until_idle(p));
    CHECK_STR(dosing::status(p).last_result, "success");
    CHECK(dosing::status(p).last_done_ul == 10000);
    const auto eng = dosing::engineering();
    auto e = eng;
    e.min_dose_ul = 5000;
    CHECK_STR(dosing::set_engineering(e), "storage_error");
    CHECK(dosing::engineering().min_dose_ul == eng.min_dose_ul);
    // and once it can be saved again
    sim::settings_err = sim::eng_err = ESP_OK;
    CHECK(dosing::calibrate_apply(p, 4000) == nullptr);
    CHECK(!dosing::status(p).calib_pending && dosing::settings(p).ul_per_rev < dose::ul_per_rev(before.settings));
    CHECK(dosing::set_engineering(e) == nullptr && dosing::engineering().min_dose_ul == 5000);
    CHECK(dosing::set_engineering(eng) == nullptr);
    CHECK(dosing::set_container(p, 0, 0) == nullptr);
    s = dosing::settings(p);
    s.ul_per_rev = 0.0f;
    CHECK(dosing::set_settings(p, s) == nullptr);
}

// Start guard of the device (24 V supply)
static const char* g_guard = nullptr;

static void test_start_guard() {
    sim::reset();
    const int p = 0;
    dosing::set_start_guard([]() -> const char* { return g_guard; });
    g_guard = "supply_low";
    CHECK_STR(dosing::dose(p, 10000, dosing::Trigger::Manual), "supply_low");
    CHECK_STR(dosing::prime_start(p), "supply_low");
    CHECK(!dosing::busy());
    // a running dose goes on when the supply sags, starts are blocked
    g_guard = nullptr;
    CHECK(dosing::dose(p, 10000, dosing::Trigger::Manual) == nullptr);
    for (int i = 0; i < 20; ++i) sim::tick();
    g_guard = "supply_low";
    CHECK(sim::run_until_idle(p));
    CHECK_STR(dosing::status(p).last_result, "success");
    // 24 V lost during the move: the supply lock stops it, the result names the reason
    g_guard = nullptr;
    CHECK(dosing::dose(p, 10000, dosing::Trigger::Manual) == nullptr);
    for (int i = 0; i < 20; ++i) sim::tick();
    g_guard = "supply_missing";
    sim::locked = true;
    sim::motor[p].running = false;
    CHECK(sim::run_until_idle(p, 1));
    CHECK_STR(dosing::status(p).last_result, "supply_missing");
    CHECK_STR(dosing::dose(p, 10000, dosing::Trigger::Manual), "supply_missing");
    g_guard = nullptr;
    dosing::set_start_guard(nullptr);
    sim::locked = false;
}

// A restored backup: no job starts until all of it is in effect
static void test_hold() {
    sim::reset();
    sim::now_us += 600 * 1000000LL;
    {
        const dosing::Hold hold;
        CHECK(hold);
        CHECK_STR(dosing::dose(0, 1000, dosing::Trigger::Manual), "locked");
        CHECK_STR(dosing::prime_start(1), "locked");
        CHECK_STR(dosing::calibrate_start(2), "locked");
        CHECK(!dosing::busy());
        CHECK(dosing::set_settings(0, dosing::settings(0)) == nullptr);  // the settings may change
        {
            const dosing::Hold second;
            CHECK(!second);
        }
        CHECK_STR(dosing::dose(0, 1000, dosing::Trigger::Manual), "locked");  // still held by the first
    }
    CHECK(dosing::dose(0, 1000, dosing::Trigger::Manual) == nullptr);
    {
        const dosing::Hold hold;  // a job runs: nothing is held
        CHECK(!hold);
        CHECK(dosing::dose(1, 1000, dosing::Trigger::Manual) == nullptr);
    }
    CHECK(sim::run_until_idle(0) && sim::run_until_idle(1));
}

static void test_engineering() {
    sim::reset();
    auto e = dosing::engineering();
    CHECK(e.retract_mrev == 250 && e.calib_target_ul == 10000 && e.tier_rpm[0] == 100 && e.tier_rpm[2] == 300);
    e.retract_mrev = 500;
    e.tier_rpm[1] = 250;
    CHECK(dosing::set_engineering(e) == nullptr);
    // pump 3 with its own retraction, pump 4 global
    auto s = dosing::settings(2);
    s.retract_mrev = 100;
    CHECK(dosing::set_settings(2, s) == nullptr);
    auto s4 = dosing::settings(3);
    s4.mode = dose::Mode::Auto;  // still disabled from the limit test
    CHECK(dosing::set_settings(3, s4) == nullptr);
    sim::motor[2].moves.clear();
    sim::motor[3].moves.clear();
    CHECK(dosing::dose(2, 1000, dosing::Trigger::Manual) == nullptr);
    CHECK(dosing::dose(3, 1000, dosing::Trigger::Manual) == nullptr);  // parallel
    CHECK(sim::run_until_idle(2) && sim::run_until_idle(3));
    CHECK(sim::motor[2].moves.back() == -320);   // 0.1 rev
    CHECK(sim::motor[3].moves.back() == -1600);  // 0.5 rev global
    CHECK(sim::motor[3].sps == 250u * kSpr / 60);  // tier "normal" = 250 rpm
    e.tier_rpm[2] = 700;
    CHECK_STR(dosing::set_engineering(e), "invalid_param");
    // container thresholds: defaults, own values, alarm not above warning
    e = dosing::engineering();
    CHECK(e.warn_days == 7 && e.low_days == 4);
    CHECK(dose::warn_days(s, e) == 7 && dose::low_days(s, e) == 4);
    s.warn_days = 14;
    s.low_days = 5;
    CHECK(dosing::set_settings(2, s) == nullptr);
    CHECK(dose::warn_days(dosing::settings(2), e) == 14 && dose::low_days(dosing::settings(2), e) == 5);
    s.warn_days = 0;  // default 7 below own alarm 10
    s.low_days = 10;
    CHECK_STR(dosing::set_settings(2, s), "invalid_param");
    s.warn_days = 61;
    s.low_days = 0;
    CHECK_STR(dosing::set_settings(2, s), "invalid_param");
    // new defaults bring a pump with an own warning of 5 days there (alarm 4 -> 8): its other settings
    // can still be changed, its thresholds only to a valid pair
    s.warn_days = 5;
    CHECK(dosing::set_settings(2, s) == nullptr);
    auto higher = e;
    higher.warn_days = 10;
    higher.low_days = 8;
    CHECK(dosing::set_engineering(higher) == nullptr);
    s.mode = dose::Mode::ManualOnly;
    CHECK(dosing::set_settings(2, s) == nullptr && dosing::settings(2).mode == dose::Mode::ManualOnly);
    s.warn_days = 6;
    CHECK_STR(dosing::set_settings(2, s), "invalid_param");
    CHECK(dosing::settings(2).warn_days == 5);
    s.warn_days = 9;
    s.mode = dose::Mode::Auto;
    CHECK(dosing::set_settings(2, s) == nullptr && dosing::settings(2).warn_days == 9);
    CHECK(dosing::set_engineering(e) == nullptr);
    auto bad = e;
    bad.low_days = 8;
    CHECK_STR(dose::validate(bad, 600), "low_days");
    bad = e;
    bad.warn_days = 61;
    CHECK_STR(dose::validate(bad, 600), "warn_days");
    bad = e;
    bad.warn_days = bad.low_days = 0;  // both off
    CHECK(dose::validate(bad, 600) == nullptr);
    s.warn_days = 0;
    s.low_days = 0;

    // calibration reminder: default 3 months, 0 = off, at most 24
    dose::PumpSettings c;
    CHECK(c.recal_months == 3);
    c.ul_per_rev = 340.0f;
    c.calibrated_at = 1790000000;
    const int64_t month = 2629746;
    CHECK(!dose::calibration_due(c, c.calibrated_at + 3 * month - 1));
    CHECK(dose::calibration_due(c, c.calibrated_at + 3 * month));
    CHECK(!dose::calibration_due(c, 0));                     // no valid time
    CHECK(!dose::calibration_due(c, c.calibrated_at - 10));  // clock behind
    c.recal_months = 12;
    CHECK(!dose::calibration_due(c, c.calibrated_at + 11 * month));
    CHECK(dose::calibration_due(c, c.calibrated_at + 12 * month));
    c.recal_months = 0;
    CHECK(!dose::calibration_due(c, c.calibrated_at + 100 * month));
    c.recal_months = 3;
    c.calibrated_at = 0;  // never calibrated: no reminder
    CHECK(!dose::calibration_due(c, 1800000000));
    s.recal_months = 25;
    CHECK_STR(dosing::set_settings(2, s), "invalid_param");
    s.recal_months = 24;
    CHECK(dosing::set_settings(2, s) == nullptr && dosing::settings(2).recal_months == 24);
    s.recal_months = 3;
    CHECK(dosing::set_settings(2, s) == nullptr);
}

// Retraction switched off (factory default): a pending retraction is
// compensated once, afterwards no retraction at all
static void test_retract_off() {
    sim::reset();
    CHECK(dose::PumpSettings{}.retract_mrev == 0);
    auto s = dosing::settings(3);
    CHECK(s.retract_mrev == -1 && dosing::status(3).state.retracted_mrev == 500);  // from test_engineering
    s.retract_mrev = 0;
    CHECK(dosing::set_settings(3, s) == nullptr);
    auto& m = sim::motor[3];
    CHECK(dosing::dose(3, 1000, dosing::Trigger::Manual) == nullptr);
    CHECK(sim::run_until_idle(3));
    CHECK(m.moves.size() == 2 && m.moves[0] == 1600 && m.moves[1] > 0);  // compensate, main move
    CHECK(dosing::status(3).state.retracted_mrev == 0);
    m.moves.clear();
    CHECK(dosing::dose(3, 1000, dosing::Trigger::Manual) == nullptr);
    CHECK(sim::run_until_idle(3));
    CHECK(m.moves.size() == 1 && m.moves[0] > 0);  // main move only
    CHECK(dosing::status(3).state.retracted_mrev == 0);
    s.retract_mrev = -1;  // back to global for the following tests
    CHECK(dosing::set_settings(3, s) == nullptr);
}

static void test_locks() {
    sim::reset();
    for (int p = 0; p < 3; ++p) {
        auto s = dosing::settings(p);
        s.mode = dose::Mode::Auto;
        s.daily_limit_ul = 0;
        CHECK(dosing::set_settings(p, s) == nullptr);
    }
    sched::Locks l;
    l.count = 1;
    l.rules[0] = sched::LockRule{0, 1, 5};  // pump 1 <-> pump 2: 5 min
    dosing::set_locks(l);
    int64_t retry = 0;
    // earlier tests ended jobs a few seconds ago: the lock applies right away
    CHECK_STR(dosing::dose(0, 1000, dosing::Trigger::Manual, -1, &retry), "collision_lock");
    CHECK(retry == sched::lock_start(dosing::status(1).state.last_end) + 300);
    sim::now_us += 600 * 1000000LL;
    CHECK(dosing::dose(0, 1000, dosing::Trigger::Manual) == nullptr);
    CHECK_STR(dosing::dose(1, 1000, dosing::Trigger::Manual, -1, &retry), "collision_lock");
    CHECK(retry == INT64_MAX);  // pump 1 still running, end unknown
    CHECK(sim::run_until_idle(0));
    const int64_t end = dosing::status(0).state.last_end;
    CHECK(end > 0 && sim::stored[0].last_end == end);  // saved with the end of the job
    CHECK_STR(dosing::dose(1, 1000, dosing::Trigger::Schedule, -1, &retry), "collision_lock");
    CHECK(retry == sched::lock_start(end) + 300);
    // no rule for pump 3
    CHECK(dosing::dose(2, 1000, dosing::Trigger::Manual) == nullptr);
    CHECK(sim::run_until_idle(2));
    // priming is not affected
    CHECK(dosing::prime_start(1) == nullptr);
    dosing::stop(1);
    CHECK(sim::run_until_idle(1, 5));
    sim::now_us += 300 * 1000000LL;  // lock time over
    CHECK(dosing::dose(1, 1000, dosing::Trigger::Manual) == nullptr);
    CHECK(sim::run_until_idle(1));
    // symmetric: now pump 1 has to wait for pump 2
    CHECK_STR(dosing::dose(0, 1000, dosing::Trigger::Api, -1, &retry), "collision_lock");
    CHECK(retry == sched::lock_start(dosing::status(1).state.last_end) + 300);
    // without a valid clock only running pumps count
    sim::time_valid = false;
    CHECK(dosing::dose(0, 1000, dosing::Trigger::Manual) == nullptr);
    CHECK_STR(dosing::dose(1, 1000, dosing::Trigger::Manual, -1, &retry), "collision_lock");
    CHECK(sim::run_until_idle(0));
    CHECK(dosing::status(0).last_at == 0);  // the time of its end is unknown
    sim::time_valid = true;
    dosing::set_locks(sched::Locks{});
    CHECK(dosing::dose(1, 1000, dosing::Trigger::Manual) == nullptr);
    CHECK(sim::run_until_idle(1));
    // run-time parameters for the schedule check
    const auto rp = dosing::run_params(2);
    CHECK(rp.rpm == 250 && rp.retract_mrev == 100 && rp.accel_rpm_s == 600);
    CHECK(rp.ul_per_rev > 0);
}

// Priming and calibration go into a glass or the measuring cup: they neither
// wait for a lock time nor start one, only a dose holds the other pump
static void test_locks_service() {
    sim::reset();
    sched::Locks l;
    l.count = 1;
    l.rules[0] = sched::LockRule{0, 1, 5};  // pump 1 <-> pump 2: 5 min
    dosing::set_locks(l);
    sim::now_us += 600 * 1000000LL;  // the doses of the tests before are over
    // calibration of pump 2: pump 1 doses meanwhile and right after it
    CHECK(dosing::calibrate_start(1) == nullptr);
    CHECK(dosing::dose(0, 1000, dosing::Trigger::Manual) == nullptr);
    CHECK(sim::run_until_idle(0) && sim::run_until_idle(1));
    CHECK(dosing::status(1).calib_pending);
    CHECK(dosing::dose(0, 1000, dosing::Trigger::Manual) == nullptr);
    CHECK(sim::run_until_idle(0));
    dosing::calibrate_cancel(1);
    // priming of pump 2 likewise
    CHECK(dosing::prime_start(1) == nullptr);
    CHECK(dosing::dose(0, 1000, dosing::Trigger::Manual) == nullptr);
    CHECK(dosing::prime_stop(1) == nullptr);
    CHECK(sim::run_until_idle(1, 5) && sim::run_until_idle(0));
    CHECK(dosing::dose(0, 1000, dosing::Trigger::Manual) == nullptr);
    CHECK(sim::run_until_idle(0));
    // a dose of pump 2 holds pump 1 while it runs and for the lock time after it
    sim::now_us += 600 * 1000000LL;  // the doses of pump 1 are over
    int64_t retry = 0;
    CHECK(dosing::dose(1, 1000, dosing::Trigger::Manual) == nullptr);
    CHECK_STR(dosing::dose(0, 1000, dosing::Trigger::Manual, -1, &retry), "collision_lock");
    CHECK(retry == INT64_MAX);
    CHECK(sim::run_until_idle(1));
    CHECK_STR(dosing::dose(0, 1000, dosing::Trigger::Manual, -1, &retry), "collision_lock");
    CHECK(retry == sched::lock_start(dosing::status(1).state.last_end) + 300);
    dosing::set_locks(sched::Locks{});
}

// The clock ran days ahead while pumps dosed and is set right then: their doses count as of now, so
// neither the lock time nor the daily limit holds a pump until the clock gets there again
static void test_clock_ahead() {
    const auto old = dosing::engineering();
    for (const auto mode : {dose::LimitMode::CalendarDay, dose::LimitMode::Rolling24h}) {
        sim::reset();
        auto eng = old;
        eng.limit_mode = mode;
        CHECK(dosing::set_engineering(eng) == nullptr);
        sched::Locks l;
        l.count = 1;
        l.rules[0] = sched::LockRule{0, 1, 5};  // pump 1 <-> pump 2: 5 min
        dosing::set_locks(l);
        auto s = dosing::settings(0);
        s.daily_limit_ul = 2000;
        CHECK(dosing::set_settings(0, s) == nullptr);
        dosing::clear_today();
        const int64_t ahead = 30 * 86400;
        sim::utc_offset += ahead;
        CHECK(dosing::dose(0, 2000, dosing::Trigger::Manual) == nullptr);  // all of its limit
        CHECK(sim::run_until_idle(0));
        sim::now_us += 600 * 1000000LL;
        CHECK(dosing::dose(1, 1000, dosing::Trigger::Manual) == nullptr);
        CHECK(sim::run_until_idle(1));
        sim::utc_offset -= ahead;
        // the lock time to pump 2 starts now and ends like any other
        const int64_t now = sim::utc();
        int64_t retry = 0;
        CHECK_STR(dosing::dose(0, 1000, dosing::Trigger::Manual, -1, &retry), "collision_lock");
        CHECK(retry == sched::lock_start(now) + 300 && sim::stored[1].last_end == now);
        const int saves = sim::saves[0] + sim::saves[1];
        sim::now_us += 300 * 1000000LL;
        // the amount still counts today, not on the days to come
        CHECK_STR(dosing::dose(0, 1000, dosing::Trigger::Manual), "daily_limit");
        CHECK(sim::saves[0] + sim::saves[1] == saves);  // moved and saved once
        CHECK(dosing::status(0).used_today_ul == 2000);
        sim::now_us += 86400 * 1000000LL;
        CHECK(dosing::status(0).used_today_ul == 0);
        CHECK(dosing::dose(0, 2000, dosing::Trigger::Manual) == nullptr);
        CHECK(sim::run_until_idle(0) && dosing::status(0).used_today_ul == 2000);
        s.daily_limit_ul = 0;
        CHECK(dosing::set_settings(0, s) == nullptr);
    }
    CHECK(dosing::set_engineering(old) == nullptr);
    dosing::set_locks(sched::Locks{});
}

// Direction and driver configuration: only while no job of the pump runs, and
// saved before anything else changes
static void test_pump_config() {
    sim::reset();
    using history::Kind;
    using history::Source;
    const int p = 2;
    auto s = dosing::settings(p);
    // 1. idle: turned, saved and recorded together with the other settings
    std::strcpy(s.name, "Mg");
    CHECK(dosing::set_settings(p, s, Source::Api, dosing::Direction::Ccw) == nullptr);
    CHECK(sim::config[p].driver.invert && sim::hw_saved[p].driver.invert);
    auto* e = sim::last_event(Kind::Settings, p + 1);
    CHECK(e && e->value == (history::kChName | history::kChDirection | history::kChNowCcw));
    int saves = sim::hw_saves[p];
    CHECK(dosing::set_settings(p, s, Source::Api, dosing::Direction::Ccw) == nullptr);  // already so
    CHECK(sim::hw_saves[p] == saves && sim::events.size() == 1);
    CHECK_STR(dosing::set_settings(p, s, Source::Api, static_cast<dosing::Direction>(3)), "invalid_param");

    // 2. between two moves of a dose the motor stands still, the job goes on
    CHECK(dosing::dose(p, 1000, dosing::Trigger::Manual) == nullptr);
    while (sim::motor[p].running) sim::advance(20000);  // the first move ends, the engine has not ticked yet
    CHECK(dosing::status(p).activity == dosing::Activity::Dosing && sim::motor[p].moves.size() == 1);
    const size_t events = sim::events.size();
    auto other = s;
    other.name[0] = 0;
    CHECK_STR(dosing::set_settings(p, other, Source::Api, dosing::Direction::Cw), "pump_busy");
    auto c = sim::config[p];
    c.driver.run_ma = 700;
    CHECK_STR(dosing::set_pump_config(p, c), "pump_busy");
    CHECK(sim::config[p].driver.invert && sim::config[p].driver.run_ma == 600 && sim::hw_saves[p] == saves);
    CHECK(std::strcmp(dosing::settings(p).name, "Mg") == 0 && sim::events.size() == events);
    CHECK(sim::run_until_idle(p));
    CHECK_STR(dosing::status(p).last_result, "success");
    CHECK(dosing::set_settings(p, other, Source::Api, dosing::Direction::Cw) == nullptr);  // now it may
    CHECK(!sim::config[p].driver.invert && !sim::hw_saved[p].driver.invert);
    e = sim::last_event(Kind::Settings, p + 1);
    CHECK(e && e->value == (history::kChName | history::kChDirection));

    // 3. a raw move of the engineering page is no job, but the motor runs
    sim::motor[p].running = true;
    CHECK_STR(dosing::set_pump_config(p, c), "pump_busy");
    sim::motor[p].running = false;

    // 4. the driver configuration cannot be saved: the old one stays in effect, nothing else changes
    sim::hw_err = ESP_FAIL;
    const size_t before = sim::events.size();
    CHECK_STR(dosing::set_settings(p, s, Source::Api, dosing::Direction::Ccw), "storage_error");
    CHECK_STR(dosing::set_pump_config(p, c), "storage_error");
    CHECK(!sim::config[p].driver.invert && sim::config[p].driver.run_ma == 600);
    CHECK(dosing::settings(p).name[0] == 0 && sim::events.size() == before);
    sim::hw_err = ESP_OK;

    // 5. the settings cannot be saved after turning: the direction stays and is recorded
    sim::settings_err = ESP_FAIL;
    CHECK_STR(dosing::set_settings(p, s, Source::Api, dosing::Direction::Ccw), "storage_error");
    CHECK(sim::config[p].driver.invert && sim::hw_saved[p].driver.invert);
    e = sim::last_event(Kind::Settings, p + 1);
    CHECK(sim::events.size() == before + 1 && e && e->value == (history::kChDirection | history::kChNowCcw));
    sim::settings_err = ESP_OK;

    // 6. invalid values; a driver that does not answer gets them later, they are saved
    c = sim::config[p];
    c.driver.hold_ma = c.driver.run_ma + 1;
    CHECK_STR(dosing::set_pump_config(p, c), "invalid_param");
    c.driver.hold_ma = 0;
    c.driver.run_ma = 700;
    sim::driver_err = ESP_ERR_TIMEOUT;
    esp_err_t drv = ESP_OK;
    CHECK(dosing::set_pump_config(p, c, &drv) == nullptr && drv == ESP_ERR_TIMEOUT);
    CHECK(sim::config[p].driver.run_ma == 700 && sim::hw_saved[p].driver.run_ma == 700);
    sim::driver_err = ESP_OK;
    CHECK(dosing::set_pump_config(p, c, &drv) == nullptr && drv == ESP_OK);
    CHECK_STR(dosing::set_pump_config(5, c), "invalid_param");
}

// Speed and microsteps saved before they were checked together (speed_too_high): the pump goes on
// dosing, at the highest speed, and the lock times count on that one
static void test_too_many_steps() {
    sim::reset();
    const int p = 2;
    const auto eng = dosing::engineering();
    auto e = eng;
    e.tier_rpm[1] = e.tier_rpm[2] = 600;
    CHECK(dosing::set_engineering(e) == nullptr && dosing::settings(p).speed_tier == 1);
    const auto before = sim::config[p];
    CHECK(before.max_sps() == 32000 && dosing::run_params(p).rpm == 600);
    auto c = before;
    c.driver.microsteps = 64;
    CHECK(c.max_sps() == 100000 && dosing::set_pump_config(p, c) == nullptr);
    CHECK(dosing::run_params(p).rpm == 468 && dosing::run_params(p).accel_rpm_s == 600);
    CHECK(dosing::dose(p, 5000, dosing::Trigger::Schedule) == nullptr);
    CHECK(sim::motor[p].sps == 468 * 12800 / 60 && static_cast<int>(dosing::status(p).rpm) == 468);
    CHECK(sim::run_until_idle(p));
    CHECK_STR(dosing::status(p).last_result, "success");
    CHECK(dosing::prime_start(p) == nullptr && sim::motor[p].sps == 468 * 12800 / 60);
    CHECK(dosing::prime_stop(p) == nullptr && sim::run_until_idle(p));
    CHECK(dosing::set_pump_config(p, before) == nullptr && dosing::set_engineering(eng) == nullptr);
}

// A dose that failed is an alarm until one succeeds, whatever happens in between
static void test_dose_alarm() {
    sim::reset();
    constexpr int p = 2;
    enable(p);
    auto& m = sim::motor[p];
    const auto alarm = [] { return dosing::status(p).dose_alarm; };
    const auto start = [] { CHECK(dosing::dose(p, 1000, dosing::Trigger::Schedule) == nullptr); };
    const auto fault = [&] {
        sim::tick();
        m.fault = "short_circuit";
        m.running = false;
        CHECK(sim::run_until_idle(p));
        CHECK_STR(dosing::status(p).last_result, "fault");
    };
    start();
    CHECK(sim::run_until_idle(p) && !alarm());
    start();
    fault();
    CHECK_STR(alarm(), "fault");
    CHECK(sim::alarm[p] == history::code_of("fault"));  // saved: a restart does not end it

    // stopped by the user, or no dose at all: says nothing about the next one
    start();
    dosing::stop(p);
    CHECK(sim::run_until_idle(p));
    CHECK_STR(dosing::status(p).last_result, "aborted");
    CHECK(dosing::calibrate_start(p) == nullptr);
    CHECK(sim::run_until_idle(p));
    CHECK_STR(dosing::status(p).last_result, "success");
    dosing::calibrate_cancel(p);
    CHECK_STR(alarm(), "fault");

    // the scheduler tells of doses that did not start: a missed one does not hide the fault
    dosing::set_dose_alarm(p, "missed");
    CHECK_STR(alarm(), "fault");
    dosing::set_dose_alarm(p, "driver_unavailable");
    CHECK_STR(alarm(), "driver_unavailable");
    start();
    CHECK(sim::run_until_idle(p));
    CHECK(!alarm() && sim::alarm[p] == 0);

    dosing::set_dose_alarm(p, "missed");
    CHECK_STR(alarm(), "missed");
    dosing::set_dose_alarm(p, "delay_timeout");  // the newest of the same kind
    CHECK_STR(alarm(), "delay_timeout");
    const int saves = sim::saves[p];
    dosing::set_dose_alarm(p, "delay_timeout");
    // they have an alarm of their own, or are intended
    for (const char* r : {"daily_limit", "container_empty", "pump_disabled", "pump_manual_only", "aborted"})
        dosing::set_dose_alarm(p, r);
    dosing::set_dose_alarm(p, nullptr);
    CHECK_STR(alarm(), "delay_timeout");
    CHECK(sim::saves[p] == saves);                    // nothing new, nothing written
    dosing::set_dose_alarm(p, "speed_out_of_range");  // the history has no name for it
    CHECK_STR(alarm(), "fault");
    CHECK(sim::saves[p] == saves + 1);
    dosing::clear_dose_alarm(p);
    dosing::clear_dose_alarm(p);
    CHECK(!alarm() && sim::alarm[p] == 0 && sim::saves[p] == saves + 2);

    // 24 V gone during the dose: that is the reason, not a fault of the pump
    dosing::set_start_guard([]() -> const char* { return g_guard; });
    g_guard = nullptr;
    start();
    sim::tick();
    g_guard = "supply_missing";
    m.fault = "driver_lost";
    m.running = false;
    CHECK(sim::run_until_idle(p));
    CHECK_STR(alarm(), "supply_missing");
    g_guard = nullptr;
    dosing::set_start_guard(nullptr);
    dosing::clear_dose_alarm(p);
    // a fault while priming is no dose that failed
    CHECK(dosing::prime_start(p) == nullptr);
    fault();
    CHECK(!alarm());
    for (int i : {-1, kMaxPumps}) {
        dosing::set_dose_alarm(i, "missed");
        dosing::clear_dose_alarm(i);
    }
}

// A driver that does not answer: nothing is booked, and after a while it is an alarm
static void test_driver_silent() {
    sim::reset();
    constexpr int p = 4;
    enable(p);
    CHECK(!dosing::driver_silent(p));
    sim::motor[p].silent_ms = alarms::kDriverSilentS * 1000 - 1;
    CHECK(!dosing::driver_silent(p));
    sim::motor[p].silent_ms = alarms::kDriverSilentS * 1000;
    CHECK(dosing::driver_silent(p) && !dosing::driver_silent(p - 1));
    hwconfig::g_fitted = 0x0F;  // not fitted: it is never asked
    CHECK(!dosing::driver_silent(p));
    hwconfig::g_fitted = 0x1F;

    sim::motor[p].no_driver = true;
    const int saves = sim::saves[p];
    const uint64_t before = dosing::status(p).state.total_ul;
    CHECK_STR(dosing::dose(p, 1000, dosing::Trigger::Schedule), "driver_unavailable");
    CHECK(sim::saves[p] == saves && dosing::status(p).state.total_ul == before);
    CHECK(!dosing::status(p).dose_alarm);  // up to whoever started it
    sim::reset();
}

// Before a requested restart (main.cpp prepare_restart) the start guard blocks new jobs and
// stop_all() stops the running ones as the stop button does: a dose credits what it did not
// pump, and the history records it as aborted (not as locked)
static void test_stop_for_restart() {
    sim::reset();
    dosing::set_start_guard([]() -> const char* { return g_guard; });
    const auto before = dosing::status(0);
    CHECK(dosing::dose(0, 20000, dosing::Trigger::Schedule) == nullptr);
    CHECK(dosing::prime_start(1) == nullptr);
    for (int i = 0; i < 100 && dosing::status(0).done_ul == 0; ++i) {
        sim::tick();
        dosing::prime_beat(1);
    }
    CHECK(dosing::status(0).phase == dosing::Phase::Main);
    CHECK(dosing::status(1).activity == dosing::Activity::Priming);
    g_guard = "locked";
    dosing::stop_all();
    CHECK(sim::run_until_idle(0, 2) && sim::run_until_idle(1, 2) && !dosing::busy());
    const auto s = dosing::status(0);
    CHECK_STR(s.last_result, "aborted");
    CHECK(s.last_done_ul > 0 && s.last_done_ul < 20000);
    CHECK(s.total_ul == before.total_ul + s.last_done_ul && s.state.total_ul == s.total_ul);
    CHECK_STR(dosing::status(1).last_result, "success");  // filling ends as when the button is let go
    const auto* e = sim::last_event(history::Kind::Dose, 1);
    CHECK(e && e->source == history::Source::Schedule && std::strcmp(history::code_str(e->code), "aborted") == 0);
    CHECK(e && e->target_ul == 20000 && e->done_ul == s.last_done_ul);
    // nothing new starts until the restart
    CHECK_STR(dosing::dose(0, 1000, dosing::Trigger::Schedule), "locked");
    CHECK_STR(dosing::prime_start(1), "locked");
    g_guard = nullptr;
    dosing::set_start_guard(nullptr);
}

// ---------------------------------------------------------------------------
// The engine keeps the last run and the last dose of a pump in RAM only; at the
// start it takes them from the history again (the newest finished job of each
// pump decides, and its newest dose that delivered something)
constexpr uint32_t kSeedUtc = static_cast<uint32_t>(sim::kUtc0 - 86400);  // a day before the start
constexpr size_t kSeedEvents = 10;

static void seed_history() {
    using history::Kind;
    const auto add = [](Kind k, int pump, const char* code, uint32_t target_ul, uint32_t done_ul, uint32_t dt,
                        int32_t value = 0) {
        history::Event e;
        e.kind = k;
        e.pump = static_cast<uint8_t>(pump);
        e.source = history::Source::Schedule;
        e.code = history::code_of(code);
        e.target_ul = target_ul;
        e.done_ul = done_ul;
        e.utc = kSeedUtc + dt;
        e.value = value;
        sim::events.push_back(e);
    };
    add(Kind::Dose, 1, "success", 2000, 2000, 0);
    add(Kind::Dose, 2, "success", 1000, 1000, 30);         // the last dose of pump 2
    add(Kind::Dose, 2, "fault", 1000, 0, 60, history::fault_bits("driver_lost"));
    add(Kind::Prime, 1, "heartbeat_lost", 0, 1500, 120);   // after the dose of pump 1
    add(Kind::Container, 2, "refilled", 500000, 0, 180);   // no run
    add(Kind::Dose, 4, "success", 1750, 1750, 240);
    add(Kind::Dose, 4, "other", 1750, 1750, 300);          // newest run of pump 4, result without a name
    add(Kind::CalibRun, 5, "success", 10000, 10000, 360);
    add(Kind::Skip, 3, "missed", 1000, 0, 420);            // pump 3 has no run at all
    add(Kind::System, 0, "boot", 0, 0, 480);
}

static void test_last_runs() {
    auto s = dosing::status(0);  // the priming after the dose
    CHECK_STR(s.last_result, "heartbeat_lost");
    CHECK(s.last_activity == dosing::Activity::Priming && s.last_done_ul == 1500 && s.last_at == kSeedUtc + 120);
    CHECK(s.last_dose_at == kSeedUtc);  // the dose before the priming
    s = dosing::status(1);  // the refill is no run
    CHECK_STR(s.last_result, "fault");
    CHECK(s.last_activity == dosing::Activity::Dosing && s.last_target_ul == 1000 && s.last_done_ul == 0 &&
          s.last_at == kSeedUtc + 60);
    CHECK_STR(s.last_fault, "driver_lost");
    CHECK(s.last_dose_at == kSeedUtc + 30);  // the fault pumped nothing
    CHECK(dosing::status(2).last_result == nullptr && dosing::status(2).last_dose_at == 0);
    // unknown, not the older run
    s = dosing::status(3);
    CHECK(s.last_result == nullptr && s.last_at == 0);
    CHECK(s.last_dose_at == kSeedUtc + 300);  // it pumped, whatever the result
    s = dosing::status(4);
    CHECK_STR(s.last_result, "success");
    CHECK(s.last_activity == dosing::Activity::Calibrating && s.last_target_ul == 10000 && s.last_done_ul == 10000 &&
          s.last_at == kSeedUtc + 360);
    CHECK(s.last_dose_at == 0);  // a calibration run is no dose
    // taking it back records nothing (Home Assistant would see new events)
    CHECK(sim::events.size() == kSeedEvents);
    sim::events.clear();
}

// Every pass of the engine tells the watchdog, also while a pump doses
static void test_watchdog() {
    sim::reset();
    CHECK(dosing::dose(0, 1000, dosing::Trigger::Manual) == nullptr);
    const int before = TaskWdt::resets;
    for (int i = 0; i < 5; ++i) sim::tick();
    CHECK(TaskWdt::resets == before + 5);
    CHECK(sim::run_until_idle(0));
}

int main(int argc, char**) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    g_log_verbose = argc > 1;
    setenv("TZ", "CET-1CEST,M3.5.0,M10.5.0/3", 1);
    tzset();
    // calibration values in the stored settings (test_start_values)
    sim::boot_ul_per_rev[0] = std::nanf("");
    sim::boot_ul_per_rev[1] = 10.0f;
    sim::boot_ul_per_rev[2] = 2000.0f;
    sim::boot_ul_per_rev[4] = 300.0f;
    seed_history();
    CHECK(dosing::init() == ESP_OK && sim::task);
    std::printf("Last run from the history at the start\n");
    test_last_runs();
    std::printf("Calibration values at the start\n");
    test_start_values();
    std::printf("Dosing with retraction\n");
    test_dose_and_retract();
    std::printf("Abort and container\n");
    test_abort_and_container();
    test_stop_during_unretract();
    test_reported_counters();
    std::printf("Daily limit and checks\n");
    test_limits_and_checks();
    std::printf("Dosing: off stops the running job\n");
    test_off_stops();
    std::printf("Priming (dead-man)\n");
    test_priming();
    std::printf("Draining (dead-man)\n");
    test_draining();
    std::printf("Calibration\n");
    test_calibration();
    std::printf("Driver fault and OTA lock\n");
    test_fault();
    std::printf("No motor connected\n");
    test_motor_open();
    std::printf("Moves that do not start\n");
    test_start_errors();
    std::printf("Faults while compensating and retracting\n");
    test_fault_phases();
    std::printf("Priming stop, calibration cancel, tube hours\n");
    test_interface();
    std::printf("Settings that cannot be saved\n");
    test_storage_error();
    std::printf("Schedule switch\n");
    test_set_automatic();
    std::printf("Start guard (24 V supply)\n");
    test_start_guard();
    std::printf("Hold while a backup is restored\n");
    test_hold();
    std::printf("Engineering parameters\n");
    test_engineering();
    std::printf("Retraction off\n");
    test_retract_off();
    std::printf("Lock times between pumps\n");
    test_locks();
    test_locks_service();
    std::printf("Clock set back after it ran days ahead\n");
    test_clock_ahead();
    std::printf("Direction and driver configuration\n");
    test_pump_config();
    test_too_many_steps();
    std::printf("Alarm of a dose that failed\n");
    test_dose_alarm();
    test_driver_silent();
    std::printf("Watchdog\n");
    test_watchdog();
    std::printf("Stop before a requested restart\n");
    test_stop_for_restart();
    std::printf("\n%d checks, %d failures\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
