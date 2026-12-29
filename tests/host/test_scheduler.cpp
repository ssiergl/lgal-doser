// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

// Host simulation of the scheduler (components/doser_app/src/scheduler.cpp)
// together with the real dosing engine. Motor, clock and storage are
// simulated; days pass in one-second steps (20 ms while a pump moves).

#include <cstdio>
#include <cstring>
#include <ctime>  // tzset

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

#include "doser/backup_json.h"
#include "doser/schedule_store.h"
#include "doser/scheduler.h"
#include "esp_task_wdt.h"
#include "lgal/civil_time.h"
#include "sim.h"

namespace civil = lgal::civil;
namespace tz = lgal::tz;

// --- Store in memory --------------------------------------------------------
namespace store {
sched::Config cfg;
sched::Locks locks;
sched::PumpSchedule sch[5];
sched::RunState run[5];
bool have_run[5];
bool run_older[5];  // the EEPROM did not answer at the start: run[] is an older copy
int run_saves[5];
int sch_saves[5];
int fail_at = 0;  // this save of a plan, of the lock times or of the parameters from now on fails, 0 = none
bool fails() { return fail_at && --fail_at == 0; }
}  // namespace store

namespace doser::schedule_store {
void load_config(sched::Config* c) { *c = store::cfg; }
esp_err_t save_config(const sched::Config& c) {
    if (store::fails()) return ESP_FAIL;
    store::cfg = c;
    return ESP_OK;
}
void load_locks(sched::Locks* l) { *l = store::locks; }
esp_err_t save_locks(const sched::Locks& l) {
    if (store::fails()) return ESP_FAIL;
    store::locks = l;
    return ESP_OK;
}
void load_schedule(int pump, sched::PumpSchedule* s) { *s = store::sch[pump]; }
esp_err_t save_schedule(int pump, const sched::PumpSchedule& s) {
    if (store::fails()) return ESP_FAIL;
    store::sch[pump] = s;
    ++store::sch_saves[pump];
    return ESP_OK;
}
bool load_run(int pump, sched::RunState* s, bool* older) {
    if (!store::have_run[pump]) return false;
    *s = store::run[pump];
    *older = store::run_older[pump];
    return true;
}
bool copy_run(int) { return false; }
esp_err_t save_run(int pump, const sched::RunState& s) {
    store::run[pump] = s;
    store::have_run[pump] = true;
    ++store::run_saves[pump];
    return ESP_OK;
}
}  // namespace doser::schedule_store

// ---------------------------------------------------------------------------
static tz::Zone g_zone;

// The time zone of the device, from the next look at it on
static void set_zone(const char* tz) {
    sim::tz = tz;
    setenv("TZ", tz, 1);
    tzset();
    CHECK(tz::parse(tz, &g_zone));
}

// Local wall-clock time (CET/CEST) -> UTC
static int64_t local(int mo, int d, int h, int mi, int s = 0) {
    return tz::to_utc(g_zone, civil::to_unix({2026, mo, d, h, mi, s, 0}));
}

static sched::TimeDose single(uint16_t minute, uint32_t ul) { return sched::TimeDose{minute, 0, ul}; }

// "times" plan, daily
static sched::PumpSchedule plan(std::initializer_list<sched::TimeDose> times) {
    sched::PumpSchedule s;
    s.kind = sched::Kind::Times;
    for (const auto& t : times) s.times[s.time_count++] = t;
    return s;
}

// "spread" plan, daily
static sched::PumpSchedule spread(uint16_t from, uint16_t to, uint16_t n, uint32_t ul) {
    sched::PumpSchedule s;
    s.kind = sched::Kind::Spread;
    s.start_min = from;
    s.end_min = to;
    s.count = n;
    s.amount_ul = ul;
    return s;
}

static uint64_t total(int p) { return dosing::status(p).state.total_ul; }

static bool is(const char* a, const char* b) { return a && std::strcmp(a, b) == 0; }

static void test_basic() {
    // Friday 6 November, 13:30 local
    CHECK_STR(scheduler::set_schedule(0, plan({single(1440, 1000)})), "invalid_time");
    CHECK(scheduler::set_schedule(0, plan({single(480, 1000)})) == nullptr);  // daily 08:00, 1 ml
    sim::run_for(2);
    auto st = scheduler::status(0);
    CHECK(st.clock_valid && st.has_next && st.next_utc == local(11, 7, 8, 0) && st.next_ul == 1000);
    const uint64_t before = total(0);
    sim::run_until(local(11, 7, 7, 59, 59));
    CHECK(total(0) == before);
    sim::run_until(local(11, 7, 8, 0, 30));
    CHECK(total(0) == before + 1000);
    auto ds = dosing::status(0);
    CHECK_STR(ds.last_result, "success");
    CHECK(ds.last_at - local(11, 7, 8, 0) < 5);
    st = scheduler::status(0);
    CHECK(st.last_dose_at == ds.last_at && st.skipped == 0);  // the end of the dose
    CHECK(st.next_utc == local(11, 8, 8, 0));
    CHECK(store::run[0].cursor.utc == local(11, 7, 8, 0));  // persisted
}

static void test_conflicts_on_save() {
    sched::Locks l;
    l.count = 1;
    l.rules[0] = sched::LockRule{0, 1, 5};  // pump 1 <-> pump 2: 5 min
    CHECK(scheduler::set_locks(l) == nullptr);
    scheduler::SaveResult r;
    CHECK_STR(scheduler::set_schedule(1, plan({single(480, 2000)}), &r), "conflict");
    CHECK(r.validation.conflicts == 1);
    CHECK_STR(r.conflicts[0].code, "collision_lock");
    CHECK(r.conflicts[0].gap_min == 5 && r.conflicts[0].first.minute == 480);
    CHECK(scheduler::schedule(1).kind == sched::Kind::None);  // not saved
    CHECK(scheduler::set_schedule(1, plan({single(490, 2000)})) == nullptr);
    // a lock rule that contradicts existing schedules is rejected as well
    l.rules[0].gap_min = 15;
    CHECK_STR(scheduler::set_locks(l, &r), "conflict");
    CHECK(scheduler::locks().rules[0].gap_min == 5);
    // grid: 08:10 does not fit a 15 min grid
    sched::Config c;
    c.grid_min = 15;
    CHECK_STR(scheduler::set_config(c, &r), "off_grid");
    CHECK(r.grid_min == 15 && r.validation.pump == 1 && r.validation.entry == 0);
    CHECK(scheduler::config().grid_min == 5);
    c.grid_min = 7;
    CHECK_STR(scheduler::set_config(c), "invalid_param");
    // a higher minimum dose: 1 ml of pump 1 and 2 ml of pump 2 stand against it, the first one is named
    CHECK(scheduler::min_dose_fits(1000, &r) && !r.validation.error);
    CHECK(!scheduler::min_dose_fits(1001, &r) && r.validation.pump == 0 && r.validation.entry == 0);
    CHECK_STR(r.validation.error, "dose_too_small");
    CHECK(r.grid_min == 5 && !scheduler::min_dose_fits(2001, &r) && r.validation.pump == 0);
    CHECK(scheduler::set_schedule(0, plan({single(480, 3000)})) == nullptr);
    CHECK(scheduler::min_dose_fits(2000, &r) && !scheduler::min_dose_fits(2001, &r) && r.validation.pump == 1);
    CHECK(scheduler::set_schedule(0, plan({single(480, 1000)})) == nullptr);
}

static void test_runtime_guard() {
    // Saturday 07:59:50: manual dose on pump 2 just before the 08:00 slot of pump 1
    sim::run_until(local(11, 8, 7, 59, 50));
    int64_t retry = 0;
    bool queued = false;
    CHECK(scheduler::manual_dose(1, 2000, dosing::Trigger::Manual, -1, &retry, &queued) == nullptr && !queued);
    const uint64_t before = total(0);
    sim::run_until(local(11, 8, 8, 1));
    const int64_t end1 = dosing::status(1).state.last_end;
    CHECK(scheduler::status(1).last_dose_at == end1);  // a dose by hand is the last dose as well
    auto st = scheduler::status(0);
    CHECK(st.delayed && std::strcmp(st.delay_reason, "collision_lock") == 0);
    CHECK(st.retry_at == sched::lock_start(end1) + 300 && st.next_utc == local(11, 8, 8, 0));
    CHECK(total(0) == before);
    sim::run_until(sched::lock_start(end1) + 299);
    CHECK(dosing::status(0).activity == dosing::Activity::Idle);  // waits for the lock time
    sim::run_until(sched::lock_start(end1) + 302);
    CHECK(total(0) == before + 1000);
    st = scheduler::status(0);
    CHECK(!st.delayed && st.last_dose_at == dosing::status(0).last_at && st.skipped == 0);
    CHECK(st.last_dose_at >= sched::lock_start(end1) + 300);
    // pump 2's own slot at 08:10 is 5 min after the delayed dose: on time
    const uint64_t before1 = total(1);
    sim::run_until(local(11, 8, 8, 10, 30));
    CHECK(total(1) == before1 + 2000);
    CHECK(scheduler::status(1).last_dose_at == dosing::status(1).last_at);
    CHECK(dosing::status(1).last_at >= local(11, 8, 8, 10));
}

static void test_delay_timeout() {
    // OTA lock from 07:59 on Monday: both slots wait and are dropped after 30 min
    CHECK(scheduler::config().max_delay_min == 30);  // factory default
    sim::run_until(local(11, 9, 7, 59));
    sim::locked = true;
    const uint64_t b0 = total(0), b1 = total(1);
    sim::run_until(local(11, 9, 8, 20));
    CHECK(scheduler::status(0).delayed && std::strcmp(scheduler::status(0).delay_reason, "locked") == 0);
    sim::run_until(local(11, 9, 8, 45));
    auto s0 = scheduler::status(0), s1 = scheduler::status(1);
    CHECK(!s0.delayed && s0.skipped == 1 && std::strcmp(s0.last_skip_reason, "delay_timeout") == 0);
    CHECK(s0.last_skip_at == local(11, 9, 8, 30, 1));
    CHECK(!s1.delayed && s1.skipped == 1 && std::strcmp(s1.last_skip_reason, "delay_timeout") == 0);
    CHECK(total(0) == b0 && total(1) == b1);
    CHECK(is(s0.dose_alarm, "delay_timeout") && is(s1.dose_alarm, "delay_timeout"));
    auto* e = sim::last_event(history::Kind::Skip, 1);
    CHECK(e && e->source == history::Source::Schedule && e->value == 1 && e->target_ul > 0);
    CHECK(e && e->utc == uint32_t(local(11, 9, 8, 30, 1)) && std::strcmp(history::code_str(e->code), "delay_timeout") == 0);
    sim::locked = false;
}

static void test_power_loss() {
    // Device off from Monday 9:00 to Tuesday 10:00: both 08:00/08:10 slots missed
    sim::set_utc(local(11, 10, 10, 0));
    const uint64_t b0 = total(0);
    sim::run_for(3);
    auto s0 = scheduler::status(0);
    // the counter covers today only: Monday's delay timeout no longer counts
    CHECK(s0.skipped == 1 && std::strcmp(s0.last_skip_reason, "missed") == 0 && total(0) == b0);
    CHECK_STR(s0.dose_alarm, "missed");
    auto* e = sim::last_event(history::Kind::Skip, 1);
    CHECK(e && std::strcmp(history::code_str(e->code), "missed") == 0);
    CHECK(scheduler::status(1).skipped == 1);
    CHECK(s0.next_utc == local(11, 11, 8, 0));
    // pump 1 catches up slots up to 3 h old
    auto p0 = scheduler::schedule(0);
    p0.power_loss = sched::PowerLoss::CatchUpWindow;
    p0.catch_up_min = 180;
    CHECK(scheduler::set_schedule(0, p0) == nullptr);
    sim::set_utc(local(11, 11, 9, 0));  // off again until Wednesday 9:00
    sim::run_for(10);
    CHECK(total(0) == b0 + 1000);                // 08:00 caught up at 09:00
    CHECK(scheduler::status(0).skipped == 0);    // nothing skipped on Wednesday
    CHECK(scheduler::status(1).skipped == 1);    // pump 2: skip_missed
    // long outage: 5 days, skipped at once
    const int saves = store::run_saves[1];
    sim::set_utc(local(11, 16, 12, 0));
    sim::run_for(3);
    CHECK(scheduler::status(1).skipped == 5);  // counted on the day they are found
    CHECK(store::run_saves[1] - saves == 1);  // one write for all skipped slots
    // idle hours without due slots write nothing (the policy window moves along)
    const int idle = store::run_saves[1];
    sim::run_for(3 * 3600);
    CHECK(store::run_saves[1] == idle);
    CHECK(scheduler::status(0).skipped == 5);  // 3 h window: nothing to catch up
}

static void test_schedule_change() {
    // Monday 16 Nov 12:00: a new slot at 09:00 has already passed today -> not run, not "missed"
    const uint64_t b0 = total(0);
    const uint32_t skipped = scheduler::status(0).skipped;
    auto p0 = scheduler::schedule(0);
    p0.times[p0.time_count++] = single(540, 1000);
    CHECK(scheduler::set_schedule(0, p0) == nullptr);
    sim::run_for(60);
    CHECK(total(0) == b0 && scheduler::status(0).skipped == skipped);
    sim::run_until(local(11, 17, 9, 0, 30));
    CHECK(total(0) == b0 + 2000);  // tomorrow 08:00 and 09:00
}

