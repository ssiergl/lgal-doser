// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
// Scheduler (M3): runs the plans of all pumps via the dosing engine.
//
// A task checks once per second whether the next slot of a pump is due (the
// slot itself is computed from the schedule; nothing runs every second).
// Every slot is processed exactly once (cursor in EEPROM; when that does not
// answer at the start, those before it are not caught up, they may have run):
//   * started             -> dosing::dose(), trigger "schedule" or "boost"
//   * lock time           -> waits until it is over, and so behind a dose of the pump itself
//   * busy otherwise      -> waits (update, filling ...), dropped after max_delay_min
//   * driver silent       -> waits alarms::kDriverSilentS, then skipped
//   * missed (power loss) -> skipped or caught up (policy per pump); the same
//                            while another slot waited, with what it waited for
//   * rejected            -> skipped with reason (daily limit, empty, mode ...)
// Without a valid clock nothing is scheduled.
//
// All functions are thread-safe. Return const char*: nullptr = ok, otherwise
// an error code (English, snake_case) for API and UI.

#include <cstdint>

#include "doser/dosing.h"
#include "doser/history_core.h"
#include "doser/schedule_core.h"
#include "esp_err.h"

namespace doser::scheduler {

constexpr int kMaxConflicts = 8;

struct SaveResult {
    sched::Validation validation;  // error "conflict": see conflicts
    sched::Conflict conflicts[kMaxConflicts];
    uint16_t grid_min = 0;  // the grid they were checked with
};

esp_err_t init();   // after dosing::init
inline constexpr char kTask[] = "sched";  // under the task watchdog, like motion::kTask
bool copy_state();  // as dosing::copy_state(), of the progress of the schedules

// Schedules and lock times are validated together with everything else
const char* set_schedule(int pump, const sched::PumpSchedule& s, SaveResult* r = nullptr,
                         history::Source source = history::Source::None);
sched::PumpSchedule schedule(int pump);
const char* set_locks(const sched::Locks& l, SaveResult* r = nullptr, history::Source source = history::Source::None);
sched::Locks locks();
// All schedules, the lock rules and the parameters at once (restore of a backup): checked
// together, nothing is changed if they do not fit
const char* set_all(const sched::PumpSchedule (&all)[kMaxPumps], const sched::Locks& l, const sched::Config& c,
                    SaveResult* r = nullptr);
// The saved plans must fit the new grid (reason in r), otherwise nothing is changed
const char* set_config(const sched::Config& c, SaveResult* r = nullptr);
sched::Config config();
// Is no dose of the saved plans smaller than this? If one is, r names it.
bool min_dose_fits(uint32_t min_dose_ul, SaveResult* r);

// Boost: extra amount on top of the existing slots, spread over `days` days
// or over the next `doses` slots (exactly one of them > 0)
const char* boost_start(int pump, uint32_t total_ul, uint16_t days, uint16_t doses = 0,
                        history::Source source = history::Source::Manual);
void boost_stop(int pump, history::Source source = history::Source::Manual);
// What a boost started now would get, without starting it: the scheduled
// doses of its window (0 = none, boost_start answers "no_slots") and its end
// (days: now + days x 24 h, doses: the last of them; 0 without doses)
struct BoostPreview {
    int doses;
    int64_t end_utc;
};
const char* boost_preview(int pump, uint16_t days, uint16_t doses, BoostPreview* out);

// Manual dose with the lock-time policy: Reject -> "collision_lock" with
// *retry_at and *lock_pump; Queue -> *queued = true, started as soon as the
// lock ends (it waits like a scheduled dose); Ask -> like Reject unless the
// caller chose (choice Queue or Override). A choice is only accepted with the
// policy Ask ("invalid_param").
enum class LockChoice : uint8_t { Policy, Queue, Override };
const char* manual_dose(int pump, uint32_t ul, dosing::Trigger trigger, int tier, int64_t* retry_at, bool* queued,
                        LockChoice choice = LockChoice::Policy, int* lock_pump = nullptr);
void cancel_queued(int pump);
// Resets the count of skipped slots of today (history cleared)
void clear_skipped();

struct Status {
    bool clock_valid;
    // next slot
    bool has_next;
    int64_t next_utc;
    uint32_t next_ul;        // planned amount
    uint32_t next_boost_ul;  // expected boost share on top (the final share is taken when it starts)
    // delayed slot
    bool delayed;
    int64_t delayed_since;
    int64_t retry_at;           // INT64_MAX = other pump still running
    const char* delay_reason;   // "collision_lock", "pump_busy", "locked", "driver_unavailable"
    // queued manual dose
    bool queued;
    uint32_t queued_ul;
    int64_t queued_since;
    // statistics
    uint32_t skipped;  // slots skipped today
    const char* last_skip_reason;  // "missed", "collision_lock", "daily_limit", "delay_timeout", ...
    int64_t last_skip_at;
    // Why the pump does not dose as it should (alarms::dose_level: red or yellow), nullptr = it does.
    // With a plan that runs: dosing::Status::dose_alarm, until a dose succeeds; without one: as long
    // as its driver does not answer.
    const char* dose_alarm;
    // end of the last dose of the pump that delivered something, whatever
    // started it (dosing::Status::last_dose_at), 0 = unknown
    int64_t last_dose_at;
    // plan
    bool has_plan;            // the pump has a plan (whether it runs is the mode)
    bool every_day;           // it runs on every day
    uint32_t plan_day_ul;     // amount on a day it runs
    uint16_t plan_day_doses;  // doses on a day it runs
    uint32_t planned_today_ul;
    uint32_t boost_today_ul;  // boost on top of planned_today_ul
    float remaining_days;  // < 0: not tracked or nothing planned
    sched::Boost boost;
    bool boost_active;
    int64_t boost_until;  // end of the boost window (last slot for a window in doses), 0 = unknown
};
Status status(int pump);
// Local day number of now (for API/UI), -1 without valid clock
int32_t today();
// UTC -> local wall-clock seconds in the device time zone (for API/UI)
int64_t to_local(int64_t utc);
// Local wall-clock seconds -> UTC (gap: shifted forward, ambiguous: first occurrence)
int64_t to_utc(int64_t local);

}  // namespace doser::scheduler
