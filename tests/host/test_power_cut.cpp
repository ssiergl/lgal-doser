// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

// Start of the dosing engine (components/doser_app/src/dosing.cpp) after the power went, or the
// device crashed, in the middle of a dose: the storage holds the state it was saved with at the
// start of that dose. As on the device, the clock is up only after dosing::init().

#include <sys/wait.h>
#include <unistd.h>

#include <cstdio>
#include <cstring>
#include <ctime>

static int g_fail = 0;
static int g_checks = 0;
bool g_log_verbose = false;
#define CHECK(cond)                                                       \
    do {                                                                  \
        ++g_checks;                                                       \
        if (!(cond)) {                                                    \
            ++g_fail;                                                     \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        }                                                                 \
    } while (0)

#include "sim.h"

static bool is(const char* a, const char* b) { return a && std::strcmp(a, b) == 0; }

constexpr int64_t kUptimeS = 3;  // the device is up for that long when the engine starts
static int64_t boot() { return sim::utc() - kUptimeS; }

// What the storage of pump i held when the power went: a dose of ul, started `ago` seconds before
// this start of the device (booked in full, its start in last_end)
static void cut(int i, uint32_t ul, dosing::Trigger t, int64_t ago, bool timed = true) {
    dose::PumpState s{};
    s.remaining_ul = 50000 - static_cast<int32_t>(ul);
    s.total_ul = 200000 + ul;
    s.last_end = static_cast<uint32_t>(boot() - ago);
    sim::stored[i] = s;
    sim::running[i] = dose::RunningDose{ul, static_cast<uint8_t>(t), timed};
    sim::have_state[i] = true;
}

// No clock at this start either (module without a battery, no network yet)
static void without_clock() {
    std::printf("... without a clock\n");
    cut(0, 5000, dosing::Trigger::Schedule, 3600);
    cut(1, 5000, dosing::Trigger::Manual, 3600, false);
    sim::time_valid = false;
    CHECK(dosing::init() == ESP_OK && sim::task);
    dosing::settle_interrupted();
    auto s = dosing::status(0);  // the time of its start is known
    CHECK(is(s.last_result, "interrupted") && s.last_at > boot() - 3600 && s.last_at < boot() - 3580);
    CHECK(s.last_dose_at == s.last_at && s.state.last_end == s.last_at);
    s = dosing::status(1);  // the time is not, but it ran
    CHECK(is(s.last_result, "interrupted") && s.last_at == 0 && s.last_dose_at == 0);
    CHECK(s.state.last_end == boot() - 3600 && sim::running[1].ul == 0);  // that of the dose before
}

// The engine starts once per process: a start of its own in a child, whose failures count here
static void in_child(void (*test)()) {
    const pid_t pid = fork();
    if (pid == 0) {
        test();
        _exit(g_fail ? 1 : 0);
    }
    int status = -1;
    CHECK(pid > 0 && waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0);
}