static void test_limit_and_mode() {
    // pump 3: 2 x 1 ml, then a daily limit of 1.5 ml
    CHECK(scheduler::set_schedule(2, spread(600, 720, 2, 2000)) == nullptr);  // 10:00, 12:00
    auto set = dosing::settings(2);
    set.daily_limit_ul = 1500;
    CHECK(dosing::set_settings(2, set) == nullptr);
    const uint64_t b = total(2);
    sim::run_until(local(11, 17, 12, 1));
    CHECK(total(2) == b + 1000);
    auto st = scheduler::status(2);
    CHECK(st.skipped == 1 && std::strcmp(st.last_skip_reason, "daily_limit") == 0);
    // clearing the history starts today's counters again (and the daily limit with them)
    CHECK(dosing::status(2).used_today_ul == 1000);
    dosing::clear_today();
    scheduler::clear_skipped();
    CHECK(dosing::status(2).used_today_ul == 0);
    st = scheduler::status(2);
    CHECK(st.skipped == 0 && !st.last_skip_reason && st.last_skip_at == 0);
    // validation now knows the limit
    CHECK_STR(scheduler::set_schedule(2, spread(600, 720, 2, 2000)), "exceeds_daily_limit");
    // manual only: slots pass silently
    set.daily_limit_ul = 0;
    set.mode = dose::Mode::ManualOnly;
    CHECK(dosing::set_settings(2, set) == nullptr);
    sim::run_until(local(11, 18, 12, 1));
    st = scheduler::status(2);
    CHECK(total(2) == b + 1000 && st.skipped == 0);  // yesterday's skip is not today's
    CHECK(st.planned_today_ul == 0 && st.remaining_days < 0);
    set.mode = dose::Mode::Auto;
    CHECK(dosing::set_settings(2, set) == nullptr);
}

static void test_boost_and_forecast() {
    // pump 4: 4 ml per day in 4 doses, container 100 ml
    CHECK(scheduler::set_schedule(3, spread(480, 1200, 4, 4000)) == nullptr);  // 08, 12, 16, 20 h
    sim::run_until(local(11, 19, 7, 0));
    CHECK(dosing::set_container(3, 100000, 100000) == nullptr);
    auto st = scheduler::status(3);
    CHECK(st.planned_today_ul == 4000 && st.remaining_days > 24.9f && st.remaining_days < 25.1f);
    CHECK(st.has_plan && st.every_day && st.plan_day_ul == 4000 && st.plan_day_doses == 4);
    CHECK(!scheduler::status(4).has_plan && !scheduler::status(4).every_day && scheduler::status(4).plan_day_doses == 0);
    // the preview counts the doses as the start does
    scheduler::BoostPreview v{};
    CHECK(scheduler::boost_preview(3, 3, 0, &v) == nullptr && v.doses == 12 && v.end_utc == sim::utc() + 3 * 86400);
    CHECK(scheduler::boost_preview(3, 0, 6, &v) == nullptr && v.doses == 6 && v.end_utc == local(11, 20, 12, 0));
    CHECK(scheduler::boost_preview(4, 3, 0, &v) == nullptr && v.doses == 0 && v.end_utc == 0);
    CHECK(scheduler::boost_preview(4, 0, 6, &v) == nullptr && v.doses == 0 && v.end_utc == 0);
    CHECK_STR(scheduler::boost_preview(3, 0, 0, &v), "invalid_param");
    CHECK_STR(scheduler::boost_preview(3, 3, 6, &v), "invalid_param");
    CHECK_STR(scheduler::boost_preview(3, sched::kMaxInterval + 1, 0, &v), "invalid_param");
    CHECK_STR(scheduler::boost_preview(3, 0, sched::kMaxBoostDoses + 1, &v), "invalid_param");
    CHECK_STR(scheduler::boost_preview(9, 3, 0, &v), "invalid_param");
    CHECK_STR(scheduler::boost_start(4, 3000, 3), "no_slots");
    CHECK(scheduler::boost_start(3, 3000, 3) == nullptr);  // 12 doses until 22 Nov 07:00: +0.25 ml each
    st = scheduler::status(3);
    CHECK(st.boost_active && st.remaining_days > 24.2f && st.remaining_days < 24.3f);  // 97 ml for the plan
    CHECK(st.boost.slots_left == 12 && st.next_boost_ul == 250 && st.boost_today_ul == 1000);
    const uint64_t b = total(3);
    sim::run_until(local(11, 19, 8, 0, 30));
    CHECK(total(3) == b + 1250);
    CHECK(dosing::status(3).last_target_ul == 1250);
    st = scheduler::status(3);  // 98.75 ml, 2.75 ml of them for the boost: 24 days
    CHECK(st.remaining_days > 23.9f && st.remaining_days < 24.1f);
    sim::run_until(local(11, 22, 7, 0));
    CHECK(total(3) == b + 3 * 4000 + 3000);
    st = scheduler::status(3);
    CHECK(!st.boost_active && st.boost.remaining_ul == 0);
    CHECK(dosing::status(3).state.remaining_ul == 100000 - 15000);

    // started in the evening: the share is the same for every dose (not the
    // day's part on the last dose of the day)
    sim::run_until(local(11, 22, 18, 0));
    CHECK(scheduler::boost_start(3, 3000, 3) == nullptr);  // 20 h + 4 + 4 + 08, 12, 16 h = 12 doses
    st = scheduler::status(3);
    CHECK(st.boost.slots_left == 12 && st.next_boost_ul == 250 && st.boost_today_ul == 250);
    const uint64_t c = total(3);
    sim::run_until(local(11, 22, 20, 0, 30));
    CHECK(total(3) == c + 1250);
    sim::run_until(local(11, 25, 19, 0));
    CHECK(total(3) == c + 12 * 1000 + 3000);
    CHECK(scheduler::status(3).boost.remaining_ul == 0);

    // over the next 6 doses (pro): from 19:00 that is 20 h, then 08 .. 20 h, 08 h
    CHECK_STR(scheduler::boost_start(3, 3000, 0, 0), "invalid_param");
    CHECK_STR(scheduler::boost_start(3, 3000, 3, 6), "invalid_param");
    CHECK_STR(scheduler::boost_start(3, 3000, 0, sched::kMaxBoostDoses + 1), "invalid_param");
    CHECK_STR(scheduler::boost_start(4, 3000, 0, 6), "no_slots");
    CHECK(scheduler::boost_start(3, 3000, 0, 6) == nullptr);
    st = scheduler::status(3);
    CHECK(st.boost_active && st.boost.doses == 6 && st.boost.slots_left == 6 && st.next_boost_ul == 500);
    CHECK(st.boost_until == local(11, 27, 8, 0) && st.boost_today_ul == 500);
    const uint64_t e = total(3);
    sim::run_until(local(11, 27, 9, 0));
    CHECK(total(3) == e + 6 * 1000 + 3000);
    CHECK(scheduler::status(3).boost.remaining_ul == 0);
}

static void test_queue_and_clock_jump() {
    sched::Locks l = scheduler::locks();
    l.manual = sched::ManualDuringLock::Queue;
    CHECK(scheduler::set_locks(l) == nullptr);
    // Sunday 22 Nov 13:00: manual dose on pump 1, then on pump 2 -> queued
    sim::run_until(local(11, 22, 13, 0));
    sim::run_for(5);  // the clock is already at pump 1's 09:00 slot (27 Nov): let it finish
    int64_t retry = 0;
    bool queued = false;
    CHECK(scheduler::manual_dose(0, 1000, dosing::Trigger::Api, -1, &retry, &queued) == nullptr && !queued);
    sim::run_for(5);
    const uint64_t b1 = total(1);
    CHECK(scheduler::manual_dose(1, 500, dosing::Trigger::Api, -1, &retry, &queued) == nullptr && queued);
    CHECK_STR(scheduler::manual_dose(1, 500, dosing::Trigger::Api, -1, &retry, &queued), "queue_full");
    CHECK(scheduler::status(1).queued && scheduler::status(1).queued_ul == 500);
    sim::run_for(200);
    CHECK(total(1) == b1);
    sim::run_for(120);
    CHECK(total(1) == b1 + 500 && !scheduler::status(1).queued);

    // ask: without a choice like reject (also for MQTT), with one the caller decides
    using scheduler::LockChoice;
    l.manual = sched::ManualDuringLock::Ask;
    CHECK(scheduler::set_locks(l) == nullptr);
    int by = -1;
    CHECK_STR(scheduler::manual_dose(0, 400, dosing::Trigger::Mqtt, -1, &retry, &queued), "collision_lock");
    CHECK_STR(scheduler::manual_dose(0, 400, dosing::Trigger::Api, -1, &retry, &queued, LockChoice::Policy, &by),
              "collision_lock");
    CHECK(by == 1 && !queued && retry > sim::utc());  // pump 2 has just dosed
    const uint64_t a0 = total(0);
    CHECK(scheduler::manual_dose(0, 400, dosing::Trigger::Api, -1, &retry, &queued, LockChoice::Override) == nullptr &&
          !queued);
    sim::run_for(10);
    CHECK(total(0) == a0 + 400);
    const history::Event* over = sim::last_event(history::Kind::Dose, 1);
    CHECK(over && over->value == 2);  // the history names the pump whose lock time was passed over
    // now pump 2 waits for pump 1
    const uint64_t a1 = total(1);
    CHECK(scheduler::manual_dose(1, 300, dosing::Trigger::Api, -1, &retry, &queued, LockChoice::Queue) == nullptr &&
          queued);
    sim::run_for(30);
    CHECK(total(1) == a1);
    sim::run_for(400);
    CHECK(total(1) == a1 + 300 && sim::last_event(history::Kind::Dose, 2)->value == 0);

    l.manual = sched::ManualDuringLock::Reject;
    CHECK(scheduler::set_locks(l) == nullptr);
    // a choice only with the policy ask: reject stays a hard rule
    CHECK_STR(scheduler::manual_dose(0, 400, dosing::Trigger::Api, -1, &retry, &queued, LockChoice::Override),
              "invalid_param");

    // clock set back by one hour right after the 08:00 slot: it does not run twice
    sim::run_until(local(11, 23, 8, 0, 30));
    const uint64_t b0 = total(0);
    sim::utc_offset -= 3600;
    sim::run_for(1.5 * 3600);  // 07:00:30 .. 08:30:30 again
    CHECK(total(0) == b0);
    sim::utc_offset += 3600;
}

static void test_set_all() {
    sched::PumpSchedule before[5], all[5];
    for (int q = 0; q < 5; ++q) before[q] = all[q] = scheduler::schedule(q);
    const sched::Locks old_locks = scheduler::locks();
    // pump 5 at 08:00 and a lock pump 4 <-> pump 5 that pump 4 at 08:05 violates
    all[3] = plan({single(485, 1000)});
    all[4] = plan({single(480, 1000)});
    sched::Locks l;
    l.count = 1;
    l.rules[0] = sched::LockRule{3, 4, 10};
    scheduler::SaveResult r;
    const sched::Config old_cfg = scheduler::config();
    CHECK_STR(scheduler::set_all(all, l, old_cfg, &r), "conflict");
    CHECK(r.validation.conflicts >= 1);
    for (int q = 0; q < 5; ++q) CHECK(std::memcmp(&store::sch[q], &before[q], sizeof(before[q])) == 0);
    CHECK(scheduler::schedule(4).kind == before[4].kind);
    CHECK(scheduler::locks().count == old_locks.count);  // nothing changed
    // valid set, but one of the seven parts cannot be saved: all of the old ones stay, on the device
    // as well as in the storage
    all[3] = plan({single(500, 1000)});
    for (int at = 1; at <= 7; ++at) {
        sched::Config other = old_cfg;
        other.max_delay_min = static_cast<uint16_t>(old_cfg.max_delay_min + 5);
        store::fail_at = at;
        CHECK_STR(scheduler::set_all(all, l, other), "storage_error");
        CHECK(store::fail_at == 0);
        for (int q = 0; q < 5; ++q) {
            const auto now = scheduler::schedule(q);
            CHECK(std::memcmp(&store::sch[q], &before[q], sizeof(now)) == 0 && std::memcmp(&now, &before[q], sizeof(now)) == 0);
        }
        CHECK(scheduler::locks().count == old_locks.count && std::memcmp(&store::locks, &old_locks, sizeof(l)) == 0);
        CHECK(scheduler::config().max_delay_min == old_cfg.max_delay_min);
        CHECK(store::cfg.max_delay_min == old_cfg.max_delay_min);
    }
    // replaced together
    CHECK(scheduler::set_all(all, l, old_cfg) == nullptr);
    CHECK(scheduler::schedule(4).kind == sched::Kind::Times && scheduler::schedule(4).times[0].minute == 480);
    CHECK(scheduler::schedule(3).times[0].minute == 500);
    CHECK(scheduler::locks().count == 1 && store::locks.rules[0].gap_min == 10);
    CHECK(store::sch[4].kind == sched::Kind::Times);
    CHECK(scheduler::status(4).has_next);
    // with a new grid: the plans on the device do not fit it, but they are replaced as well
    sched::Config grid = old_cfg;
    grid.grid_min = 15;
    CHECK_STR(scheduler::set_config(grid), "off_grid");  // 08:20 of pump 4
    for (int q = 0; q < 3; ++q) all[q] = sched::PumpSchedule{};
    CHECK_STR(scheduler::set_all(all, l, grid, &r), "off_grid");
    CHECK(r.grid_min == 15 && r.validation.pump == 3 && r.validation.entry == 0);
    CHECK(scheduler::config().grid_min == old_cfg.grid_min && store::cfg.grid_min == old_cfg.grid_min);
    all[3] = plan({single(495, 1000)});
    CHECK(scheduler::set_all(all, l, grid) == nullptr);
    CHECK(scheduler::config().grid_min == 15 && store::cfg.grid_min == 15 && scheduler::schedule(3).times[0].minute == 495);
    grid.grid_min = 7;
    CHECK_STR(scheduler::set_all(all, l, grid), "invalid_param");
    // a dose that comes due while a backup is restored starts when that is done
    const uint64_t t4 = total(4);
    sim::run_until(scheduler::status(4).next_utc - 1);
    {
        const dosing::Hold hold;
        CHECK(hold);
        sim::run_for(5);
        CHECK(total(4) == t4 && scheduler::status(4).delayed);
        CHECK_STR(scheduler::status(4).delay_reason, "locked");
    }
    sim::run_for(10);
    CHECK(total(4) == t4 + 1000 && !scheduler::status(4).delayed);
    // back to the previous state
    CHECK(scheduler::set_all(before, old_locks, old_cfg) == nullptr);
    CHECK(scheduler::schedule(4).kind == before[4].kind);
}

