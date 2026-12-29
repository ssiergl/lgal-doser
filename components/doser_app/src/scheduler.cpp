// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

#include "doser/scheduler.h"

#include <algorithm>
#include <cinttypes>
#include <cstring>

#include "doser/alarms.h"
#include "doser/history.h"
#include "doser/hwconfig.h"
#include "doser/schedule_store.h"
#include "esp_log.h"
#include "esp_task_wdt.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lgal/posix_tz.h"
#include "lgal/timesync.h"

namespace doser::scheduler {

namespace {
constexpr const char* TAG = "sched";
namespace tz = lgal::tz;
constexpr int kN = sched::kPumps;
constexpr int kTickMs = 1000;
// Every plan has a slot within this time if it has one at all ("every 30 days")
constexpr int64_t kLookAhead = int64_t(sched::kMaxInterval + 1) * 86400;

// What holds up a dose: the slot that is due, or the manual dose queued for the end of a lock time
struct Wait {
    const char* reason = nullptr;  // nullptr = nothing so far
    int64_t retry_at = 0;          // end of the lock time, INT64_MAX = the other pump is still running
    int64_t from = 0;              // max_delay_min counts from here
};

struct PumpRt {
    sched::PumpSchedule sch;
    sched::RunState run;
    bool run_loaded = false;
    bool run_older = false;  // it is a copy (EEPROM not readable): its last doses may be missing in it
    int64_t unsure = 0;      // so a slot up to here may have run: it is not caught up
    // slot that is due but could not start yet
    bool pending = false;
    sched::Due due{};
    int64_t pending_since = 0;
    int64_t plan_from = 0;  // a plan saved while it waits starts here, 0 = none: nothing between the two
    Wait wait;
    // what held up the last waiting slot, and until when: slots that came due meanwhile go by it
    const char* held_by = nullptr;
    int64_t held_until = 0;
    uint32_t share_ul = 0;  // boost share of the last dose that got one: settle_boost()
    // queued manual dose (lock policy "queue")
    bool queued = false;
    uint32_t q_ul = 0;
    dosing::Trigger q_trigger = dosing::Trigger::Manual;
    int q_tier = -1;
    int64_t q_since = 0;
    Wait q_wait;
    // last skip (RAM, at the start from the history: restore_last_skips)
    const char* last_skip_reason = nullptr;
    int64_t last_skip_at = 0;
};

SemaphoreHandle_t s_mx = nullptr;
PumpRt s_rt[kN];
sched::Config s_cfg;
sched::Locks s_locks;
tz::Zone s_zone;
char s_tz[64] = "";
bool s_ready = false;  // cursors initialized with a valid clock
// scratch for validation (protected by s_mx, too large for small stacks)
sched::PumpSchedule s_all[kN];

struct Guard {
    Guard() { xSemaphoreTake(s_mx, portMAX_DELAY); }
    ~Guard() { xSemaphoreGive(s_mx); }
};

bool valid_pump(int i) { return i >= 0 && i < kN && s_mx; }

bool is(const char* a, const char* b) { return a && std::strcmp(a, b) == 0; }

// Reasons to wait instead of skipping
bool is_wait(const char* e) { return is(e, "collision_lock") || is(e, "pump_busy") || is(e, "locked"); }

int32_t local_day(int64_t utc) { return sched::day_of(tz::to_local(s_zone, utc)); }

void save(int p) { schedule_store::save_run(p, s_rt[p].run); }

// The plan of a pump goes on after this one
sched::Cursor handled(const PumpRt& r) { return sched::handled_until(r.run.cursor, s_zone); }

// Boost window for the history: days, or the number of doses as negative value
int32_t boost_value(const sched::Boost& b) { return b.days ? b.days : -int32_t(b.doses); }

void note_boost(int p, const char* code, const sched::Boost& b, history::Source source) {
    history::note(history::Kind::Boost, p, source, code, b.total_ul, b.total_ul - b.remaining_ul, boost_value(b));
}

// A boost that ended by itself: all its slots used or its window over
void boost_ended(int p, const sched::Boost& before) {
    if (before.total_ul && !s_rt[p].run.boost.total_ul) note_boost(p, "finished", before, history::Source::Schedule);
}

void pass_boost(int p, int64_t slot_utc, int n) {
    const sched::Boost before = s_rt[p].run.boost;
    sched::boost_pass(s_rt[p].run.boost, slot_utc, n);
    boost_ended(p, before);
}

// What the slot d gets of the boost when it starts at `at`. The scheduled doses go first: of the daily
// limit it only takes what this one and those after it leave free (*cut: less than its even share).
uint32_t boost_part(int p, const sched::Due& d, int64_t at, bool* cut = nullptr) {
    const PumpRt& r = s_rt[p];
    const uint32_t share = std::min(sched::boost_share(r.run.boost, d.utc),
                                    dose::kMaxDoseUl - std::min(d.ul, dose::kMaxDoseUl));
    if (!share || !dosing::settings(p).daily_limit_ul) return share;
    sched::Cursor after = sched::cursor_of(d);
    if (r.pending && after.utc <= r.plan_from) after = sched::Cursor{r.plan_from, UINT32_MAX};
    after = sched::resume_point(r.sch, after, at);  // those before it came due meanwhile and will not run
    const int64_t midnight = tz::to_utc(s_zone, int64_t(local_day(at)) * 86400);
    const int64_t hour0 = dose::hour_start(dose::ledger_hour(at, midnight), midnight);
    dose::HourAmounts planned{};
    sched::planned_by_hour(r.sch, s_zone, s_cfg.grid_min, after, hour0, planned, dose::Ledger::kBuckets);
    planned[0] += d.ul;
    const uint32_t room = dosing::room_beside(p, at, planned);
    if (cut) *cut = room < share;
    return std::min(room, share);
}

// A dose with a share ended with a fault: what was not pumped is missing from the share first, as the
// plan goes before the boost, and goes back into it for the doses to come. A boost that was started
// meanwhile has given nothing yet, so it gets nothing back.
void settle_boost(int p) {
    PumpRt& r = s_rt[p];
    const uint32_t ul = std::min(dosing::take_undosed(p), r.share_ul);
    if (!ul) return;
    sched::boost_give_back(r.run.boost, ul);
    save(p);
    ESP_LOGI(TAG, "Pump %d: %" PRIu32 " ul of the boost not dosed, boost rest %" PRIu32 " ul", p + 1, ul,
             r.run.boost.remaining_ul);
}

// Counts n skipped slots for the local day of now; a new day starts the count again.
void count_skips(PumpRt& r, int n, int64_t now) {
    const int32_t day = local_day(now);
    if (r.run.skip_day != day) {
        r.run.skip_day = day;
        r.run.skipped = 0;
    }
    r.run.skipped += n;
}

void log_skip(int p, const char* reason, uint32_t ul, int count, int64_t now,
              history::Source source = history::Source::Schedule) {
    history::Event e;
    e.utc = static_cast<uint32_t>(now);
    e.kind = history::Kind::Skip;
    e.pump = static_cast<uint8_t>(p + 1);
    e.source = source;
    e.code = history::code_of(reason);
    e.target_ul = ul;
    e.value = count;
    history::record(e);
}

// Why a slot that was due at `utc` did not run in time: another one of the pump waited then, or the
// device was off ("missed")
const char* late_reason(const PumpRt& r, int64_t utc) {
    return r.held_by && utc <= r.held_until ? r.held_by : "missed";
}

// The slot d is done, started or skipped
void slot_done(int p, const sched::Due& d) {
    PumpRt& r = s_rt[p];
    r.run.cursor = sched::cursor_of(d);
    if (r.run.cursor.utc <= r.plan_from) r.run.cursor = sched::Cursor{r.plan_from, UINT32_MAX, r.run.cursor.done};
    r.plan_from = 0;
    pass_boost(p, d.utc, 1);
}

void skip(int p, const char* reason, const sched::Due& d, int64_t now) {
    PumpRt& r = s_rt[p];
    slot_done(p, d);
    count_skips(r, 1, now);
    r.last_skip_reason = reason;
    r.last_skip_at = now;
    save(p);
    dosing::set_dose_alarm(p, reason);
    log_skip(p, reason, d.ul, 1, now);
    ESP_LOGW(TAG, "Pump %d: slot %02u:%02u (%" PRIu32 " ul) skipped: %s", p + 1, d.minute / 60, d.minute % 60, d.ul,
             reason);
}

// New schedule or first valid clock: slots before now never existed
void start_from_now(PumpRt& r, int64_t now) {
    const sched::Cursor c{now, UINT32_MAX, r.run.cursor.done};
    if (r.run.cursor.utc < c.utc) r.run.cursor = c;
}

// First slot not processed yet: the pending one, otherwise from now on
sched::Cursor open_from(const PumpRt& r, int64_t now) {
    const sched::Cursor c = handled(r);
    const bool ahead = c.utc > now || (c.utc == now && c.tag == UINT32_MAX);
    return r.pending || ahead ? c : sched::Cursor{now, UINT32_MAX};
}

// Slots of the plan from `from` up to the end of `until`
int slots_until(const PumpRt& r, const sched::Cursor& from, int64_t until) {
    int n = sched::count_due(r.sch, s_zone, s_cfg.grid_min, from, until);
    if (r.plan_from)  // the slots of a plan saved while one waits only start then
        n -= sched::count_due(r.sch, s_zone, s_cfg.grid_min, sched::cursor_of(r.due), std::min(r.plan_from, until));
    return n;
}

bool has_slot(const PumpRt& r, const sched::Cursor& from) {
    sched::Due d;
    return sched::next_due(r.sch, s_zone, s_cfg.grid_min, from, from.utc + kLookAhead, &d);
}

// Boost window after a schedule change or a cursor reset: the slots still to
// come; a window in doses keeps its count while the plan has slots at all
void recount_boost(PumpRt& r) {
    sched::Boost& b = r.run.boost;
    if (!b.remaining_ul) return;
    const sched::Boost before = b;
    sched::boost_recount(b, b.days ? slots_until(r, handled(r), sched::boost_end(b)) : has_slot(r, handled(r)));
    boost_ended(static_cast<int>(&r - s_rt), before);
}

// Takes over a time zone that was changed: a running boost gets other doses with it
void refresh_zone() {
    const char* tz = lgal::timesync::timezone();
    if (!tz || !*tz || std::strncmp(tz, s_tz, sizeof(s_tz)) == 0) return;
    std::strncpy(s_tz, tz, sizeof(s_tz) - 1);
    if (!tz::parse(tz, &s_zone)) {
        s_zone = tz::Zone{};
        ESP_LOGW(TAG, "Time zone '%s' not understood, schedules run on UTC", tz);
    }
    for (int p = 0; p < kN && s_ready; ++p) {
        if (!s_rt[p].run.boost.remaining_ul) continue;
        recount_boost(s_rt[p]);
        save(p);
    }
}

// Time of the last of the next `count` slots from `c` (0 = none found)
int64_t last_of_next(const PumpRt& r, sched::Cursor c, int count) {
    sched::Due d;
    int64_t at = 0;
    for (int i = 0; i < count; ++i) {
        if (!sched::next_due(r.sch, s_zone, s_cfg.grid_min, c, c.utc + kLookAhead, &d)) break;
        at = d.utc;
        c = sched::cursor_of(d);
    }
    return at;
}

// End of the boost window: for a window in doses the time of its last slot
// still open (0 = none found)
int64_t boost_until(const PumpRt& r, int64_t now) {
    const sched::Boost& b = r.run.boost;
    if (b.days) return sched::boost_end(b);
    return last_of_next(r, open_from(r, now), b.slots_left);
}

// Boost of today's plan: the even share for each slot of today inside the
// boost window (those already dosed got about the same)
uint32_t boost_today(const PumpRt& r, int32_t day, int64_t until) {
    const sched::Boost& b = r.run.boost;
    const uint32_t share = sched::boost_share(b);
    if (!share || until <= 0) return 0;
    static sched::Slot sl[sched::kMaxSlotsPerDay];  // with s_mx held
    const int n = sched::day_slots(r.sch, day, s_cfg.grid_min, sl, sched::kMaxSlotsPerDay);
    const int64_t from = tz::to_local(s_zone, b.start_utc), to = tz::to_local(s_zone, until);
    uint32_t k = 0;
    for (int i = 0; i < n; ++i) {
        const int64_t at = int64_t(day) * 86400 + sl[i].minute * 60;
        if (at > from && at <= to) ++k;
    }
    return share * k;
}

// The waiting slot will not start
void drop_pending(PumpRt& r) {
    r.pending = false;
    r.plan_from = 0;
    r.wait = Wait{};
}

// Cursor more than a day ahead: written while the clock was days ahead, or the
// clock was set back by days since. Its slots would only come again once the
// clock gets there, so the plan starts again from now and a slot waiting to
// start is dropped. Up to a day ahead stays: after the clock is set back by
// hours, the slots in between do not run twice.
bool restart_if_ahead(int p, int64_t now) {
    PumpRt& r = s_rt[p];
    if (r.run.cursor.utc <= now + 86400) return false;
    ESP_LOGW(TAG, "Pump %d: schedule cursor in the future, restarting from now", p + 1);
    if (r.pending) drop_pending(r);
    r.held_by = nullptr;  // held_until is ahead as well
    r.run.cursor = sched::Cursor{now, UINT32_MAX};
    recount_boost(r);
    return true;
}

void init_cursors(int64_t now) {
    for (int p = 0; p < kN; ++p) {
        PumpRt& r = s_rt[p];
        if (!r.run_loaded || r.run.cursor.utc == 0) start_from_now(r, now);
        else restart_if_ahead(p, now);
        if (r.run_older) r.unsure = now;
        save(p);
    }
    s_ready = true;
}

// A dose could not start (e): does it go on waiting? A lock time and a dose of the pump itself end by
// themselves, so it waits for them however long they take, and max_delay_min only counts from their
// end. The 24 V supply matters once the lock time is over: a dip before that does not cost the dose.
// A driver that answers again is set up again within a second or two, so that takes only a moment.
bool wait_on(int p, Wait& w, const char* e, int64_t retry, int64_t now) {
    if (w.retry_at > now && w.retry_at != INT64_MAX && (is(e, "supply_low") || is(e, "supply_missing"))) return true;
    const bool driver = is(e, alarms::kDriverUnavailable);
    if (!driver && !is_wait(e)) return false;
    const bool lock = is(e, "collision_lock");
    if (lock || dosing::status(p).activity == dosing::Activity::Dosing || (driver && !is(w.reason, e))) w.from = now;
    w.reason = e;
    w.retry_at = lock ? retry : 0;
    return now - w.from <= (driver ? alarms::kDriverSilentS : int64_t(s_cfg.max_delay_min) * 60);
}

void try_start(int p, int64_t now) {
    PumpRt& r = s_rt[p];
    int64_t retry = 0;
    bool cut = false;
    const uint32_t extra = boost_part(p, r.due, now, &cut);
    const auto trigger = extra ? dosing::Trigger::Boost : dosing::Trigger::Schedule;
    const char* e = dosing::dose(p, r.due.ul + extra, trigger, -1, &retry);
    if (!e) {
        if (extra) r.share_ul = extra;
        sched::boost_give(r.run.boost, extra);
        if (cut) {
            if (!r.run.boost.limited) ESP_LOGW(TAG, "Pump %d: boost cut by the daily limit", p + 1);
            r.run.boost.limited = 1;
        }
        slot_done(p, r.due);
        r.pending = false;
        r.wait = Wait{};
        save(p);
        if (now - r.pending_since > 1)
            ESP_LOGI(TAG, "Pump %d: delayed slot started after %" PRId64 " s", p + 1, now - r.pending_since);
        return;
    }
    const char* before = r.wait.reason;
    const bool waits = wait_on(p, r.wait, e, retry, now);
    if (r.wait.reason) {
        // an update or a dose at the end of a lock time: the lock time was the reason
        if (!is(r.held_by, "collision_lock")) r.held_by = r.wait.reason;
        r.held_until = now;
    }
    if (waits) {
        if (!is(before, r.wait.reason)) ESP_LOGI(TAG, "Pump %d: slot delayed (%s)", p + 1, r.wait.reason);
        return;
    }
    r.pending = false;
    r.wait = Wait{};
    if (is(e, "pump_manual_only") || is(e, "pump_disabled")) {
        // deliberate mode, not a fault: no statistics, no warning
        slot_done(p, r.due);
        save(p);
        return;
    }
    // paused at an empty container: the aquarium misses the planned amount
    if (is(e, "container_empty")) dosing::count_missed(p, r.due.ul);
    skip(p, is_wait(e) ? "delay_timeout" : e, r.due, now);
}

// The queued manual dose is tried every second, before a slot that waits as well. While it waits the
// plan goes on: a slot that comes due waits behind it instead of counting as missed afterwards.
// Returns true when it has started or was given up; the plan goes on a second later then.
bool run_queue(int p, int64_t now) {
    PumpRt& r = s_rt[p];
    if (!r.queued) return false;
    int64_t retry = 0;
    const char* e = dosing::dose(p, r.q_ul, r.q_trigger, r.q_tier, &retry);
    if (e && wait_on(p, r.q_wait, e, retry, now)) return false;
    r.queued = false;
    if (!e) {
        ESP_LOGI(TAG, "Pump %d: queued dose started", p + 1);
        return true;
    }
    // whoever wanted it was told "queued": the history has to say that it did not run
    const char* why = is_wait(e) ? "delay_timeout" : e;
    log_skip(p, why, r.q_ul, 1, now, dosing::source_of(r.q_trigger));
    dosing::set_dose_alarm(p, why);
    ESP_LOGW(TAG, "Pump %d: queued dose of %" PRIu32 " ul dropped: %s", p + 1, r.q_ul, why);
    return true;
}

void process(int p, int64_t now) {
    PumpRt& r = s_rt[p];
    if (restart_if_ahead(p, now)) save(p);  // the clock was set back by days while running
    if (r.pending) {
        try_start(p, now);
        return;
    }
    // After a long outage everything older than the policy window is skipped at once
    // (counted day by day, so months cost little). The cursor only moves to the
    // last skipped slot: without slots to skip nothing changes and nothing is
    // written (the window moves every second).
    const sched::Cursor from = handled(r);
    const sched::Cursor rp = sched::resume_point(r.sch, from, now);
    sched::Due d;
    if (rp.utc != from.utc || rp.tag != from.tag) {
        const int n = sched::count_due(r.sch, s_zone, s_cfg.grid_min, from, rp.utc, &d);
        if (n) {
            r.run.cursor = sched::cursor_of(d);
            pass_boost(p, d.utc, n);
            count_skips(r, n, now);
            r.last_skip_reason = late_reason(r, d.utc);
            r.last_skip_at = now;
            save(p);
            dosing::set_dose_alarm(p, r.last_skip_reason);
            log_skip(p, r.last_skip_reason, 0, n, now);
            ESP_LOGW(TAG, "Pump %d: %d late slots skipped: %s", p + 1, n, r.last_skip_reason);
        }
    }
    if (!sched::next_due(r.sch, s_zone, s_cfg.grid_min, handled(r), now, &d)) return;
    if (d.utc <= r.unsure || sched::on_due(r.sch, d, now) == sched::Action::SkipMissed) {
        skip(p, late_reason(r, d.utc), d, now);
        return;
    }
    r.due = d;
    r.pending = true;
    r.pending_since = now;
    r.wait = Wait{nullptr, 0, now};
    r.held_by = nullptr;
    try_start(p, now);
}

// The dose alarm belongs to a plan that runs: without one no dose is due that could end it. A driver
// that does not answer raises it before a dose has to fail.
void watch_alarm(int p) {
    if (s_rt[p].sch.kind == sched::Kind::None || dosing::settings(p).mode != dose::Mode::Auto)
        dosing::clear_dose_alarm(p);
    else if (dosing::driver_silent(p))
        dosing::set_dose_alarm(p, alarms::kDriverUnavailable);
}

void tick() {
    const auto ts = lgal::timesync::status();
    Guard g;
    if (ts.valid) {
        refresh_zone();
        if (!s_ready) init_cursors(ts.utc);
    }
    for (int p = 0; p < kN; ++p) {
        if (!hwconfig::fitted(p)) continue;
        settle_boost(p);
        // without a valid clock too: only a running dose of the other pump holds it then
        const bool done = run_queue(p, ts.utc);
        if (ts.valid && !done) process(p, ts.utc);
        watch_alarm(p);
    }
}

void task(void*) {
    esp_task_wdt_add(nullptr);
    while (true) {
        esp_task_wdt_reset();
        tick();
        vTaskDelay(pdMS_TO_TICKS(kTickMs));
    }
}

// Validation of all schedules with one of them or the locks replaced.
// Expects s_all to be filled; call with s_mx held.
const char* check_all(const sched::Locks& locks, const sched::Config& cfg, const sched::Context& base,
                      SaveResult* out) {
    sched::Context ctx = base;
    ctx.grid_min = cfg.grid_min;
    SaveResult local;
    SaveResult& res = out ? *out : local;
    res.grid_min = cfg.grid_min;
    res.validation = sched::validate(s_all, locks, ctx, res.conflicts, kMaxConflicts);
    return res.validation.error;
}

// Takes over a saved schedule (with s_mx): its slots count from now on. One that waits to start stays
// if the new plan has it as well, with the amount it gives; otherwise nothing but the history tells
// that this dose did not run.
void adopt(int pump, const sched::PumpSchedule& s, const lgal::timesync::Status& ts) {
    PumpRt& rt = s_rt[pump];
    rt.sch = s;
    if (s.kind == sched::Kind::None) rt.run.cursor.done = 0;  // no plan, no last slot
    if (rt.pending) {
        sched::Due d;
        const sched::Cursor before{rt.due.utc, rt.due.tag - 1, rt.run.cursor.done};
        if (sched::next_due(s, s_zone, s_cfg.grid_min, before, rt.due.utc, &d) && d.tag == rt.due.tag) {
            rt.due = d;
            rt.run.cursor = before;
            rt.plan_from = ts.utc;
        } else {
            drop_pending(rt);
            log_skip(pump, history::kPlanChanged, rt.due.ul, 1, ts.utc);
        }
    }
    if (ts.valid) {
        if (!rt.pending) start_from_now(rt, ts.utc);
        recount_boost(rt);
        save(pump);
    }
    ESP_LOGI(TAG, "Pump %d: schedule saved (%s)", pump + 1, sched::kind_str(s.kind));
}

// Context from the dosing engine (call without s_mx: takes the dosing mutex)
sched::Context make_context() {
    sched::Context ctx;
    for (int q = 0; q < kN; ++q) {
        ctx.run[q] = dosing::run_params(q);
        ctx.daily_limit_ul[q] = dosing::settings(q).daily_limit_ul;
    }
    ctx.min_dose_ul = dosing::engineering().min_dose_ul;
    return ctx;
}

// The reason and time of the last skip are kept in RAM only, the count of its
// day in the run state. At the start they come back from the history: the
// newest skip of each pump on the day of its count. A count of 0 brings nothing
// back: deleting the history clears the count as well.
constexpr int32_t kNoDay = INT32_MIN;

struct LastSkips {
    int32_t day[kN];
    history::Event skip[kN];
    bool done[kN] = {};
    int missing = 0;
};

bool take_last_skip(const history::Event& e, void* ctx) {
    auto& l = *static_cast<LastSkips*>(ctx);
    const int p = e.pump - 1;
    if (p < 0 || p >= kN || l.day[p] == kNoDay || l.done[p] || !history::counted_skip(e)) return true;
    const int32_t day = local_day(e.utc);
    if (day > l.day[p]) return true;  // after the day of the count (time zone changed): not counted there
    if (day == l.day[p]) l.skip[p] = e;
    l.done[p] = true;  // an older day: the skips of the count are not in the history
    return --l.missing > 0;
}

// Returns the number of pumps whose last skip is known again
int restore_last_skips() {
    LastSkips l;
    int32_t first = INT32_MAX;
    for (int p = 0; p < kN; ++p) {
        const sched::RunState& run = s_rt[p].run;
        // day 0: a record from before the day of the count
        l.day[p] = run.skipped && run.skip_day > 0 ? run.skip_day : kNoDay;
        if (l.day[p] == kNoDay) continue;
        ++l.missing;
        first = std::min(first, l.day[p]);
    }
    if (!l.missing) return 0;
    history::Filter f;
    f.kinds = 1u << static_cast<uint8_t>(history::Kind::Skip);
    // a day earlier: local midnight lies within a day of the UTC one
    f.from = static_cast<uint32_t>(std::max<int64_t>(0, (int64_t(first) - 1) * 86400));
    history::query(f, take_last_skip, &l);
    int n = 0;
    for (int p = 0; p < kN; ++p) {
        const history::Event& e = l.skip[p];
        // code 0 ("other"): a reason the history has no name for
        if (!e.utc || e.code == 0) continue;
        s_rt[p].last_skip_reason = history::code_str(e.code);
        s_rt[p].last_skip_at = e.utc;
        ++n;
    }
    return n;
}
}  // namespace

// ---------------------------------------------------------------------------
esp_err_t init() {
    if (s_mx) return ESP_OK;
    s_mx = xSemaphoreCreateMutex();
    if (!s_mx) return ESP_ERR_NO_MEM;
    schedule_store::load_config(&s_cfg);
    schedule_store::load_locks(&s_locks);
    int plans = 0;
    for (int p = 0; p < kN; ++p) {
        schedule_store::load_schedule(p, &s_rt[p].sch);
        s_rt[p].run_loaded = schedule_store::load_run(p, &s_rt[p].run, &s_rt[p].run_older);
        if (s_rt[p].sch.kind != sched::Kind::None) ++plans;
    }
    dosing::set_locks(s_locks);
    refresh_zone();
    // the history is mounted before (main.cpp); the task starts below, so no lock
    if (const int n = restore_last_skips()) ESP_LOGI(TAG, "Last skip of %d pumps from the history", n);
    ESP_LOGI(TAG, "Ready: %d plans, %u lock rules, grid %u min", plans, s_locks.count, s_cfg.grid_min);
    if (xTaskCreate(task, kTask, 6144, nullptr, 5, nullptr) != pdPASS) return ESP_ERR_NO_MEM;
    return ESP_OK;
}

bool copy_state() {
    if (!s_mx) return false;
    Guard g;
    bool behind = false;
    for (int p = 0; p < kN; ++p) behind |= schedule_store::copy_run(p);
    return behind;
}

const char* set_schedule(int pump, const sched::PumpSchedule& s, SaveResult* r, history::Source source) {
    if (!valid_pump(pump)) return "invalid_param";
    sched::Context ctx = make_context();
    const auto ts = lgal::timesync::status();
    Guard g;
    ctx.today = ts.valid ? local_day(ts.utc) : 0;
    for (int q = 0; q < kN; ++q) s_all[q] = s_rt[q].sch;
    s_all[pump] = s;
    if (const char* e = check_all(s_locks, s_cfg, ctx, r)) return e;
    // saved again unchanged (the editor, an automation): no flash write, no history entry
    if (sched::same(s_rt[pump].sch, s)) return nullptr;
    if (schedule_store::save_schedule(pump, s) != ESP_OK) return "storage_error";
    adopt(pump, s, ts);
    if (source != history::Source::None) {
        if (s.kind == sched::Kind::None) {
            history::note(history::Kind::Schedule, pump, source, "cleared");
        } else {
            const int n = s.kind == sched::Kind::Spread ? s.count : s.time_count;
            uint32_t ul = s.amount_ul;
            if (s.kind == sched::Kind::Times) {
                ul = 0;
                for (int i = 0; i < s.time_count; ++i) ul += s.times[i].ul;
            }
            history::note(history::Kind::Schedule, pump, source, "set", ul, 0, n);
        }
    }
    return nullptr;
}

sched::PumpSchedule schedule(int pump) {
    if (!valid_pump(pump)) return {};
    Guard g;
    return s_rt[pump].sch;
}

const char* set_locks(const sched::Locks& l, SaveResult* r, history::Source source) {
    if (!s_mx) return "invalid_param";
    if (l.manual > sched::ManualDuringLock::Ask) return "invalid_param";
    sched::Context ctx = make_context();
    const auto ts = lgal::timesync::status();
    Guard g;
    ctx.today = ts.valid ? local_day(ts.utc) : 0;
    for (int q = 0; q < kN; ++q) s_all[q] = s_rt[q].sch;
    if (const char* e = check_all(l, s_cfg, ctx, r)) return e;
    if (schedule_store::save_locks(l) != ESP_OK) return "storage_error";
    s_locks = l;
    dosing::set_locks(l);
    ESP_LOGI(TAG, "Lock rules saved (%u), manual doses during a lock: %s", l.count,
             sched::manual_during_lock_str(l.manual));
    if (source != history::Source::None) history::note(history::Kind::Locks, -1, source, "set", 0, 0, l.count);
    return nullptr;
}

sched::Locks locks() {
    if (!s_mx) return {};
    Guard g;
    return s_locks;
}

const char* set_all(const sched::PumpSchedule (&all)[kN], const sched::Locks& l, const sched::Config& c,
                    SaveResult* r) {
    if (!s_mx) return "invalid_param";
    if (l.manual > sched::ManualDuringLock::Ask || sched::validate(c)) return "invalid_param";
    sched::Context ctx = make_context();
    const auto ts = lgal::timesync::status();
    Guard g;
    ctx.today = ts.valid ? local_day(ts.utc) : 0;
    for (int q = 0; q < kN; ++q) s_all[q] = all[q];
    if (const char* e = check_all(l, c, ctx, r)) return e;
    bool saved = true;
    for (int q = 0; q < kN && saved; ++q) saved = schedule_store::save_schedule(q, all[q]) == ESP_OK;
    if (!saved || schedule_store::save_locks(l) != ESP_OK || schedule_store::save_config(c) != ESP_OK) {
        // the old ones stay in effect: the next start must not find a mixture (NVS skips equal values)
        for (int q = 0; q < kN; ++q) schedule_store::save_schedule(q, s_rt[q].sch);
        schedule_store::save_locks(s_locks);
        schedule_store::save_config(s_cfg);
        return "storage_error";
    }
    s_cfg = c;
    for (int q = 0; q < kN; ++q) adopt(q, all[q], ts);
    s_locks = l;
    dosing::set_locks(l);
    ESP_LOGI(TAG, "All schedules and %u lock rules replaced", l.count);
    return nullptr;
}

const char* set_config(const sched::Config& c, SaveResult* r) {
    if (!s_mx) return "invalid_param";
    if (sched::validate(c)) return "invalid_param";
    sched::Context ctx = make_context();
    const auto ts = lgal::timesync::status();
    Guard g;
    ctx.today = ts.valid ? local_day(ts.utc) : 0;
    // existing plans must still fit the new grid
    for (int q = 0; q < kN; ++q) s_all[q] = s_rt[q].sch;
    if (const char* e = check_all(s_locks, c, ctx, r)) return e;
    if (schedule_store::save_config(c) != ESP_OK) return "storage_error";
    s_cfg = c;
    return nullptr;
}

sched::Config config() {
    if (!s_mx) return {};
    Guard g;
    return s_cfg;
}

bool min_dose_fits(uint32_t min_dose_ul, SaveResult* r) {
    if (!s_mx) return true;
    Guard g;
    r->grid_min = s_cfg.grid_min;
    sched::Validation& v = r->validation;
    sched::Slot slots[sched::kMaxSlotsPerDay];
    for (v.pump = 0; v.pump < kN; ++v.pump)
        if (sched::expand(s_rt[v.pump].sch, s_cfg.grid_min, min_dose_ul, slots, sched::kMaxSlotsPerDay, &v.error,
                          &v.entry) < 0 && is(v.error, "dose_too_small"))
            return false;
    *r = SaveResult{};
    return true;
}

const char* boost_start(int pump, uint32_t total_ul, uint16_t days, uint16_t doses, history::Source source) {
    if (!valid_pump(pump) || (days > 0) == (doses > 0) || days > sched::kMaxInterval || doses > sched::kMaxBoostDoses)
        return "invalid_param";
    const auto eng = dosing::engineering();
    if (total_ul < eng.min_dose_ul || total_ul > 10 * dose::kMaxDoseUl) return "invalid_param";
    const auto ts = lgal::timesync::status();
    if (!ts.valid) return "time_invalid";
    Guard g;
    PumpRt& r = s_rt[pump];
    refresh_zone();
    // manual-only and disabled pumps never run the plan
    const bool aut = hwconfig::fitted(pump) && dosing::settings(pump).mode == dose::Mode::Auto;
    const sched::Cursor from = open_from(r, ts.utc);
    const int n = !aut ? 0 : days ? slots_until(r, from, ts.utc + int64_t(days) * 86400) : has_slot(r, from) ? doses : 0;
    if (n <= 0) return "no_slots";
    if (r.run.boost.total_ul) note_boost(pump, "cancelled", r.run.boost, source);  // replaced
    sched::boost_start(r.run.boost, total_ul, days, ts.utc, n);
    save(pump);
    note_boost(pump, "started", r.run.boost, source);
    if (days) ESP_LOGI(TAG, "Pump %d: boost %" PRIu32 " ul over %u days", pump + 1, total_ul, days);
    else ESP_LOGI(TAG, "Pump %d: boost %" PRIu32 " ul over %u doses", pump + 1, total_ul, doses);
    return nullptr;
}

const char* boost_preview(int pump, uint16_t days, uint16_t doses, BoostPreview* out) {
    *out = BoostPreview{};
    if (!valid_pump(pump) || (days > 0) == (doses > 0) || days > sched::kMaxInterval || doses > sched::kMaxBoostDoses)
        return "invalid_param";
    const auto ts = lgal::timesync::status();
    if (!ts.valid) return "time_invalid";
    // manual-only and disabled pumps never run the plan: no doses, as boost_start counts them
    if (!hwconfig::fitted(pump) || dosing::settings(pump).mode != dose::Mode::Auto) return nullptr;
    Guard g;
    const PumpRt& r = s_rt[pump];
    refresh_zone();
    const sched::Cursor from = open_from(r, ts.utc);
    if (days) {
        const int64_t until = ts.utc + int64_t(days) * 86400;
        out->doses = slots_until(r, from, until);
        if (out->doses > 0) out->end_utc = until;
    } else {
        out->end_utc = last_of_next(r, from, doses);
        if (out->end_utc) out->doses = doses;
    }
    return nullptr;
}

void boost_stop(int pump, history::Source source) {
    if (!valid_pump(pump)) return;
    Guard g;
    sched::Boost& b = s_rt[pump].run.boost;
    if (b.total_ul) note_boost(pump, "cancelled", b, source);
    b = sched::Boost{};
    save(pump);
}

const char* manual_dose(int pump, uint32_t ul, dosing::Trigger trigger, int tier, int64_t* retry_at, bool* queued,
                        LockChoice choice, int* lock_pump) {
    if (queued) *queued = false;
    if (!valid_pump(pump)) return "invalid_param";
    if (choice != LockChoice::Policy && locks().manual != sched::ManualDuringLock::Ask) return "invalid_param";
    int64_t retry = 0;
    const char* e = dosing::dose(pump, ul, trigger, tier, &retry, lock_pump, choice == LockChoice::Override);
    if (!is(e, "collision_lock")) return e;
    if (retry_at) *retry_at = retry;
    Guard g;
    const bool queue = choice == LockChoice::Queue ||
                       (choice == LockChoice::Policy && s_locks.manual == sched::ManualDuringLock::Queue);
    if (!queue) return e;
    PumpRt& r = s_rt[pump];
    if (r.queued) return "queue_full";
    r.queued = true;
    r.q_ul = ul;
    r.q_trigger = trigger;
    r.q_tier = tier;
    r.q_since = lgal::timesync::status().utc;
    r.q_wait = Wait{e, retry, r.q_since};
    if (queued) *queued = true;
    ESP_LOGI(TAG, "Pump %d: dose of %" PRIu32 " ul queued until the lock time ends", pump + 1, ul);
    return nullptr;
}

void cancel_queued(int pump) {
    if (!valid_pump(pump)) return;
    Guard g;
    s_rt[pump].queued = false;
}

int32_t today() {
    const auto ts = lgal::timesync::status();
    if (!ts.valid || !s_mx) return -1;
    Guard g;
    refresh_zone();
    return local_day(ts.utc);
}

int64_t to_local(int64_t utc) {
    if (!s_mx) return utc;
    Guard g;
    refresh_zone();
    return tz::to_local(s_zone, utc);
}

int64_t to_utc(int64_t local) {
    if (!s_mx) return local;
    Guard g;
    refresh_zone();
    return tz::to_utc(s_zone, local);
}

void clear_skipped() {
    if (!s_mx) return;
    Guard g;
    for (int p = 0; p < kN; ++p) {
        PumpRt& r = s_rt[p];
        if (!r.run.skipped && !r.last_skip_at) continue;
        r.run.skipped = 0;
        r.last_skip_reason = nullptr;
        r.last_skip_at = 0;
        save(p);
    }
}

Status status(int pump) {
    Status s{};
    if (!valid_pump(pump)) return s;
    const auto set = dosing::settings(pump);
    // a pump that is not fitted never runs the plan, like a disabled one
    const bool aut = hwconfig::fitted(pump) && set.mode == dose::Mode::Auto;
    const auto ds = dosing::status(pump);
    const int32_t remaining_ul = ds.state.remaining_ul;
    const auto ts = lgal::timesync::status();
    Guard g;
    refresh_zone();
    const PumpRt& r = s_rt[pump];
    s.clock_valid = ts.valid;
    s.delayed = r.pending && r.wait.reason;
    s.delayed_since = r.pending ? r.pending_since : 0;
    s.retry_at = r.wait.retry_at;
    s.delay_reason = r.wait.reason;
    s.queued = r.queued;
    s.queued_ul = r.q_ul;
    s.queued_since = r.q_since;
    s.last_skip_reason = r.last_skip_reason;
    s.last_skip_at = r.last_skip_at;
    s.last_dose_at = ds.last_dose_at;
    s.dose_alarm = ds.dose_alarm;
    if (!s.dose_alarm && set.mode != dose::Mode::Disabled && dosing::driver_silent(pump))
        s.dose_alarm = alarms::kDriverUnavailable;
    s.boost = r.run.boost;
    s.has_plan = r.sch.kind != sched::Kind::None;
    s.every_day = s.has_plan && sched::every_day(r.sch.days);
    s.plan_day_ul = sched::plan_day_total(r.sch);
    s.plan_day_doses = static_cast<uint16_t>(sched::plan_day_doses(r.sch));
    s.remaining_days = -1.0f;
    if (!ts.valid) return s;
    const int32_t day = local_day(ts.utc);
    s.skipped = r.run.skip_day == day ? r.run.skipped : 0;
    s.boost_active = sched::boost_active(r.run.boost, ts.utc);
    sched::Due d;
    const sched::Cursor from = open_from(r, ts.utc);
    // manual-only and disabled pumps never run the plan: no next dose
    if (aut && sched::next_due(r.sch, s_zone, s_cfg.grid_min, from, from.utc + kLookAhead, &d)) {
        s.has_next = true;
        s.next_utc = d.utc;
        s.next_ul = d.ul;
        s.next_boost_ul = boost_part(pump, d, std::max(ts.utc, d.utc));
    }
    if (r.run.boost.remaining_ul) s.boost_until = boost_until(r, ts.utc);
    if (aut) {
        s.planned_today_ul = sched::day_total(r.sch, day);
        s.boost_today_ul = boost_today(r, day, s.boost_until);
        if (set.daily_limit_ul)
            s.boost_today_ul = std::min(s.boost_today_ul, set.daily_limit_ul - std::min(set.daily_limit_ul,
                                                                                        s.planned_today_ul));
        if (set.capacity_ul)
            s.remaining_days = sched::remaining_days(r.sch, r.run.boost, s.boost_until, day, ts.utc, remaining_ul);
    }
    return s;
}

}  // namespace doser::scheduler