int main(int argc, char**) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    g_log_verbose = argc > 1;
    setenv("TZ", sim::tz, 1);
    tzset();
    sim::now_us = kUptimeS * 1000000;
    const int64_t now = sim::utc();
    std::printf("Start after a power cut during a dose\n");
    in_child(without_clock);

    // pump 1: three hours ago, 5 ml of the schedule
    cut(0, 5000, dosing::Trigger::Schedule, 3 * 3600);
    // pump 2: a crash 10 s after the start of a dose that takes minutes
    cut(1, 90000, dosing::Trigger::Mqtt, 10);
    // pump 3: started without a valid clock, last_end is that of an older dose
    cut(2, 2000, dosing::Trigger::Manual, 50000, false);
    sim::alarm[2] = history::code_of("fault");  // a dose before that one failed
    // pump 4: nothing ran; its last run comes from the history as ever
    cut(3, 0, dosing::Trigger::Manual, 7200);
    sim::alarm[3] = history::code_of("driver_unavailable");
    history::Event old;
    old.pump = 4;
    old.code = history::code_of("success");
    old.target_ul = old.done_ul = 1500;
    old.utc = static_cast<uint32_t>(now - 7200);
    sim::events.push_back(old);
    old.pump = 1;  // older than the dose that was cut
    old.utc = static_cast<uint32_t>(now - 86400);
    sim::events.push_back(old);
    // pump 5: the clock was reset by the power cut, so the start lies ahead; the container was empty
    cut(4, 3000, dosing::Trigger::Boost, -7 * 86400);
    sim::stored[4].remaining_ul = -3000;
    sim::boot_capacity_ul[4] = 500000;

    sim::time_valid = false;
    CHECK(dosing::init() == ESP_OK && sim::task);
    CHECK(sim::events.size() == 2 && is(dosing::status(0).last_result, "success"));  // it needs the clock
    sim::time_valid = true;
    dosing::settle_interrupted();
    CHECK(sim::events.size() == 2 + 4);
    dosing::settle_interrupted();
    CHECK(sim::events.size() == 2 + 4);  // once

    // booked in full, as before: nobody knows how much came out
    const auto cfg = motion::config(0);
    const uint32_t secs = sched::run_seconds(
        5000, sched::run_params(dosing::settings(0), dosing::engineering(), cfg.accel_or_default(), cfg.steps_per_rev()));
    CHECK(secs > 3 && secs < 20);
    const int64_t end = boot() - 3 * 3600 + secs;
    auto s = dosing::status(0);
    CHECK(s.activity == dosing::Activity::Idle && is(s.last_result, "interrupted") && !s.last_fault);
    CHECK(s.last_activity == dosing::Activity::Dosing && s.last_target_ul == 5000 && s.last_done_ul == 5000);
    CHECK(s.last_at == end && s.last_dose_at == end && s.state.last_end == end);
    CHECK(s.total_ul == 205000 && s.state.remaining_ul == 45000);
    const history::Event* e = sim::last_event(history::Kind::Dose, 1);
    CHECK(e && is(history::code_str(e->code), "interrupted") && e->source == history::Source::Schedule);
    CHECK(e && e->utc == end && e->target_ul == 5000 && e->done_ul == 5000 && e->value == 0);

    // not after this start of the device: its entry follows
    s = dosing::status(1);
    CHECK(is(s.last_result, "interrupted") && s.last_at == boot() && s.state.last_end == boot());
    e = sim::last_event(history::Kind::Dose, 2);
    CHECK(e && e->utc == boot() && e->source == history::Source::Mqtt && e->done_ul == 90000);
    s = dosing::status(2);
    CHECK(is(s.last_result, "interrupted") && s.last_at == boot() && s.state.last_end == boot());
    s = dosing::status(4);
    CHECK(is(s.last_result, "interrupted") && s.last_at == boot() && s.state.last_end == boot());
    e = sim::last_event(history::Kind::Dose, 5);
    CHECK(e && e->source == history::Source::Boost && (e->value & history::kDoseFromEmpty));

    s = dosing::status(3);
    CHECK(is(s.last_result, "success") && s.last_at == now - 7200);

    // the alarm of a dose stays over the start, the dose that was cut is one as well
    const char* const alarms[] = {"interrupted", "interrupted", "fault", "driver_unavailable", "interrupted"};
    for (int i = 0; i < 5; ++i)
        CHECK(is(dosing::status(i).dose_alarm, alarms[i]) && sim::alarm[i] == history::code_of(alarms[i]));

    // the entry comes once: the state is saved without the dose, and only where there was one
    for (int i = 0; i < 5; ++i) CHECK(sim::running[i].ul == 0 && sim::saves[i] == (i == 3 ? 0 : 1));
    CHECK(sim::stored[0].last_end == end && sim::stored[0].total_ul == 205000);

    // the lock time to another pump counts, also from a dose that was cut
    sched::Locks l;
    l.count = 1;
    l.rules[0] = sched::LockRule{1, 3, 30};
    dosing::set_locks(l);
    int64_t retry = 0;
    CHECK(is(dosing::dose(3, 1000, dosing::Trigger::Manual, -1, &retry), "collision_lock"));
    CHECK(retry == boot() - boot() % 60 + 1800);
    dosing::set_locks(sched::Locks{});

    // the next dose: saved with its start and its trigger before the motor turns, gone at its end
    const int64_t start = sim::utc();
    CHECK(dosing::dose(0, 1000, dosing::Trigger::Api) == nullptr);
    CHECK(sim::running[0].ul == 1000 && sim::running[0].timed && sim::stored[0].last_end == start);
    CHECK(sim::running[0].trigger == static_cast<uint8_t>(dosing::Trigger::Api) && sim::stored[0].total_ul == 206000);
    sim::tick();
    CHECK(dosing::set_tube_hours(0, 5) == nullptr);  // saved meanwhile: the dose still runs
    CHECK(sim::running[0].ul == 1000 && dosing::status(0).activity == dosing::Activity::Dosing);
    CHECK(sim::run_until_idle(0));
    CHECK(sim::running[0].ul == 0 && sim::stored[0].last_end >= start + 1);
    CHECK(is(dosing::status(0).last_result, "success") && !dosing::status(0).dose_alarm && sim::alarm[0] == 0);
    // one that does not start leaves nothing behind
    const uint32_t last_end = sim::stored[0].last_end;
    sim::motor[0].fail_move = static_cast<int>(sim::motor[0].moves.size());
    CHECK(dosing::dose(0, 1000, dosing::Trigger::Api) != nullptr);
    CHECK(sim::running[0].ul == 0 && sim::stored[0].last_end == last_end);
    // without a valid clock its start is unknown
    sim::time_valid = false;
    CHECK(dosing::dose(0, 1000, dosing::Trigger::Manual) == nullptr);
    CHECK(sim::running[0].ul == 1000 && !sim::running[0].timed && sim::stored[0].last_end == last_end);
    CHECK(sim::run_until_idle(0));
    CHECK(sim::running[0].ul == 0);

    std::printf("\n%d checks, %d failures\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