// Pump settings, plans, lock times, service values and drivers of the device
static void collect(backup::Data* d) {
    for (int q = 0; q < 5; ++q) {
        d->pumps[q] = dosing::settings(q);
        d->schedules[q] = scheduler::schedule(q);
        d->hw[q] = motion::config(q);
    }
    d->locks = scheduler::locks();
    d->dosing = dosing::engineering();
    d->scheduler = scheduler::config();
}

// Puts parts of a backup on the device in the order of backup_api; nullptr or the first error
static const char* restore(const backup::Data& d, uint8_t parts, scheduler::SaveResult* r) {
    if (parts & backup::kEngineering) {
        if (const char* e = dosing::set_engineering(d.dosing)) return e;
        for (int q = 0; q < 5; ++q)
            if (const char* e = dosing::set_pump_config(q, d.hw[q])) return e;
    }
    const sched::Config c = parts & backup::kEngineering ? d.scheduler : scheduler::config();
    if (!(parts & backup::kPumps)) return scheduler::set_config(c, r);
    for (int q = 0; q < 5; ++q)
        if (const char* e = dosing::set_settings(q, d.pumps[q])) return e;
    return scheduler::set_all(d.schedules, d.locks, c, r);
}

// backup::fits() tells before a restore what the device would say to the restored values. Random
// states, each restored onto what the one before left behind: both must come to the same answer.
static void test_backup_fits() {
    static backup::Data old, base, d;
    collect(&old);
    uint32_t rnd = 1;
    const auto pick = [&rnd](uint32_t n) { return (rnd = rnd * 1103515245 + 12345) / 65536 % n; };
    int good = 0, bad = 0, thresholds = 0, kept = 0;
    for (int round = 0; round < 600; ++round) {
        collect(&base);
        d = backup::Data{};
        const uint16_t grids[] = {5, 5, 10, 15};
        d.scheduler.grid_min = grids[pick(4)];
        const uint16_t grid = pick(4) ? d.scheduler.grid_min : 5;  // some plans are off the grid
        uint32_t rpm = 20;
        for (auto& tier : d.dosing.tier_rpm) tier = static_cast<uint16_t>(rpm += pick(90));  // ascending
        d.dosing.min_dose_ul = pick(8) ? 100 : 5000;
        d.dosing.retract_mrev = static_cast<uint16_t>(pick(3) * 500);
        if (!pick(4)) d.dosing.warn_days = d.dosing.low_days = 8;  // above the own warning of a pump
        const bool own = pick(2);  // a backup of this device: its thresholds are the ones in effect
        for (int q = 0; q < 5; ++q) {
            d.pumps[q].speed_tier = static_cast<uint8_t>(pick(3));
            d.pumps[q].ul_per_rev = pick(2) ? 0.0f : 150.0f + pick(400);
            d.pumps[q].daily_limit_ul = pick(6) ? 0 : 20000 + pick(80000);
            if (own) d.pumps[q].warn_days = base.pumps[q].warn_days;
            else if (!pick(20)) d.pumps[q].warn_days = 1;  // below the alarm threshold of the service values
            else if (!pick(3)) d.pumps[q].warn_days = 5;
            d.hw[q].accel = pick(3) ? 0 : 500 + pick(20000);
            d.hw[q].driver.microsteps = pick(4) ? 16 : 8;
            const uint32_t kind = pick(4);
            if (kind == 0) continue;
            const auto at = [&] { return static_cast<uint16_t>(pick(1380 / grid) * grid); };
            if (kind == 1) d.schedules[q] = spread(at() / 2 / grid * grid, 1380 / grid * grid, 1 + pick(6), 20000 + pick(60000));
            else d.schedules[q] = plan({single(at(), 1000 + pick(60000))});
        }
        d.locks.count = static_cast<uint8_t>(pick(3));
        for (int k = 0; k < d.locks.count; ++k)
            d.locks.rules[k] = sched::LockRule{static_cast<uint8_t>(k), static_cast<uint8_t>(k + 1), static_cast<uint16_t>(1 + pick(60))};
        const uint8_t kinds[] = {backup::kPumps, backup::kEngineering, backup::kPumps | backup::kEngineering};
        const uint8_t parts = kinds[pick(3)];

        backup::Error err;
        scheduler::SaveResult want, got;
        const bool fits = backup::fits(base, d, parts, scheduler::today(), &err, &want.validation, want.conflicts,
                                       scheduler::kMaxConflicts);
        const char* e = restore(d, parts, &got);
        if (fits) {
            ++good;
            CHECK(!e);
            // thresholds that the device has already are taken even so
            for (int q = 0; q < 5 && parts & backup::kPumps; ++q)
                kept += dose::low_days(d.pumps[q], dosing::engineering()) > dose::warn_days(d.pumps[q], dosing::engineering());
        } else if (err.code) {
            ++thresholds;
            CHECK_STR(e, err.code);
        } else {
            ++bad;
            CHECK_STR(e, want.validation.error);
            const auto &a = want.validation, &b = got.validation;
            CHECK(a.pump == b.pump && a.entry == b.entry && a.rule == b.rule && a.conflicts == b.conflicts);
            for (int k = 0; k < b.conflicts; ++k) {
                const auto &x = want.conflicts[k], &y = got.conflicts[k];
                CHECK(!std::strcmp(x.code, y.code) && x.first.pump == y.first.pump && x.first.minute == y.first.minute &&
                      x.second.pump == y.second.pump && x.second.minute == y.second.minute && x.gap_min == y.gap_min);
            }
        }
    }
    CHECK(good > 100 && bad > 100 && thresholds > 10 && kept > 10);
    std::printf("  %d restored, %d refused, %d with a threshold too high (%d kept)\n", good, bad, thresholds, kept);
    CHECK(restore(old, backup::kPumps | backup::kEngineering, nullptr) == nullptr);
}

static void test_not_fitted() {
    // pump 5 with a plan, then not fitted: no next dose, nothing dosed, no boost
    CHECK(scheduler::set_schedule(4, spread(480, 1200, 4, 4000)) == nullptr);
    CHECK(scheduler::status(4).has_next);
    hwconfig::g_fitted = 0x0F;
    const uint64_t b = total(4);
    const auto st = scheduler::status(4);
    CHECK(!st.has_next && st.planned_today_ul == 0);
    CHECK_STR(scheduler::boost_start(4, 3000, 3), "no_slots");
    CHECK_STR(dosing::dose(4, 1000, dosing::Trigger::Manual), "pump_not_fitted");
    sim::run_until(sim::utc() + 2 * 86400);
    CHECK(total(4) == b && scheduler::status(4).skipped == st.skipped);
    hwconfig::g_fitted = 0x1F;
    CHECK(scheduler::status(4).has_next);
}

static size_t count_events(history::Kind k) {
    size_t n = 0;
    for (const auto& e : sim::events) n += e.kind == k;
    return n;
}

static bool is_code(const history::Event* e, const char* code) { return e && e->code == history::code_of(code); }

static void test_events() {
    using history::Kind;
    using history::Source;
    // pump 4 (08, 12, 16, 20 h): a boost over 2 doses runs out by itself
    CHECK(scheduler::set_schedule(3, spread(480, 1200, 4, 4000)) == nullptr);
    CHECK(scheduler::boost_start(3, 2000, 0, 2, Source::Api) == nullptr);
    auto* e = sim::last_event(Kind::Boost, 4);
    CHECK(is_code(e, "started") && e->source == Source::Api && e->target_ul == 2000 && e->value == -2);
    sim::run_until(sim::utc() + 2 * 86400);
    e = sim::last_event(Kind::Boost, 4);
    CHECK(is_code(e, "finished") && e->source == Source::Schedule && e->done_ul == 2000 && e->value == -2);

    // cancelled before its first dose
    CHECK(scheduler::boost_start(3, 2000, 1, 0, Source::Manual) == nullptr);
    CHECK(sim::last_event(Kind::Boost, 4)->value == 1);
    scheduler::boost_stop(3, Source::Mqtt);
    e = sim::last_event(Kind::Boost, 4);
    CHECK(is_code(e, "cancelled") && e->source == Source::Mqtt && e->done_ul == 0 && e->target_ul == 2000);
    const size_t boosts = count_events(Kind::Boost);
    scheduler::boost_stop(3, Source::Mqtt);  // nothing running: no event
    CHECK(count_events(Kind::Boost) == boosts);

    // the plan removed: the boost has no slots left and ends, the plan change is recorded
    CHECK(scheduler::boost_start(3, 3000, 0, 3) == nullptr);
    CHECK(scheduler::set_schedule(3, sched::PumpSchedule{}, nullptr, Source::Manual) == nullptr);
    e = sim::last_event(Kind::Boost, 4);
    CHECK(is_code(e, "finished") && e->done_ul == 0);
    CHECK(is_code(sim::last_event(Kind::Schedule, 4), "cleared"));
    CHECK(scheduler::set_schedule(3, spread(480, 1200, 4, 4000), nullptr, Source::Api) == nullptr);
    e = sim::last_event(Kind::Schedule, 4);
    CHECK(is_code(e, "set") && e->source == Source::Api && e->target_ul == 4000 && e->value == 4);
    CHECK(scheduler::set_schedule(3, plan({single(540, 1000), single(600, 1500)}), nullptr, Source::Manual) == nullptr);
    e = sim::last_event(Kind::Schedule, 4);
    CHECK(e->target_ul == 2500 && e->value == 2);
    size_t plans = count_events(Kind::Schedule);
    CHECK(scheduler::set_schedule(3, spread(480, 1200, 4, 4000)) == nullptr);  // without source (restore)
    CHECK(count_events(Kind::Schedule) == plans);
    // the same plan again: not saved, no entry
    const int saves = store::sch_saves[3];
    CHECK(scheduler::set_schedule(3, spread(480, 1200, 4, 4000), nullptr, Source::Api) == nullptr);
    CHECK(count_events(Kind::Schedule) == plans && store::sch_saves[3] == saves);
    CHECK(scheduler::set_schedule(3, spread(480, 1200, 5, 4000), nullptr, Source::Api) == nullptr);
    CHECK(count_events(Kind::Schedule) == plans + 1 && store::sch_saves[3] == saves + 1);
    CHECK(scheduler::set_schedule(3, sched::PumpSchedule{}, nullptr, Source::Api) == nullptr);
    plans = count_events(Kind::Schedule);
    CHECK(scheduler::set_schedule(3, sched::PumpSchedule{}, nullptr, Source::Api) == nullptr);
    CHECK(count_events(Kind::Schedule) == plans);
    CHECK(scheduler::set_schedule(3, spread(480, 1200, 4, 4000)) == nullptr);

    // lock rules (device)
    CHECK(scheduler::set_locks(scheduler::locks(), nullptr, Source::Api) == nullptr);
    e = sim::last_event(Kind::Locks, 0);
    CHECK(is_code(e, "set") && e->value == scheduler::locks().count);

    // mode and other settings
    auto set = dosing::settings(3);
    set.mode = dose::Mode::ManualOnly;
    const size_t others = count_events(Kind::Settings);
    CHECK(dosing::set_settings(3, set, Source::Mqtt) == nullptr);
    e = sim::last_event(Kind::Mode, 4);
    CHECK(e && e->source == Source::Mqtt && e->value == static_cast<int32_t>(dose::Mode::ManualOnly));
    CHECK(count_events(Kind::Settings) == others);  // only the mode changed
    std::strcpy(set.name, "Kalium");
    CHECK(dosing::set_settings(3, set, Source::Manual) == nullptr);
    CHECK(count_events(Kind::Settings) == others + 1);
    CHECK(dosing::set_settings(3, set, Source::Manual, dosing::Direction::Ccw) == nullptr);  // direction changed
    CHECK(count_events(Kind::Settings) == others + 2);
    const size_t modes = count_events(Kind::Mode);
    set.mode = dose::Mode::Auto;
    set.name[0] = 0;
    CHECK(dosing::set_settings(3, set) == nullptr);  // without source (restore)
    CHECK(count_events(Kind::Mode) == modes && count_events(Kind::Settings) == others + 2);
}

static void test_supply() {
    // no 24 V: due slots of pump 5 are skipped (not delayed) with the reason
    const uint64_t b = total(4);
    dosing::set_start_guard([]() -> const char* { return "supply_missing"; });
    sim::run_until(sim::utc() + 86400);
    const auto st = scheduler::status(4);
    CHECK(total(4) == b && st.skipped > 0 && !st.delayed);
    CHECK_STR(st.last_skip_reason, "supply_missing");
    CHECK(is_code(sim::last_event(history::Kind::Skip, 5), "supply_missing"));
    dosing::set_start_guard(nullptr);
    sim::run_until(sim::utc() + 86400);
    CHECK(total(4) > b);
}

static void test_update_accepted() {
    // An update was accepted and its download has not locked the pumps yet (start guard
    // "locked"): the due slot of pump 5 waits instead of being skipped and runs after it
    auto st = scheduler::status(4);
    CHECK(st.has_next);
    const int64_t due = st.next_utc;
    const uint64_t b = total(4);
    dosing::set_start_guard([]() -> const char* { return "locked"; });
    sim::run_until(due + 120);
    st = scheduler::status(4);
    CHECK(st.delayed && st.delay_reason && std::strcmp(st.delay_reason, "locked") == 0 && total(4) == b);
    dosing::set_start_guard(nullptr);  // the update failed: the pumps are free again
    sim::run_until(due + 300);
    st = scheduler::status(4);
    CHECK(!st.delayed && total(4) > b && st.last_dose_at >= due + 120);
    const auto* e = sim::last_event(history::Kind::Skip, 5);
    CHECK(!e || e->utc < due);  // not skipped
}

// A run state written while the clock was days ahead: started again from now
// Pump 1 and pump 2 start with the same plan and catch up slots up to an hour old. The state of
// pump 2 is a copy, the EEPROM did not answer: its slot at 13:00 may have run, so it is skipped.
static void seed_older_copy() {
    for (int p : {0, 1}) {
        store::sch[p] = plan({single(780, 1000), single(825, 500)});  // 13:00, 13:45
        store::sch[p].power_loss = sched::PowerLoss::CatchUpWindow;
        store::sch[p].catch_up_min = 60;
        store::run[p].cursor = sched::Cursor{local(11, 6, 12, 30), 0};
        store::have_run[p] = true;
    }
    store::run_older[1] = true;
}

static void test_older_copy() {
    sim::run_for(30);  // 13:30
    CHECK(total(0) == 1000 && total(1) == 0);
    CHECK(scheduler::status(0).skipped == 0 && scheduler::status(1).skipped == 1);
    CHECK_STR(scheduler::status(1).last_skip_reason, "missed");
    sim::run_for(16 * 60);  // 13:46: from the start on it is known what ran
    CHECK(total(0) == 1500 && total(1) == 500 && scheduler::status(1).skipped == 1);
    for (int p : {0, 1}) CHECK(scheduler::set_schedule(p, sched::PumpSchedule{}) == nullptr);
    scheduler::clear_skipped();
    sim::events.clear();
}

static void test_cursor_in_future() {
    sim::run_for(1);
    CHECK(store::run[4].cursor.utc <= sim::utc());
    const int resets = TaskWdt::resets;
    run_once(sim::sched_task);
    CHECK(TaskWdt::resets == resets + 1);  // every pass tells the watchdog
}

// Queued manual doses that do not run, a time zone the device does not
// understand, and a new plan while a slot waits
static void test_error_paths() {
    const sched::Locks before = scheduler::locks();
    sim::set_utc(sim::utc() + 86400);  // the earlier jobs are long over
    sim::run_for(2);
    for (int p : {2, 3}) CHECK(scheduler::set_schedule(p, sched::PumpSchedule{}) == nullptr);
    sched::Locks l;
    l.count = 1;
    l.rules[0] = sched::LockRule{2, 3, 180};  // longer than a dose may wait for anything else
    l.manual = sched::ManualDuringLock::Queue;
    CHECK(scheduler::set_locks(l) == nullptr);
    bool queued = false;
    int64_t retry = 0;
    const uint64_t b3 = total(3);
    CHECK(scheduler::manual_dose(2, 1000, dosing::Trigger::Api, -1, &retry, &queued) == nullptr && !queued);
    sim::run_for(30);
    // cancelled by the user
    CHECK(scheduler::manual_dose(3, 500, dosing::Trigger::Api, -1, &retry, &queued) == nullptr && queued);
    scheduler::cancel_queued(3);
    scheduler::cancel_queued(9);
    CHECK(!scheduler::status(3).queued);
    sim::run_for(181 * 60);  // lock time over
    CHECK(total(3) == b3);
    // the pump is switched off while the dose waits: it fails and is not kept
    CHECK(scheduler::manual_dose(2, 1000, dosing::Trigger::Api, -1, &retry, &queued) == nullptr && !queued);
    sim::run_for(30);
    CHECK(scheduler::manual_dose(3, 500, dosing::Trigger::Api, -1, &retry, &queued) == nullptr && queued);
    const auto set3 = dosing::settings(3);
    auto off = set3;
    off.mode = dose::Mode::Disabled;
    CHECK(dosing::set_settings(3, off) == nullptr);
    sim::run_for(2);
    CHECK(!scheduler::status(3).queued && total(3) == b3);
    CHECK(dosing::set_settings(3, set3) == nullptr);
    CHECK(scheduler::set_locks(sched::Locks{}) == nullptr);

    // a time zone the device does not understand: the plans run on UTC
    const int64_t now = sim::utc();
    const char* tz = sim::tz;
    sim::tz = "not a zone";
    CHECK(scheduler::to_local(now) == now);
    CHECK(scheduler::today() == static_cast<int32_t>(now / 86400));
    sim::tz = tz;
    CHECK(scheduler::to_local(now) == tz::to_local(g_zone, now));
    sim::time_valid = false;
    CHECK(scheduler::today() == -1);
    scheduler::BoostPreview v{};
    CHECK_STR(scheduler::boost_preview(3, 3, 0, &v), "time_invalid");
    sim::time_valid = true;

    // a slot waits behind a manual dose and the plan is replaced: the slot is gone
    const int64_t local_now = tz::to_local(g_zone, sim::utc());
    const uint16_t slot = static_cast<uint16_t>((local_now % 86400 / 60 + 15) / 5 * 5 % 1440);
    CHECK(scheduler::set_schedule(3, plan({single(slot, 1000)})) == nullptr);
    const int64_t due = scheduler::status(3).next_utc;
    CHECK(due > sim::utc() && due < sim::utc() + 1800);
    sim::run_until(due - 5);
    const uint64_t b = total(3);
    CHECK(scheduler::manual_dose(3, 40000, dosing::Trigger::Api, -1, &retry, &queued) == nullptr);
    sim::run_for(10);
    auto st = scheduler::status(3);
    CHECK(st.delayed);
    CHECK_STR(st.delay_reason, "pump_busy");
    CHECK(scheduler::set_schedule(3, plan({single(static_cast<uint16_t>((slot + 600) % 1440), 1000)})) == nullptr);
    CHECK(!scheduler::status(3).delayed);
    sim::run_for(120);
    CHECK(total(3) == b + 40000);  // the manual dose only
    CHECK(scheduler::set_schedule(3, sched::PumpSchedule{}) == nullptr);
    CHECK(scheduler::set_locks(before) == nullptr);
}

// The clock set back by days while running (an RTC that ran ahead, corrected
// by NTP or by hand): the plan starts again from now at once instead of
// waiting until the clock reaches its last slot again; a slot waiting to
// start is dropped
static void test_clock_set_back() {
    const int64_t local_now = tz::to_local(g_zone, sim::utc());
    const uint16_t slot = static_cast<uint16_t>((local_now % 86400 / 60 + 15) / 5 * 5 % 1440);
    CHECK(scheduler::set_schedule(3, plan({single(slot, 1000)})) == nullptr);
    const int64_t due = scheduler::status(3).next_utc;  // today in 15 to 20 min
    // three days ahead: the slot there comes while a manual dose runs
    sim::utc_offset += due + 3 * 86400 - 5 - sim::utc();
    sim::run_for(1);
    const uint64_t b = total(3);
    int64_t retry = 0;
    bool queued = false;
    CHECK(scheduler::manual_dose(3, 40000, dosing::Trigger::Api, -1, &retry, &queued) == nullptr && !queued);
    sim::run_for(10);
    CHECK(scheduler::status(3).delayed);
    // back to the right time: the plan goes on from now, the waiting slot is gone
    sim::utc_offset -= 3 * 86400;
    sim::run_for(2);
    CHECK(!scheduler::status(3).delayed && store::run[3].cursor.utc <= sim::utc());
    CHECK(scheduler::status(3).next_utc == due + 86400);
    sim::run_for(120);
    CHECK(total(3) == b + 40000);  // the manual dose only
    sim::run_until(due + 86400 + 30);
    CHECK(total(3) == b + 40000 + 1000 && scheduler::status(3).last_dose_at == dosing::status(3).last_at);
    CHECK(dosing::status(3).last_at >= due + 86400);
    CHECK(scheduler::set_schedule(3, sched::PumpSchedule{}) == nullptr);
}

// "Every N days" with N up to 30: the next dose is known however far ahead it
// lies, not only within the next week
static void test_next_far_ahead() {
    const int32_t today = scheduler::today();
    const auto at_6 = [](int32_t day) { return tz::to_utc(g_zone, int64_t(day) * 86400 + 6 * 3600); };
    // every 14 days at 06:00, next in 10 days
    auto p = plan({single(360, 1000)});
    p.days.mode = sched::DayMode::Interval;
    p.days.interval = 14;
    p.days.anchor_day = today + 10;
    CHECK(scheduler::set_schedule(3, p) == nullptr);
    auto st = scheduler::status(3);
    CHECK(st.has_next && st.next_utc == at_6(today + 10) && st.next_ul == 1000);
    // it runs then (device off until shortly before); the one after it is 14 days later
    const uint64_t b = total(3);
    sim::set_utc(at_6(today + 10) - 60);
    sim::run_until(at_6(today + 10) + 30);
    st = scheduler::status(3);
    CHECK(total(3) == b + 1000 && st.last_dose_at == dosing::status(3).last_at);
    CHECK(st.last_dose_at >= at_6(today + 10));
    CHECK(st.has_next && st.next_utc == at_6(today + 24));
    // every 30 days, today's dose already done: the next one in 30 days
    p.days.interval = 30;
    CHECK(scheduler::set_schedule(3, p) == nullptr);
    st = scheduler::status(3);
    CHECK(st.has_next && st.next_utc == at_6(today + 40));
    CHECK(scheduler::set_schedule(3, sched::PumpSchedule{}) == nullptr);
}

// "Every 14 days": the range (and with it the container-low alarm) is the
// same on every day, whether the coming week has the dose day or not, and
// drops by 14 days with each dose
static void test_forecast_interval() {
    const int32_t today = scheduler::today();
    const auto at_h = [](int32_t day, int h) { return tz::to_utc(g_zone, int64_t(day) * 86400 + h * 3600); };
    auto p = plan({single(360, 10000)});  // 10 ml at 06:00, next in 10 days
    p.days.mode = sched::DayMode::Interval;
    p.days.interval = 14;
    p.days.anchor_day = today + 10;
    CHECK(scheduler::set_schedule(3, p) == nullptr);
    CHECK(dosing::set_container(3, 100000, 100000) == nullptr);
    const auto st = scheduler::status(3);
    CHECK(st.has_plan && !st.every_day && st.plan_day_ul == 10000 && st.plan_day_doses == 1 && st.planned_today_ul == 0);
    // a boost over 3 days finds no dose; over 2 doses it ends with the second, 24 days ahead
    scheduler::BoostPreview v{};
    CHECK(scheduler::boost_preview(3, 3, 0, &v) == nullptr && v.doses == 0 && v.end_utc == 0);
    CHECK(scheduler::boost_preview(3, 0, 2, &v) == nullptr && v.doses == 2 && v.end_utc == at_h(today + 24, 6));
    CHECK(scheduler::boost_preview(3, 11, 0, &v) == nullptr && v.doses == 1);
    const auto range_on = [&](int32_t day) {  // at 07:00
        sim::set_utc(at_h(day, 7));
        sim::run_for(1);
        return scheduler::status(3).remaining_days;
    };
    for (int32_t d = today; d < today + 10; ++d) {  // 10 doses left: 140 days
        const float r = range_on(d);
        CHECK(r > 139.9f && r < 140.1f);
    }
    sim::set_utc(at_h(today + 10, 6) - 60);
    sim::run_until(at_h(today + 10, 6) + 120);
    CHECK(dosing::status(3).state.remaining_ul == 90000);
    for (int32_t d = today + 10; d < today + 24; ++d) {  // 9 doses left: 126 days
        const float r = range_on(d);
        CHECK(r > 125.9f && r < 126.1f);
    }
    CHECK(scheduler::set_schedule(3, sched::PumpSchedule{}) == nullptr);
}

// Pump 4 until a time: amount dosed and doses skipped
struct Runs {
    uint64_t ul;
    int skipped;
};
static Runs run_pump4_until(int64_t t) {
    const uint64_t b = total(3);
    const size_t e0 = sim::events.size();
    sim::run_until(t);
    int skipped = 0;
    for (size_t i = e0; i < sim::events.size(); ++i)
        if (sim::events[i].kind == history::Kind::Skip && sim::events[i].pump == 4) ++skipped;
    return {total(3) - b, skipped};
}

// A daily limit as large as the daily amount of the plan lets every dose run.
// Rolling 24 h counts the hours started within the last 24 h, so that
// yesterday's dose at the same time no longer counts. A calendar day in a time
// zone with an offset of hh:30 starts at local midnight, not at the full UTC
// hour before it. Only on the day the clocks go forward are two doses at the
// same time 23 h apart: with rolling 24 h one of them is skipped (documented).
static void test_limit_window() {
    auto set = dosing::settings(3);
    set.daily_limit_ul = 1000;
    CHECK(dosing::set_settings(3, set) == nullptr);
    auto eng = dosing::engineering();
    eng.limit_mode = dose::LimitMode::Rolling24h;
    CHECK(dosing::set_engineering(eng) == nullptr);
    // rolling 24 h: 1 ml once a day (in 15 to 20 min)
    dosing::clear_today();
    const int64_t local_now = tz::to_local(g_zone, sim::utc());
    const uint16_t slot = static_cast<uint16_t>((local_now % 86400 / 60 + 15) / 5 * 5 % 1440);
    CHECK(scheduler::set_schedule(3, plan({single(slot, 1000)})) == nullptr);
    Runs r = run_pump4_until(scheduler::status(3).next_utc + 3 * 86400 + 60);
    CHECK(r.ul == 4000 && r.skipped == 0);
    // rolling 24 h: 0.5 ml at 08:00 and at 20:00
    dosing::clear_today();
    CHECK(scheduler::set_schedule(3, plan({single(480, 500), single(1200, 500)})) == nullptr);
    r = run_pump4_until(scheduler::status(3).next_utc + 2 * 86400 + 60);
    CHECK(r.ul == 2500 && r.skipped == 0);
    // rolling 24 h, 1 ml at 08:00 around the day the clocks go forward (Sunday 28 March 2027):
    // only that dose is skipped
    CHECK(scheduler::set_schedule(3, sched::PumpSchedule{}) == nullptr);
    sim::set_utc(tz::to_utc(g_zone, civil::to_unix({2027, 3, 26, 12, 0, 0, 0})));
    sim::run_for(2);
    dosing::clear_today();
    CHECK(scheduler::set_schedule(3, plan({single(480, 1000)})) == nullptr);
    r = run_pump4_until(tz::to_utc(g_zone, civil::to_unix({2027, 3, 30, 8, 1, 0, 0})));
    CHECK(r.ul == 3000 && r.skipped == 1);
    CHECK(is_code(sim::last_event(history::Kind::Skip, 4), "daily_limit"));
    // calendar day in India (+5:30): 0.5 ml at 12:00 and at 23:45
    eng.limit_mode = dose::LimitMode::CalendarDay;
    CHECK(dosing::set_engineering(eng) == nullptr);
    const char* cet = sim::tz;
    set_zone("IST-5:30");
    dosing::clear_today();
    CHECK(scheduler::set_schedule(3, plan({single(720, 500), single(1425, 500)})) == nullptr);
    r = run_pump4_until(scheduler::status(3).next_utc + 3 * 86400 + 60);
    CHECK(r.ul == 3500 && r.skipped == 0);
    CHECK(scheduler::set_schedule(3, sched::PumpSchedule{}) == nullptr);
    set_zone(cet);
    set.daily_limit_ul = 0;
    CHECK(dosing::set_settings(3, set) == nullptr);
}

// A manual dose waits in the queue for a lock time: a slot that comes due meanwhile waits
// behind it and runs after it, instead of counting as missed once the queue is empty
static void test_queue_holds_slot() {
    sim::run_for(31 * 60);  // the earlier doses of pump 4 are past any lock time
    sched::Locks l;
    l.count = 1;
    l.rules[0] = sched::LockRule{2, 3, 30};
    l.manual = sched::ManualDuringLock::Queue;
    CHECK(scheduler::set_locks(l) == nullptr);
    // pump 4: 0.7 ml in 6 to 10 min
    const int64_t local_now = tz::to_local(g_zone, sim::utc());
    const uint16_t slot = static_cast<uint16_t>((local_now % 86400 / 60 + 10) / 5 * 5 % 1440);
    CHECK(scheduler::set_schedule(3, plan({single(slot, 700)})) == nullptr);
    const int64_t due = scheduler::status(3).next_utc;
    // pump 3 doses, then a manual dose of pump 4 waits for the end of its lock time (30 min)
    bool queued = false;
    int64_t retry = 0;
    CHECK(scheduler::manual_dose(2, 1000, dosing::Trigger::Api, -1, &retry, &queued) == nullptr && !queued);
    sim::run_for(30);
    const uint64_t b3 = total(3);
    const size_t ev0 = sim::events.size();
    CHECK(scheduler::manual_dose(3, 500, dosing::Trigger::Api, -1, &retry, &queued) == nullptr && queued);
    sim::run_until(due + 60);
    auto st = scheduler::status(3);
    CHECK(st.queued && st.delayed && st.delay_reason && std::strcmp(st.delay_reason, "collision_lock") == 0);
    CHECK(total(3) == b3);
    // the lock time ends: first the queued dose, then the slot; nothing is skipped
    sim::run_until(due + 40 * 60);
    st = scheduler::status(3);
    CHECK(!st.queued && !st.delayed && total(3) == b3 + 500 + 700);
    std::vector<history::Source> doses;
    int skips = 0;
    for (size_t k = ev0; k < sim::events.size(); ++k) {
        const history::Event& e = sim::events[k];
        if (e.pump != 4) continue;
        if (e.kind == history::Kind::Dose) doses.push_back(e.source);
        if (e.kind == history::Kind::Skip) ++skips;
    }
    CHECK(doses.size() == 2 && doses[0] == history::Source::Api && doses[1] == history::Source::Schedule);
    CHECK(skips == 0);
    CHECK(scheduler::set_schedule(3, sched::PumpSchedule{}) == nullptr);
    CHECK(scheduler::set_locks(sched::Locks{}) == nullptr);
}

// The day of a test: the next one after those before it
static int32_t g_day = 0;
static void next_day() { g_day = scheduler::today() + 1; }
static int64_t at(int h, int m, int s = 0) { return tz::to_utc(g_zone, int64_t(g_day) * 86400 + h * 3600 + m * 60 + s); }

static void lock_3_4(uint16_t gap_min) {
    sched::Locks l;
    l.count = 1;
    l.rules[0] = sched::LockRule{2, 3, gap_min};
    l.manual = sched::ManualDuringLock::Queue;
    CHECK(scheduler::set_locks(l) == nullptr);
}

// A dose by hand: "started", "queued" or the error
static const char* by_hand(int p, uint32_t ul, int tier = -1) {
    int64_t retry = 0;
    bool queued = false;
    const char* e = scheduler::manual_dose(p, ul, dosing::Trigger::Manual, tier, &retry, &queued);
    return e ? e : queued ? "queued" : "started";
}

static bool waits(int p, const char* reason) {
    const auto st = scheduler::status(p);
    return st.delayed && is(st.delay_reason, reason);
}

// Skipped slots of a pump in the history since event n0
static int skips(int p, size_t n0) {
    int n = 0;
    for (size_t k = n0; k < sim::events.size(); ++k)
        if (history::counted_skip(sim::events[k]) && sim::events[k].pump == p + 1) n += sim::events[k].value;
    return n;
}

// The last entry of pump p: a dose by hand (from the web UI) of ul that was dropped while it waited
static bool dropped(int p, const char* reason, uint32_t ul) {
    const auto* e = sim::last_event(history::Kind::Skip, p + 1);
    return e && e->source == history::Source::Manual && e->target_ul == ul && e->value == 1 && is_code(e, reason) &&
           e->utc + 2 >= uint32_t(sim::utc());
}

// A lock time ends by itself: a dose waits for it, however long it takes, also when the other pump
// doses again meanwhile. max_delay_min only counts what holds it up besides.
static void test_long_lock() {
    CHECK(scheduler::config().max_delay_min < 150);
    const auto low = []() -> const char* { return "supply_low"; };
    CHECK(scheduler::set_schedule(3, plan({single(480, 1000), single(1080, 1000)})) == nullptr);  // 08:00, 18:00

    // lock time until 12:50, then until 17:00
    next_day();
    lock_3_4(300);
    sim::run_until(at(7, 50));
    CHECK_STR(by_hand(2, 1000), "started");
    const uint64_t b = total(3);
    const size_t e0 = sim::events.size();
    sim::run_until(at(8, 1));
    CHECK(waits(3, "collision_lock") && scheduler::status(3).retry_at == at(12, 50));
    CHECK(scheduler::status(3).delayed_since == at(8, 0));
    // the 24 V supply dips for a moment, for the waiting dose and for one by hand behind it
    CHECK_STR(by_hand(3, 300), "queued");
    dosing::set_start_guard(low);
    sim::run_for(5);
    CHECK(waits(3, "collision_lock") && scheduler::status(3).queued);
    dosing::set_start_guard(nullptr);
    sim::run_until(at(12, 0));
    CHECK_STR(by_hand(2, 1000), "started");  // the pump that holds the lock doses again
    sim::run_until(at(16, 59, 58));
    CHECK(waits(3, "collision_lock") && scheduler::status(3).queued && total(3) == b);
    // the dose by hand first, then the one of 08:00, on time the one of 18:00
    sim::run_until(at(17, 0, 30));
    CHECK(!scheduler::status(3).queued && !scheduler::status(3).delayed && total(3) == b + 300 + 1000);
    sim::run_until(at(18, 0, 30));
    CHECK(total(3) == b + 300 + 2000 && skips(3, e0) == 0);

    // an update just when a lock time longer than the limit ends: the dose starts after it
    CHECK(scheduler::set_schedule(3, plan({single(480, 1000)})) == nullptr);  // 08:00 only
    next_day();
    lock_3_4(150);
    sim::run_until(at(7, 50));
    CHECK_STR(by_hand(2, 1000), "started");
    sim::run_until(at(10, 19, 30));
    CHECK(waits(3, "collision_lock") && total(3) == b + 2300);
    sim::locked = true;
    sim::run_until(at(10, 20, 30));
    CHECK(waits(3, "locked") && scheduler::status(3).retry_at == 0);
    sim::locked = false;
    sim::run_until(at(10, 21));
    CHECK(total(3) == b + 3300 && skips(3, e0) == 0);

    // locked without end: dropped, and so is a dose by hand
    next_day();
    sim::run_until(at(7, 50));
    CHECK_STR(by_hand(2, 1000), "started");
    sim::run_until(at(10, 10));
    CHECK_STR(by_hand(3, 300), "queued");
    sim::run_until(at(10, 15));
    sim::locked = true;
    const int64_t end = at(10, 15) + scheduler::config().max_delay_min * 60;
    sim::run_until(end - 1);
    CHECK(waits(3, "locked") && scheduler::status(3).queued);
    sim::run_until(end + 2);
    CHECK(!scheduler::status(3).delayed && !scheduler::status(3).queued && skips(3, e0) == 1);
    CHECK_STR(scheduler::status(3).last_skip_reason, "delay_timeout");
    int by_hand_n = 0;  // the dose by hand has its own entry, and the count of the schedule goes without it
    for (size_t k = e0; k < sim::events.size(); ++k) {
        const auto& e = sim::events[k];
        if (e.kind != history::Kind::Skip || e.source != history::Source::Manual) continue;
        CHECK(e.pump == 4 && e.target_ul == 300 && is_code(&e, "delay_timeout"));
        ++by_hand_n;
    }
    CHECK(by_hand_n == 1 && scheduler::status(3).skipped == 1);
    sim::locked = false;
    sim::run_until(at(17, 0));
    CHECK(total(3) == b + 3300);

    // the rule is shortened, then deleted: the waiting dose goes by the new one at once
    next_day();
    sim::run_until(at(7, 50));
    CHECK_STR(by_hand(2, 1000), "started");
    sim::run_until(at(8, 10));
    CHECK(waits(3, "collision_lock") && scheduler::status(3).retry_at == at(10, 20));
    lock_3_4(60);
    sim::run_for(2);
    CHECK(waits(3, "collision_lock") && scheduler::status(3).retry_at == at(8, 50));
    CHECK(scheduler::set_locks(sched::Locks{}) == nullptr);
    sim::run_for(10);
    CHECK(total(3) == b + 4300 && !scheduler::status(3).delayed);

    // a dose by hand that the daily limit stops at the end of the lock time is no skipped one either
    next_day();
    lock_3_4(60);
    sim::run_until(at(6, 0));
    CHECK_STR(by_hand(2, 1000), "started");
    sim::run_until(at(6, 10));
    CHECK_STR(by_hand(3, 300), "queued");
    auto limit = dosing::settings(3);
    limit.daily_limit_ul = 200;
    CHECK(dosing::set_settings(3, limit) == nullptr);
    sim::run_until(at(7, 0, 1));
    CHECK(!scheduler::status(3).queued && dropped(3, "daily_limit", 300));
    CHECK(scheduler::status(3).skipped == 0 && skips(3, e0) == 1);
    limit.daily_limit_ul = 0;
    CHECK(dosing::set_settings(3, limit) == nullptr);
    sim::run_until(at(8, 0, 30));
    CHECK(total(3) == b + 5300);  // the plan goes on

    // switched off while its dose waits: the plan rests, nothing waits any more
    next_day();
    lock_3_4(300);
    sim::run_until(at(7, 50));
    CHECK_STR(by_hand(2, 1000), "started");
    sim::run_until(at(8, 10));
    CHECK(waits(3, "collision_lock"));
    CHECK_STR(by_hand(3, 300), "queued");
    scheduler::cancel_queued(3);  // taken back by the user: no entry
    auto set = dosing::settings(3);
    set.mode = dose::Mode::ManualOnly;
    CHECK(dosing::set_settings(3, set) == nullptr);
    sim::run_for(2);
    CHECK(!scheduler::status(3).delayed && skips(3, e0) == 1);
    CHECK(sim::last_event(history::Kind::Skip, 4)->utc < uint32_t(at(8, 0)));
    set.mode = dose::Mode::Auto;
    CHECK(dosing::set_settings(3, set) == nullptr);
    sim::run_until(at(13, 0));
    CHECK(total(3) == b + 5300);
    CHECK(scheduler::set_schedule(3, sched::PumpSchedule{}) == nullptr);
    CHECK(scheduler::set_locks(sched::Locks{}) == nullptr);
}

// A plan saved while a dose waits: the dose stays when the new plan has it as well, otherwise the
// history tells that it did not run. It is no skipped dose then: the user changed the plan.
static void test_plan_change_while_waiting() {
    const int p = 3;
    const auto wait_for_lock = [&](const sched::PumpSchedule& s) {
        CHECK(scheduler::set_schedule(p, s) == nullptr);
        next_day();
        lock_3_4(60);
        sim::run_until(at(7, 50));
        CHECK_STR(by_hand(2, 1000), "started");
        sim::run_until(at(8, 20, 30));
        CHECK(waits(p, "collision_lock") && scheduler::status(p).retry_at == at(8, 50));
    };
    // another amount, and times that have passed by now: those before 08:20 never existed
    wait_for_lock(plan({single(480, 1000), single(1080, 1000)}));  // 08:00, 18:00
    uint64_t b = total(p);
    size_t e0 = sim::events.size();
    CHECK(scheduler::set_schedule(p, plan({single(420, 100), single(480, 1500), single(490, 100), single(495, 100),
                                           single(505, 400)})) == nullptr);  // 08:25 is still to come
    CHECK(waits(p, "collision_lock") && scheduler::status(p).delayed_since == at(8, 0));
    CHECK(scheduler::status(p).next_utc == at(8, 0) && scheduler::status(p).next_ul == 1500);
    CHECK(store::run[p].cursor.utc == at(8, 0) && store::run[p].cursor.tag < 480 * 16 + 1);  // a power cut now: missed
    sim::run_until(at(8, 50, 30));
    CHECK(total(p) == b + 1500 && !scheduler::status(p).delayed);
    CHECK(skips(p, e0) == 1);  // 08:25 came due behind the waiting one, as ever
    CHECK(scheduler::status(p).next_utc == at(24 + 7, 0));

    // the same plan again, as a restored backup brings it: the dose waits on
    wait_for_lock(plan({single(480, 1000)}));
    b = total(p);
    e0 = sim::events.size();
    sched::PumpSchedule all[5];
    for (int q = 0; q < 5; ++q) all[q] = scheduler::schedule(q);
    CHECK(scheduler::set_all(all, scheduler::locks(), scheduler::config()) == nullptr);
    CHECK(waits(p, "collision_lock"));
    sim::run_until(at(8, 50, 30));
    CHECK(total(p) == b + 1000 && skips(p, e0) == 0);

    // the new plan has another time: the dose is gone, with an entry, and nothing else is skipped
    wait_for_lock(plan({single(480, 1000)}));
    b = total(p);
    e0 = sim::events.size();
    const auto before = scheduler::status(p);
    CHECK(scheduler::set_schedule(p, plan({single(540, 700)})) == nullptr);
    auto st = scheduler::status(p);
    CHECK(!st.delayed && !st.delay_reason && st.next_utc == at(9, 0));
    CHECK(st.skipped == before.skipped && st.last_skip_at == before.last_skip_at);
    const auto* e = sim::last_event(history::Kind::Skip, p + 1);
    CHECK(sim::events.size() == e0 + 1 && e && is_code(e, "plan_changed") && e->target_ul == 1000 && e->value == 1);
    CHECK(e && e->source == history::Source::Schedule && e->utc == uint32_t(sim::utc()));
    sim::run_until(at(9, 0, 30));
    CHECK(total(p) == b + 700);

    // the same when the plan is deleted; with a boost its share goes to the doses to come
    CHECK(scheduler::set_schedule(p, plan({single(480, 1000), single(1080, 1000)})) == nullptr);
    next_day();
    lock_3_4(60);
    sim::run_until(at(7, 50));
    CHECK(scheduler::boost_start(p, 1000, 0, 4) == nullptr);
    CHECK_STR(by_hand(2, 1000), "started");
    sim::run_until(at(8, 20));
    CHECK(waits(p, "collision_lock") && scheduler::status(p).boost.remaining_ul == 1000);
    b = total(p);
    CHECK(scheduler::set_schedule(p, plan({single(480, 500), single(1080, 1000)})) == nullptr);  // stays
    CHECK(scheduler::status(p).boost.remaining_ul == 1000 && scheduler::status(p).boost.slots_left == 4);
    CHECK(scheduler::set_schedule(p, plan({single(1080, 1000)})) == nullptr);  // gone
    CHECK(scheduler::status(p).boost.remaining_ul == 1000 && scheduler::status(p).boost.slots_left == 4);
    sim::run_until(at(18, 0, 30));
    CHECK(total(p) == b + 1250);
    // a boost over days counts the waiting dose, but not the times that have passed
    scheduler::boost_stop(p);
    CHECK(scheduler::set_schedule(p, plan({single(480, 1000), single(1080, 1000)})) == nullptr);
    next_day();
    sim::run_until(at(7, 50));
    CHECK(scheduler::boost_start(p, 1000, 1) == nullptr && scheduler::status(p).boost.slots_left == 2);
    CHECK_STR(by_hand(2, 1000), "started");
    sim::run_until(at(8, 20));
    CHECK(waits(p, "collision_lock"));
    b = total(p);
    CHECK(scheduler::set_schedule(p, plan({single(480, 1000), single(490, 100), single(495, 100),
                                           single(1080, 1000)})) == nullptr);
    CHECK(scheduler::status(p).boost.slots_left == 2 && scheduler::status(p).boost.remaining_ul == 1000);
    sim::run_until(at(18, 0, 30));
    CHECK(total(p) == b + 3000 && !scheduler::status(p).boost.total_ul);
    CHECK(scheduler::set_schedule(p, sched::PumpSchedule{}) == nullptr);
    CHECK(scheduler::set_locks(sched::Locks{}) == nullptr);
}

// The scheduled doses go before a boost: it only takes what they leave of the daily limit
static void test_boost_beside_limit() {
    const int p = 3;
    CHECK(scheduler::set_schedule(p, spread(480, 1200, 4, 4000)) == nullptr);  // 08, 12, 16, 20 h, 1 ml each
    auto set = dosing::settings(p);
    const auto before = set;
    auto eng = dosing::engineering();
    const auto eng_before = eng;
    set.daily_limit_ul = 5000;
    CHECK(dosing::set_settings(p, set) == nullptr);
    next_day();
    sim::run_until(at(7, 0));
    dosing::clear_today();
    size_t e0 = sim::events.size();
    uint64_t b = total(p);
    CHECK(scheduler::boost_start(p, 6000, 3) == nullptr);  // 12 doses, 0.5 ml each: 6 ml a day
    auto st = scheduler::status(p);
    CHECK(st.next_boost_ul == 500 && st.boost_today_ul == 1000 && !st.boost.limited);
    sim::run_until(at(8, 0, 30));
    CHECK(total(p) == b + 1500);
    sim::run_until(at(12, 0, 30));
    CHECK(total(p) == b + 3000 && !scheduler::status(p).boost.limited);
    CHECK(scheduler::status(p).next_boost_ul == 0);  // 2 ml are left today, for 16:00 and 20:00
    sim::run_until(at(16, 0, 30));
    CHECK(total(p) == b + 4000 && scheduler::status(p).boost.limited);
    CHECK(sim::last_event(history::Kind::Dose, 4)->source == history::Source::Schedule);
    sim::run_until(at(20, 0, 30));
    CHECK(total(p) == b + 5000);
    // 5 ml for the 8 doses left: the next day takes 0.625 and 0.375 ml of them
    st = scheduler::status(p);
    CHECK(st.boost.remaining_ul == 5000 && st.next_boost_ul == 625 && st.boost.limited);
    next_day();
    sim::run_until(at(12, 0, 30));
    CHECK(total(p) == b + 5000 + 3000);
    CHECK(sim::last_event(history::Kind::Dose, 4)->source == history::Source::Boost);
    next_day();
    sim::run_until(at(20, 0, 30));
    CHECK(total(p) == b + 3 * 5000 && skips(p, e0) == 0);  // every scheduled dose ran
    const auto* e = sim::last_event(history::Kind::Boost, 4);  // 3 of the 6 ml had room
    CHECK(is_code(e, "finished") && e->target_ul == 6000 && e->done_ul == 3000);
    CHECK(!scheduler::status(p).boost.total_ul && !scheduler::status(p).boost.limited);

    // what is dosed by hand counts as well: the boost gives way, no scheduled dose does
    next_day();
    sim::run_until(at(7, 0));
    b = total(p);
    CHECK_STR(by_hand(p, 600), "started");
    sim::run_until(at(7, 30));
    CHECK(scheduler::boost_start(p, 4000, 0, 1) == nullptr);
    sim::run_until(at(20, 0, 30));
    CHECK(total(p) == b + 5000 && skips(p, e0) == 0);

    // rolling 24 h: the evening leaves the doses of the next morning their room
    eng.limit_mode = dose::LimitMode::Rolling24h;
    CHECK(dosing::set_engineering(eng) == nullptr);
    next_day();
    sim::run_until(at(18, 0));
    CHECK(scheduler::boost_start(p, 9000, 2) == nullptr);
    e0 = sim::events.size();
    b = total(p);
    for (int day = 0; day < 4; ++day) next_day(), sim::run_until(at(18, 0));
    CHECK(total(p) > b + 4 * 4000 && skips(p, e0) == 0);
    CHECK(is_code(sim::last_event(history::Kind::Boost, 4), "finished"));
    CHECK(dosing::set_engineering(eng_before) == nullptr);

    // a boost that starts while a dose waits counts it and is dosed with it
    CHECK(dosing::set_settings(p, before) == nullptr);
    CHECK(scheduler::set_schedule(p, plan({single(480, 1000)})) == nullptr);
    next_day();
    lock_3_4(60);
    sim::run_until(at(7, 50));
    CHECK_STR(by_hand(2, 1000), "started");
    sim::run_until(at(8, 20));
    CHECK(waits(p, "collision_lock"));
    b = total(p);
    CHECK(scheduler::boost_start(p, 500, 0, 1) == nullptr && scheduler::status(p).next_boost_ul == 500);
    sim::run_until(at(8, 50, 30));
    CHECK(total(p) == b + 1500);
    CHECK(sim::last_event(history::Kind::Boost, 4)->done_ul == 500);
    // and one that is ended or replaced meanwhile leaves nothing behind
    next_day();
    sim::run_until(at(7, 50));
    CHECK(scheduler::boost_start(p, 500, 0, 2) == nullptr);
    CHECK_STR(by_hand(2, 1000), "started");
    sim::run_until(at(8, 20));
    CHECK(waits(p, "collision_lock") && scheduler::boost_start(p, 800, 0, 2) == nullptr);
    CHECK(sim::last_event(history::Kind::Boost, 4)->done_ul == 0);
    set = dosing::settings(p);
    set.mode = dose::Mode::ManualOnly;
    CHECK(dosing::set_settings(p, set) == nullptr);  // the waiting dose does not run
    sim::run_until(at(8, 50, 30));
    CHECK(scheduler::status(p).boost.remaining_ul == 800 && scheduler::status(p).boost.slots_left == 1);
    scheduler::boost_stop(p);
    CHECK(dosing::set_settings(p, before) == nullptr);
    CHECK(scheduler::set_locks(sched::Locks{}) == nullptr);

    // one dose is at most 1 l: the share gives way, not the dose
    next_day();
    sim::run_until(at(7, 0));
    b = total(p);
    CHECK(scheduler::boost_start(p, 2000000, 0, 2) == nullptr && scheduler::status(p).next_boost_ul == 999000);
    sim::run_until(at(9, 0));
    CHECK(total(p) == b + 1000000 && !scheduler::status(p).boost.limited);  // it was not the daily limit
    scheduler::boost_stop(p);

    // doses that will not run any more keep nothing free: 08:10 comes due while the one of 08:00
    // waits until 08:50, and is skipped then
    set = before;
    set.daily_limit_ul = 4000;
    CHECK(dosing::set_settings(p, set) == nullptr);
    CHECK(scheduler::set_schedule(p, plan({single(480, 1000), single(490, 1000), single(720, 1000)})) == nullptr);
    next_day();
    lock_3_4(60);
    sim::run_until(at(7, 50));
    CHECK_STR(by_hand(2, 1000), "started");
    CHECK(scheduler::boost_start(p, 5000, 0, 1) == nullptr);
    b = total(p);
    sim::run_until(at(8, 50, 30));
    CHECK(total(p) == b + 1000 + 2000);
    // nor do the times of a plan saved meanwhile that have passed, although it would catch them up
    auto catch_up = plan({single(480, 1000), single(495, 1000), single(720, 1000)});
    catch_up.power_loss = sched::PowerLoss::CatchUpWindow;
    catch_up.catch_up_min = 60;
    next_day();
    sim::run_until(at(7, 50));
    CHECK_STR(by_hand(2, 1000), "started");
    CHECK(scheduler::boost_start(p, 5000, 0, 1) == nullptr);
    b = total(p);
    sim::run_until(at(8, 20));
    CHECK(waits(p, "collision_lock") && scheduler::set_schedule(p, catch_up) == nullptr && waits(p, "collision_lock"));
    sim::run_until(at(8, 50, 30));
    CHECK(total(p) == b + 1000 + 2000);
    sim::run_until(at(12, 0, 30));
    CHECK(total(p) == b + 4000);
    CHECK(dosing::set_settings(p, before) == nullptr);
    CHECK(scheduler::set_locks(sched::Locks{}) == nullptr);
    CHECK(scheduler::set_schedule(p, sched::PumpSchedule{}) == nullptr);
}

// A dose with a share of the boost that fails gives back what of the share was not pumped; one that is
// stopped by hand does not
static void test_boost_after_fault() {
    const int p = 3;
    auto& m = sim::motor[p];
    CHECK(scheduler::set_schedule(p, spread(480, 1200, 4, 4000)) == nullptr);  // 08, 12, 16, 20 h, 1 ml each
    // Until ul of the dose at h o'clock has come out
    const auto run_dose = [&](int h, uint32_t ul) {
        sim::run_until(at(h, 0) - 1);
        while (dosing::status(p).done_ul < ul && sim::utc() < at(h, 0, 10)) sim::run_for(0.02);
        CHECK(dosing::status(p).done_ul >= ul);
    };
    // The motor stops, with a fault or without 24 V; returns what came out
    const auto fail = [&](const char* fault) {
        m.fault = fault;
        m.running = false;
        sim::run_for(5);
        CHECK(!dosing::busy());
        return dosing::status(p).last_done_ul;
    };
    const auto left = [] { return scheduler::status(p).boost.remaining_ul; };
    next_day();
    sim::run_until(at(7, 0));
    CHECK(scheduler::boost_start(p, 4000, 2) == nullptr);  // 8 doses, 0.5 ml each
    // most of the plan's part came out, nothing of the share
    run_dose(8, 800);
    uint32_t done = fail("short_circuit");
    CHECK_STR(dosing::status(p).last_result, "fault");
    CHECK(done >= 800 && done < 1000 && left() == 4000);
    CHECK(scheduler::status(p).boost.slots_left == 7 && scheduler::status(p).next_boost_ul == 571);
    CHECK(store::run[p].boost.remaining_ul == 4000);  // saved
    // the plan's part and some of the share
    run_dose(12, 1300);
    done = fail("overtemperature");
    CHECK(done >= 1300 && done < 1571 && left() == 4000 - (done - 1000));
    // without 24 V
    uint32_t before = left();
    run_dose(16, 300);
    dosing::set_start_guard([]() -> const char* { return "supply_missing"; });
    sim::locked = true;
    CHECK(fail(nullptr) < 1000 && left() == before);
    CHECK_STR(dosing::status(p).last_result, "supply_missing");
    dosing::set_start_guard(nullptr);
    sim::locked = false;
    // stopped by hand: the share is gone
    const uint32_t share = scheduler::status(p).next_boost_ul;
    run_dose(20, 500);
    dosing::stop(p);
    sim::run_for(5);
    CHECK_STR(dosing::status(p).last_result, "aborted");
    CHECK(share == before / 5 && dosing::status(p).last_done_ul < 1000 && left() == before - share);
    // the rest goes to the doses of the next day
    before = left();
    const uint64_t b = total(p);
    next_day();
    sim::run_until(at(20, 0, 30));
    CHECK(total(p) == b + 4000 + before && !scheduler::status(p).boost.total_ul);

    // another boost was started while the dose ran: it gets nothing of the old one
    next_day();
    sim::run_until(at(7, 0));
    CHECK(scheduler::boost_start(p, 4000, 0, 2) == nullptr);
    run_dose(8, 500);
    CHECK(scheduler::boost_start(p, 900, 0, 3) == nullptr);
    fail("short_circuit");
    CHECK_STR(dosing::status(p).last_result, "fault");
    CHECK(left() == 900 && scheduler::status(p).boost.total_ul == 900);
    // the last dose of a boost: nothing is left that could make it up
    CHECK(scheduler::boost_start(p, 600, 0, 1) == nullptr);
    run_dose(12, 100);
    fail("short_circuit");
    CHECK(!scheduler::status(p).boost.total_ul);
    // nor does a dose without a share give anything back
    CHECK(scheduler::boost_start(p, 800, 0, 4) == nullptr);
    sim::run_until(at(16, 0, 30));
    CHECK(left() == 600);
    CHECK_STR(by_hand(p, 5000), "started");
    sim::run_for(1);
    CHECK(fail("short_circuit") < 5000 && left() == 600);
    scheduler::boost_stop(p);
    sim::run_for(1);
    CHECK(scheduler::set_schedule(p, sched::PumpSchedule{}) == nullptr);
}

// The time zone is changed. Further west the clock shows times again: a slot that had its turn does not
// come a second time. Further east it leaves hours out, whose slots do not run.
static void test_zone_change() {
    const int p = 3;
    const char* const cet = sim::tz;
    const char* const new_york = "EST5EDT,M3.2.0,M11.1.0";  // 6 h west of CET
    const auto plan4 = spread(480, 1200, 4, 4000);          // 08, 12, 16, 20 h, 1 ml each
    const auto next = [] { return scheduler::status(p).next_utc; };
    next_day();
    const int32_t day = g_day;
    sim::run_until(at(7, 0));
    CHECK(scheduler::set_schedule(p, plan4) == nullptr);
    uint64_t b = total(p);
    sim::run_until(at(10, 0));
    CHECK(scheduler::boost_start(p, 1000, 1) == nullptr);  // 12, 16, 20 h and 08 h tomorrow, 0.25 ml each
    sim::run_until(at(13, 0));
    CHECK(total(p) == b + 2250);
    size_t e0 = sim::events.size();
    set_zone(new_york);  // 07:00 there: 08 and 12 h come again
    CHECK(tz::to_local(g_zone, sim::utc()) % 86400 / 60 == 7 * 60 && scheduler::today() == day);
    CHECK(next() == at(16, 0));
    // the boost ends at 04:00 there: 16 and 20 h get the rest
    CHECK(scheduler::status(p).boost.slots_left == 2 && scheduler::status(p).next_boost_ul == 375);
    CHECK(store::run[p].boost.slots_left == 2);
    sim::run_until(at(15, 59));
    CHECK(total(p) == b + 2250);
    sim::run_until(at(21, 0));
    CHECK(total(p) == b + 5000 && skips(p, e0) == 0 && !scheduler::status(p).boost.total_ul);
    CHECK(next() == tz::to_utc(g_zone, int64_t(day + 1) * 86400 + 8 * 3600));
    // back again at 09:00, 15:00 in CET: 12 h is left out
    next_day();
    b = total(p);
    sim::run_until(at(9, 0));
    set_zone(cet);
    CHECK(next() == at(16, 0));
    sim::run_until(at(21, 0));
    CHECK(total(p) == b + 3000);

    // west and back within the hour: as if nothing had happened
    next_day();
    b = total(p);
    e0 = sim::events.size();
    sim::run_until(at(8, 10));
    set_zone(new_york);
    sim::run_for(600);
    CHECK(next() == at(12, 0));
    set_zone(cet);
    CHECK(next() == at(12, 0));
    sim::run_until(at(12, 5));
    CHECK(total(p) == b + 2000 && skips(p, e0) == 0);
    // the plan is saved with another amount before the change: still no dose twice, also over a restore,
    // which sets the plan first and the time zone after it
    CHECK(scheduler::set_schedule(p, spread(480, 1200, 4, 6000)) == nullptr);
    set_zone(new_york);
    CHECK(next() == at(16, 0) && scheduler::status(p).next_ul == 1500);
    CHECK(scheduler::set_schedule(p, spread(480, 1200, 4, 8000)) == nullptr);  // and after it
    CHECK(next() == at(16, 0) && scheduler::status(p).next_ul == 2000);
    CHECK(store::run[p].cursor.done == uint32_t(g_day) * 1440 + 720);  // known after a restart as well
    // a plan that is new on the pump starts at once: nothing of it had its turn
    CHECK(scheduler::set_schedule(p, sched::PumpSchedule{}) == nullptr);
    CHECK(scheduler::set_schedule(p, plan4) == nullptr);
    CHECK(next() == at(8, 0));
    set_zone(cet);

    // a slot waits for a lock time while the time zone changes: it runs once
    CHECK(scheduler::set_schedule(p, sched::PumpSchedule{}) == nullptr);
    CHECK(scheduler::set_schedule(p, plan4) == nullptr);
    lock_3_4(60);
    next_day();
    sim::run_until(at(11, 50));
    CHECK_STR(by_hand(2, 1000), "started");
    b = total(p);
    e0 = sim::events.size();
    sim::run_until(at(12, 10));
    CHECK(waits(p, "collision_lock") && total(p) == b);
    set_zone(new_york);
    CHECK(waits(p, "collision_lock"));
    sim::run_for(3600);
    CHECK(total(p) == b + 1000 && next() == at(16, 0));
    sim::run_until(at(16, 1));
    CHECK(total(p) == b + 2000 && skips(p, e0) == 0);
    set_zone(cet);
    // the same with a plan saved while it waits
    next_day();
    sim::run_until(at(11, 50));
    CHECK_STR(by_hand(2, 1000), "started");
    b = total(p);
    sim::run_until(at(12, 10));
    CHECK(scheduler::set_schedule(p, spread(480, 1200, 4, 6000)) == nullptr);
    CHECK(waits(p, "collision_lock"));
    set_zone(new_york);
    CHECK(next() == at(12, 0));  // the one that waits, not 08 h
    set_zone(cet);
    sim::run_until(at(13, 0));
    CHECK(total(p) == b + 1500);
    set_zone(new_york);
    CHECK(next() == at(16, 0));
    set_zone(cet);
    CHECK(scheduler::set_locks(sched::Locks{}) == nullptr);
    CHECK(scheduler::set_schedule(p, sched::PumpSchedule{}) == nullptr);
}

// Slots that come due while one waits are skipped at its end, in one entry with what it waited for.
// "missed" stays for a device that was off.
static void test_skipped_behind() {
    const auto last = [] { return sim::last_event(history::Kind::Skip, 4); };
    // every hour from 08:00 to 13:00, lock time until 12:50
    CHECK(scheduler::set_schedule(3, plan({single(480, 1000), single(540, 1000), single(600, 1000), single(660, 1000),
                                           single(720, 1000), single(780, 1000)})) == nullptr);
    next_day();
    lock_3_4(300);
    sim::run_until(at(7, 50));
    CHECK_STR(by_hand(2, 1000), "started");
    uint64_t b = total(3);
    sim::run_until(at(12, 50, 30));
    CHECK(total(3) == b + 1000 && last() && is_code(last(), "collision_lock"));
    CHECK(last()->value == 4 && last()->utc == uint32_t(at(12, 50, 1)));
    auto st = scheduler::status(3);
    CHECK(st.skipped == 4 && is(st.last_skip_reason, "collision_lock"));
    sim::run_until(at(13, 0, 30));
    CHECK(total(3) == b + 2000 && scheduler::status(3).skipped == 4);

    // an update when a lock time ends does not change the reason
    next_day();
    lock_3_4(150);
    sim::run_until(at(7, 50));
    CHECK_STR(by_hand(2, 1000), "started");
    sim::run_until(at(10, 19, 30));
    sim::locked = true;
    sim::run_until(at(10, 20, 30));
    sim::locked = false;
    sim::run_for(30);
    CHECK(last()->value == 2 && is_code(last(), "collision_lock") && last()->utc > at(10, 20));

    // an update alone, then a long dose of the pump itself
    CHECK(scheduler::set_schedule(3, plan({single(480, 1000), single(485, 1000)})) == nullptr);
    next_day();
    b = total(3);
    sim::run_until(at(7, 59));
    sim::locked = true;
    sim::run_until(at(8, 9));
    sim::locked = false;
    sim::run_for(30);
    CHECK(total(3) == b + 1000 && last()->value == 1 && is_code(last(), "locked"));
    next_day();
    sim::run_until(at(7, 59));
    CHECK_STR(by_hand(3, 800000, 2), "started");  // about 10 min at the high speed
    sim::run_until(at(8, 15));
    CHECK(total(3) == b + 802000 && last()->value == 1 && is_code(last(), "pump_busy"));

    // the device off for a day after that
    next_day();
    sim::set_utc(at(12, 0));
    sim::run_for(3);
    CHECK(last()->value == 2 && is_code(last(), "missed") && is(scheduler::status(3).last_skip_reason, "missed"));

    // the same after a wait while the clock ran 30 days ahead
    next_day();
    sim::run_until(at(7, 59));
    sim::utc_offset += 30 * 86400;
    sim::locked = true;
    sim::run_for(300);
    CHECK(scheduler::status(3).delayed && is(scheduler::status(3).delay_reason, "locked"));
    sim::locked = false;
    sim::utc_offset -= 30 * 86400;
    sim::run_for(3);
    CHECK(!scheduler::status(3).delayed && sim::utc() > at(8, 0));
    sim::set_utc(at(12, 0));  // off over the slot of 08:05
    sim::run_for(3);
    CHECK(last()->value == 1 && is_code(last(), "missed"));
    CHECK(scheduler::set_schedule(3, sched::PumpSchedule{}) == nullptr);
    CHECK(scheduler::set_locks(sched::Locks{}) == nullptr);
}

// A dose of the pump itself ends by itself as well: one that takes longer than max_delay_min does not
// cost the slot that comes due meanwhile. Filling the tube is no dose: there the limit counts.
static void test_long_dose() {
    const auto old = scheduler::config();
    auto c = old;
    c.max_delay_min = 2;
    CHECK(scheduler::set_config(c) == nullptr);
    CHECK(scheduler::set_schedule(3, plan({single(480, 1000)})) == nullptr);
    next_day();
    sim::run_until(at(7, 59));
    const uint64_t b = total(3);
    const size_t e0 = sim::events.size();
    CHECK_STR(by_hand(3, 150000, 0), "started");  // 5 to 6 min at the slow speed
    sim::run_until(at(8, 3));
    CHECK(waits(3, "pump_busy") && dosing::status(3).activity == dosing::Activity::Dosing);
    sim::run_until(at(8, 8));
    CHECK(total(3) == b + 151000 && skips(3, e0) == 0);
    const auto old_eng = dosing::engineering();
    auto eng = old_eng;
    eng.prime_max_s = 600;
    CHECK(dosing::set_engineering(eng) == nullptr);
    next_day();
    sim::run_until(at(7, 59));
    CHECK(dosing::prime_start(3) == nullptr);
    const auto fill_until = [](int64_t t) {
        while (sim::utc() < t && dosing::prime_beat(3) == nullptr) sim::run_for(0.2);
    };
    fill_until(at(8, 1, 59));
    CHECK(waits(3, "pump_busy"));
    fill_until(at(8, 2, 3));
    CHECK(!scheduler::status(3).delayed && skips(3, e0) == 1);
    CHECK_STR(scheduler::status(3).last_skip_reason, "delay_timeout");
    CHECK(dosing::prime_stop(3) == nullptr);
    sim::run_for(10);
    CHECK(total(3) == b + 151000);
    CHECK(dosing::set_engineering(old_eng) == nullptr);
    CHECK(scheduler::set_schedule(3, sched::PumpSchedule{}) == nullptr);
    CHECK(scheduler::set_config(old) == nullptr);
}

// Without a valid clock only a running dose of the other pump holds a dose: queued behind it, it
// starts when that one ends, not only once the clock is set
static void test_queue_without_clock() {
    lock_3_4(300);
    sim::run_for(301 * 60);
    sim::time_valid = false;
    const uint64_t b = total(3);
    CHECK_STR(by_hand(2, 1000), "started");
    CHECK_STR(by_hand(3, 500), "queued");
    CHECK(scheduler::status(3).queued);
    sim::run_for(20);
    CHECK(!scheduler::status(3).queued && total(3) == b + 500);
    sim::time_valid = true;
    CHECK(scheduler::set_locks(sched::Locks{}) == nullptr);
}

// A driver that does not answer, and doses that did not run: the alarm of a pump and what ends it
static void test_dose_alarm() {
    constexpr int p = 3;
    auto& m = sim::motor[p];
    const auto alarm = [] { return scheduler::status(p).dose_alarm; };
    // 1 ml every hour
    const auto hourly = [] {
        CHECK(scheduler::set_schedule(p, spread(0, 23 * 60, 24, 24000)) == nullptr);
        return scheduler::status(p).next_utc;
    };
    sim::run_for(31 * 60);
    scheduler::clear_skipped();
    int64_t due = hourly();
    CHECK(!alarm());

    // the driver is gone for a moment: the dose waits for it
    sim::run_until(due - 5);
    m.no_driver = true;
    uint64_t b = total(p);
    const int saves = sim::saves[p];
    sim::run_until(due + 20);
    auto st = scheduler::status(p);
    CHECK(st.delayed && !st.dose_alarm && st.next_utc == due && total(p) == b);
    CHECK_STR(st.delay_reason, "driver_unavailable");
    CHECK(sim::saves[p] == saves);
    m.no_driver = false;
    sim::run_until(due + 60);
    st = scheduler::status(p);
    CHECK(!st.delayed && total(p) == b + 1000 && st.skipped == 0 && !st.dose_alarm);

    // the same after an update: it has as long from then on
    due = st.next_utc;
    sim::run_until(due - 5);
    sim::locked = true;
    sim::run_until(due + 120);
    CHECK_STR(scheduler::status(p).delay_reason, "locked");
    sim::locked = false;
    m.no_driver = true;
    sim::run_for(20);
    CHECK_STR(scheduler::status(p).delay_reason, "driver_unavailable");
    m.no_driver = false;
    sim::run_for(20);
    st = scheduler::status(p);
    CHECK(!st.delayed && total(p) == b + 2000 && st.skipped == 0);

    // gone for longer: it is given up after 30 s, and the alarm stays until a dose runs
    due = st.next_utc;
    sim::run_until(due - 5);
    m.no_driver = true;
    sim::run_until(due + 30);
    CHECK(scheduler::status(p).delayed && !alarm());
    sim::run_until(due + 32);
    st = scheduler::status(p);
    CHECK(!st.delayed && st.skipped == 1 && st.last_skip_at == due + 31);
    CHECK_STR(st.last_skip_reason, "driver_unavailable");
    CHECK_STR(st.dose_alarm, "driver_unavailable");
    CHECK(is_code(sim::last_event(history::Kind::Skip, p + 1), "driver_unavailable"));
    m.no_driver = false;
    b = total(p);
    sim::run_until(st.next_utc - 5);
    CHECK_STR(alarm(), "driver_unavailable");
    sim::run_until(st.next_utc + 60);
    CHECK(!alarm() && total(p) == b + 1000);

    // it does not answer between two doses: the alarm does not wait for the next one
    m.silent_ms = 29000;
    sim::run_for(2);
    CHECK(!alarm());
    m.silent_ms = 30000;
    sim::run_for(2);
    CHECK_STR(alarm(), "driver_unavailable");
    m.silent_ms = 0;
    sim::run_for(2);
    CHECK_STR(alarm(), "driver_unavailable");  // a dose has to prove that it works
    // the automatic is switched off: no dose is due any more that could
    auto set = dosing::settings(p);
    set.mode = dose::Mode::ManualOnly;
    CHECK(dosing::set_settings(p, set) == nullptr);
    sim::run_for(2);
    CHECK(!alarm() && sim::alarm[p] == 0);
    // for a pump without a running plan it is one while its driver does not answer
    m.silent_ms = 30000;
    CHECK_STR(alarm(), "driver_unavailable");
    sim::run_for(2);
    CHECK_STR(alarm(), "driver_unavailable");
    CHECK(sim::alarm[p] == 0);
    m.silent_ms = 0;
    CHECK(!alarm());
    m.silent_ms = 30000;
    set.mode = dose::Mode::Disabled;
    CHECK(dosing::set_settings(p, set) == nullptr);
    CHECK(!alarm());
    m.silent_ms = 0;
    set.mode = dose::Mode::Auto;
    CHECK(dosing::set_settings(p, set) == nullptr);

    // a dose of the plan fails, the plan is deleted
    due = scheduler::status(p).next_utc;
    sim::run_until(due);
    CHECK(m.running);
    m.fault = "short_circuit";
    m.running = false;
    sim::run_for(5);
    CHECK_STR(alarm(), "fault");
    CHECK(scheduler::set_schedule(p, sched::PumpSchedule{}) == nullptr);
    sim::run_for(2);
    CHECK(!alarm());

    // a dose by hand that waited in vain counts like one of the plan
    due = hourly();
    sim::run_until(due - 1800);
    lock_3_4(5);
    CHECK_STR(by_hand(2, 1000), "started");
    CHECK_STR(by_hand(p, 500), "queued");
    sim::run_for(60);
    dosing::set_start_guard([]() -> const char* { return "supply_low"; });
    sim::run_for(6 * 60);
    CHECK(!scheduler::status(p).queued);
    CHECK_STR(alarm(), "supply_low");
    dosing::set_start_guard(nullptr);
    CHECK_STR(by_hand(p, 500), "started");  // and one that runs shows that it works
    sim::run_for(30);
    CHECK(!alarm());
    CHECK(scheduler::set_locks(sched::Locks{}) == nullptr);
    CHECK(scheduler::set_schedule(p, sched::PumpSchedule{}) == nullptr);
}

// The pump pauses at an empty container: the slot is skipped and its amount
// counts as since empty, like a dose from the empty container
static void test_pause_when_empty() {
    sim::run_for(31 * 60);
    const int p = 3;
    auto set = dosing::settings(p);
    set.on_empty = dose::OnEmpty::Pause;
    CHECK(dosing::set_settings(p, set) == nullptr);
    CHECK(dosing::set_container(p, 1500, 100000) == nullptr);
    const int64_t local_now = tz::to_local(g_zone, sim::utc());
    const uint16_t m0 = static_cast<uint16_t>((local_now % 86400 / 60 + 10) / 5 * 5 % 1440);
    CHECK(scheduler::set_schedule(p, plan({single(m0, 1000), single(uint16_t((m0 + 10) % 1440), 1000),
                                           single(uint16_t((m0 + 20) % 1440), 1000)})) == nullptr);
    const uint64_t b = total(p);
    sim::run_for(40 * 60);
    // 1.5 ml: the first dose, the second empties it (0.5 ml below 0), the third is skipped
    CHECK(total(p) == b + 2000);
    const auto d = dosing::status(p);
    CHECK(d.state.remaining_ul == -1500 && d.state.empty_doses == 2);
    const auto* sk = sim::last_event(history::Kind::Skip, p + 1);
    CHECK(sk && is_code(sk, "container_empty") && sk->target_ul == 1000);
    const auto* ds = sim::last_event(history::Kind::Dose, p + 1);
    CHECK(ds && (ds->value & history::kDoseFromEmpty));
    CHECK(std::strcmp(scheduler::status(p).last_skip_reason, "container_empty") == 0);
    CHECK(!scheduler::status(p).dose_alarm);  // the empty container is the alarm
    CHECK(scheduler::set_schedule(p, sched::PumpSchedule{}) == nullptr);
    set.on_empty = dose::OnEmpty::Continue;
    CHECK(dosing::set_settings(p, set) == nullptr);
    CHECK(dosing::set_container(p, -1, 0) == nullptr);
}

// The reason and time of the last skip come back from the history at the
// start: main() seeds both before scheduler::init()
static size_t g_seeded = 0;

static void seed_skips() {
    const auto add = [](int pump, const char* reason, int64_t utc) {
        history::Event e;
        e.kind = history::Kind::Skip;
        e.pump = static_cast<uint8_t>(pump);
        e.source = history::Source::Schedule;
        e.code = history::code_of(reason);
        e.utc = static_cast<uint32_t>(utc);
        sim::events.push_back(e);
    };
    add(3, "missed", local(11, 5, 22, 0));           // yesterday
    add(4, "container_empty", local(11, 5, 23, 0));  // pump 4: none today
    add(3, "daily_limit", local(11, 6, 6, 0));
    add(2, "missed", local(11, 6, 6, 30));           // pump 2: its count was cleared
    add(3, "container_empty", local(11, 6, 7, 0));   // pump 3: the newest of today
    add(3, "plan_changed", local(11, 6, 8, 0));      // no skipped dose: a new plan did without it
    add(3, "delay_timeout", local(11, 6, 9, 0));     // nor a dose by hand that waited too long
    sim::events.back().source = history::Source::Manual;
    g_seeded = sim::events.size();
    const int32_t today = sched::day_of(tz::to_local(g_zone, sim::utc()));
    const auto count = [today](int p, uint32_t n) {
        store::have_run[p] = true;
        store::run[p].skipped = n;
        store::run[p].skip_day = today;
    };
    count(1, 0);
    count(2, 2);
    count(3, 1);
}

static void test_last_skips() {
    auto st = scheduler::status(2);
    CHECK(st.skipped == 2 && st.last_skip_at == local(11, 6, 7, 0));
    CHECK_STR(st.last_skip_reason, "container_empty");
    // the skip of yesterday is not one of those counted today
    st = scheduler::status(3);
    CHECK(st.skipped == 1 && !st.last_skip_reason && st.last_skip_at == 0);
    // a count of 0 (cleared) brings nothing back
    CHECK(!scheduler::status(1).last_skip_reason && !scheduler::status(0).last_skip_reason);
    CHECK(sim::events.size() == g_seeded);  // taking them back records nothing
    scheduler::clear_skipped();
    sim::events.clear();
}

int main(int argc, char**) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    g_log_verbose = argc > 1;
    setenv("TZ", sim::tz, 1);
    tzset();
    CHECK(tz::parse(sim::tz, &g_zone));
    CHECK(dosing::init() == ESP_OK && sim::task);
    store::have_run[4] = true;  // see test_cursor_in_future
    store::run[4].cursor = sched::Cursor{sim::utc() + 3 * 86400, 0};
    seed_skips();
    seed_older_copy();
    CHECK(scheduler::init() == ESP_OK && sim::sched_task);
    std::printf("Scheduler: last skip from the history at the start\n");
    test_last_skips();
    std::printf("Scheduler: run state from an older copy\n");
    test_older_copy();
    std::printf("Scheduler: run state from the future\n");
    test_cursor_in_future();
    std::printf("Scheduler: basic run\n");
    test_basic();
    std::printf("Scheduler: conflicts on save\n");
    test_conflicts_on_save();
    std::printf("Scheduler: runtime guard\n");
    test_runtime_guard();
    std::printf("Scheduler: delay timeout\n");
    test_delay_timeout();
    std::printf("Scheduler: power loss\n");
    test_power_loss();
    std::printf("Scheduler: schedule change\n");
    test_schedule_change();
    std::printf("Scheduler: daily limit and mode\n");
    test_limit_and_mode();
    std::printf("Scheduler: boost and forecast\n");
    test_boost_and_forecast();
    std::printf("Scheduler: queue and clock jump\n");
    test_queue_and_clock_jump();
    std::printf("Scheduler: replace all\n");
    test_set_all();
    std::printf("Scheduler: backup checked before it is restored\n");
    test_backup_fits();
    std::printf("Scheduler: pump not fitted\n");
    test_not_fitted();
    std::printf("Scheduler: history events\n");
    test_events();
    std::printf("Scheduler: 24 V supply missing\n");
    test_supply();
    std::printf("Scheduler: update accepted\n");
    test_update_accepted();
    std::printf("Scheduler: queue, time zone and plan change errors\n");
    test_error_paths();
    std::printf("Scheduler: clock set back by days\n");
    test_clock_set_back();
    std::printf("Scheduler: next dose far ahead\n");
    test_next_far_ahead();
    std::printf("Scheduler: range of an interval plan\n");
    test_forecast_interval();
    std::printf("Scheduler: daily limit window\n");
    test_limit_window();
    std::printf("Scheduler: slot due behind a queued dose\n");
    test_queue_holds_slot();
    std::printf("Scheduler: lock time longer than the limit of a delay\n");
    test_long_lock();
    std::printf("Scheduler: slots due behind a waiting one\n");
    test_skipped_behind();
    std::printf("Scheduler: plan saved while a dose waits\n");
    test_plan_change_while_waiting();
    std::printf("Scheduler: boost beside the daily limit\n");
    test_boost_beside_limit();
    std::printf("Scheduler: boost after a dose that failed\n");
    test_boost_after_fault();
    std::printf("Scheduler: time zone changed\n");
    test_zone_change();
    std::printf("Scheduler: slot due during a long dose of the pump\n");
    test_long_dose();
    std::printf("Scheduler: queued dose without a valid clock\n");
    test_queue_without_clock();
    std::printf("Scheduler: alarm of a dose that did not run\n");
    test_dose_alarm();
    std::printf("Scheduler: pause at an empty container\n");
    test_pause_when_empty();
    std::printf("\n%d checks, %d failures\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
