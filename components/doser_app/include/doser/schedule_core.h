// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
// Schedule logic (M3) without hardware/ESP dependencies (host tests: tests/host).
//
// Every pump has exactly one plan. It runs on certain days (daily, weekdays
// or every N days) and is either "spread" ("X ml in N doses between A and
// B") or "times" (single times, each with its own amount). Whether it runs
// at all is the pump's mode (auto / manual only). Times are local wall-clock
// minutes on a grid (default 5 min); the mapping to UTC around DST changes is done with
// lgal::tz::to_utc (gap: shifted forward, ambiguous: first occurrence).
//
// Days are counted as local day numbers (days since 1970-01-01 in local time).
// Units: amounts in µl, times in seconds unless named *_min.

#include <cstdint>

#include "doser/dosing_core.h"
#include "doser/limits.h"
#include "lgal/posix_tz.h"

namespace doser::sched {

constexpr int kPumps = kMaxPumps;
constexpr int kMaxTimes = 24;         // single times of a "times" plan
constexpr int kMaxSlotsPerDay = 96;   // per pump and day
constexpr int kMaxLocks = 10;
constexpr int kMaxInterval = 30;      // "every N days"
constexpr uint16_t kMinutesPerDay = 1440;
constexpr int64_t kOnTimeTolerance = 120;  // a slot started this late is not "missed"

// Scheduler parameters (engineering area, functional spec 11.2)
struct Config {
    uint16_t grid_min = 5;        // smallest scheduling grid
    // A dose that cannot start (update, filling ...) is dropped after this. A lock time and a dose of
    // the pump itself do not count: they end by themselves, and it waits for them.
    uint16_t max_delay_min = 30;
};
// nullptr = valid, otherwise name of the invalid field
const char* validate(const Config& c);

// ---------------------------------------------------------------------------
// Days
enum class DayMode : uint8_t { Weekdays = 0, Interval = 1 };

struct DayRule {
    DayMode mode = DayMode::Weekdays;
    uint8_t weekdays = 0x7F;  // bit 0 = Monday .. bit 6 = Sunday
    uint8_t interval = 1;     // every N days (Interval), 1..kMaxInterval
    uint8_t reserved = 0;
    int32_t anchor_day = 0;   // Interval: a day on which the plan runs
};

inline int weekday_index(int32_t day) { return static_cast<int>(((day % 7) + 7 + 3) % 7); }  // 0 = Monday
inline int32_t day_of(int64_t local) { return static_cast<int32_t>(local >= 0 ? local / 86400 : (local - 86399) / 86400); }
bool active_on(const DayRule& r, int32_t day);
// Runs on every day: daily (all seven weekdays) or every 1 day
bool every_day(const DayRule& r);
// Is there a day d on which a runs and b runs on d + offset? (exact, all future days)
bool can_coincide(const DayRule& a, const DayRule& b, int offset);

// ---------------------------------------------------------------------------
// Plan and slots
enum class Kind : uint8_t { None = 0, Spread = 1, Times = 2 };  // None = no schedule
const char* kind_str(Kind k);
bool parse_kind(const char* s, Kind* out);

enum class PowerLoss : uint8_t { SkipMissed = 0, CatchUpWindow = 1 };
const char* power_loss_str(PowerLoss p);
bool parse_power_loss(const char* s, PowerLoss* out);

struct TimeDose {
    uint16_t minute = 0;
    uint16_t reserved = 0;
    uint32_t ul = 0;
};

struct PumpSchedule {
    Kind kind = Kind::None;
    uint8_t reserved = 0;         // formerly the pause flag; keeps the stored layout
    PowerLoss power_loss = PowerLoss::SkipMissed;
    uint8_t time_count = 0;       // Times: used entries (ascending, distinct)
    uint16_t catch_up_min = 60;   // CatchUpWindow: only slots at most this old
    uint16_t count = 1;           // Spread: number of doses
    uint16_t start_min = 0;       // Spread: first dose
    uint16_t end_min = 0;         // Spread: last dose (inclusive)
    uint32_t amount_ul = 0;       // Spread: total per day
    DayRule days;
    TimeDose times[kMaxTimes];
};
static_assert(sizeof(PumpSchedule) == 24 + 8 * kMaxTimes);

struct Slot {
    uint16_t minute;
    uint8_t index;     // position in the plan's day (0-based)
    uint8_t reserved;
    uint32_t ul;
};

// Same plan: only the fields its kind and day rule use (an interval anchor
// counts by the days it gives, "times" by the used entries)
bool same(const PumpSchedule& a, const PumpSchedule& b);

// Slots of the plan on a day it runs (sorted by time), independent of days
// and mode; a plan without kind has none. Returns the number of slots or
// -1 with *err: "invalid_time", "off_grid", "invalid_range", "invalid_count",
// "slots_too_dense", "duplicate_time", "dose_too_small", "dose_too_large",
// "invalid_days", "invalid_kind"; *entry: affected entry of "times" or -1.
int expand(const PumpSchedule& s, uint16_t grid_min, uint32_t min_dose_ul, Slot* out, int max, const char** err,
           int* entry = nullptr);
// Plan active on that day (has a kind, day rule)
bool runs_on(const PumpSchedule& s, int32_t day);
// Slots of the pump on a day (empty if it does not run), sorted by time
int day_slots(const PumpSchedule& s, int32_t day, uint16_t grid_min, Slot* out, int max);
// Planned amount of the pump on a day
uint32_t day_total(const PumpSchedule& s, int32_t day);
// Amount and number of doses on a day the plan runs (0 without a plan)
uint32_t plan_day_total(const PumpSchedule& s);
int plan_day_doses(const PumpSchedule& s);

// ---------------------------------------------------------------------------
// Runtime of one scheduled dose (compensate retraction + main move + retraction)
struct RunParams {
    float ul_per_rev = dose::kNominalUlPerRev;
    uint16_t rpm = 200;
    uint16_t retract_mrev = 250;
    uint16_t accel_rpm_s = 600;
};
// of a pump with these settings; accel [steps/s²] and steps per revolution from its driver configuration
RunParams run_params(const dose::PumpSettings& p, const dose::Engineering& e, uint32_t accel, uint32_t steps_per_rev);
constexpr uint32_t kRunMarginS = 2;  // driver enable, task ticks, StealthChop tuning
uint32_t run_seconds(uint32_t ul, const RunParams& p);

// ---------------------------------------------------------------------------
// Chemical lock times between pumps (symmetric): after the end of a dose on
// one pump the other one must wait at least gap_min.
// Ask: the caller chooses per dose (web UI dialog: cancel, wait or dose anyway);
// a caller that cannot ask (MQTT, API without a choice) is rejected
enum class ManualDuringLock : uint8_t { Reject = 0, Queue = 1, Ask = 2 };
const char* manual_during_lock_str(ManualDuringLock m);
bool parse_manual_during_lock(const char* s, ManualDuringLock* out);

struct LockRule {
    uint8_t a, b;  // pump index 0..4, a != b
    uint16_t gap_min;
};

struct Locks {
    uint8_t count = 0;
    ManualDuringLock manual = ManualDuringLock::Reject;
    LockRule rules[kMaxLocks] = {};
};
// Lock time between two pumps in seconds (largest matching rule), 0 = none
int64_t lock_gap(const Locks& l, int pa, int pb);
// A lock time counts from the full minute in which the dose ended: after a
// dose of a few seconds at 08:00 a lock time of 30 min allows 08:30 (start
// times exactly the lock time apart fit), a long dose still counts from its end.
int64_t lock_start(int64_t end);
// Runtime guard: earliest start for pump `pump`. last_end: end of the last
// dose per pump (0 = none), running: dose in progress (end unknown ->
// INT64_MAX). Returns `now` or later; *by (optional): the pump that holds the
// lock (the running one or the one with the latest end), -1 = none.
int64_t lock_until(const Locks& l, int pump, const int64_t (&last_end)[kPumps], const bool (&running)[kPumps],
                   int64_t now, int* by = nullptr);

// ---------------------------------------------------------------------------
// Validation of all schedules together (before saving)
struct Context {
    RunParams run[kPumps];
    uint32_t daily_limit_ul[kPumps] = {};
    uint32_t min_dose_ul = 20;
    uint16_t grid_min = 5;
    int32_t today = 0;  // local day number, for the daily limit check
};

struct SlotRef {
    uint8_t pump;
    uint8_t reserved;
    uint16_t minute;
};

struct Conflict {
    const char* code;  // "overlap" (same pump) or "collision_lock" (lock time)
    SlotRef first, second;
    uint8_t next_day;  // second slot is on the following day
    uint16_t gap_min;  // collision_lock: required gap
};

struct Validation {
    const char* error = nullptr;  // structural error (see expand) or "invalid_catch_up",
                                  // "exceeds_daily_limit", "invalid_lock", "conflict"
    int pump = -1;
    int entry = -1;               // entry of "times" (0-based)
    int rule = -1;                // invalid_lock: rule (0-based)
    int conflicts = 0;            // number of entries in the conflict array
};
Validation validate(const PumpSchedule (&all)[kPumps], const Locks& locks, const Context& ctx, Conflict* out,
                    int max_out);

// ---------------------------------------------------------------------------
// Due slots. The scheduler keeps a cursor (last processed slot); slots are
// ordered by (utc, tag) so that two slots mapped to the same UTC second by
// a DST gap are both executed exactly once.
struct Cursor {
    int64_t utc = 0;
    uint32_t tag = 0;  // minute * 16 + 1 (minutes are unique per plan), 0 = before all slots of that second
    // local time of the last slot that was started or skipped, in minutes since 1970; 0 = none yet
    // (or the state is from an older firmware)
    uint32_t done = 0;
};

struct Due {
    int64_t utc;
    int32_t day;
    uint16_t minute;
    uint32_t ul;
    uint32_t tag;
    int remaining_today;  // slots of the same local day from this one on (incl.)
};
// Earliest slot after the cursor with utc <= until. false = none.
bool next_due(const PumpSchedule& s, const lgal::tz::Zone& z, uint16_t grid_min, const Cursor& after, int64_t until,
              Due* out);
inline Cursor cursor_of(const Due& d) { return Cursor{d.utc, d.tag, uint32_t(d.day) * 1440 + d.minute}; }

// Where the plan goes on: at the cursor. When the time zone was changed to one further west, the clock
// shows times again that it had shown before: there it goes on after the last slot that had its turn.
Cursor handled_until(const Cursor& c, const lgal::tz::Zone& z);

// Number of slots in (after, until] (e.g. how many were skipped); *last
// (optional): the latest of them, set when the count is not 0. Counted day by
// day: only the days at both ends need the time zone, so a gap of months
// costs about as much as a few days.
int count_due(const PumpSchedule& s, const lgal::tz::Zone& z, uint16_t grid_min, const Cursor& after, int64_t until,
              Due* last = nullptr);

// Amounts of the slots after the cursor, hour by hour from hour0 (UTC) on; those before it go into
// the first hour
void planned_by_hour(const PumpSchedule& s, const lgal::tz::Zone& z, uint16_t grid_min, const Cursor& after,
                     int64_t hour0, uint32_t* ul, int hours);

enum class Action : uint8_t { Run, SkipMissed };
// What to do with a slot that becomes due at `now` (power loss, clock jump)
Action on_due(const PumpSchedule& s, const Due& d, int64_t now);
// After a long outage: cursor from which slots can still run at all; slots
// between `c` and the result are skipped without looking at each one.
Cursor resume_point(const PumpSchedule& s, const Cursor& c, int64_t now);

// ---------------------------------------------------------------------------
// Boost: extra amount on top of the existing slots, spread evenly over the
// slots of its window: either `days` x 24 h from its start or the next
// `doses` slots. Every slot gets remaining / slots_left, or less if the daily
// limit has no room for it beside the plan (dose::room_beside). What a slot
// does not get goes to the slots after it, also the share of a skipped one.
inline constexpr uint16_t kMaxBoostDoses = 100;
struct Boost {
    uint32_t remaining_ul = 0;  // 0 = no boost active
    uint32_t total_ul = 0;      // as started (display)
    uint16_t days = 0;          // window in days, 0 = window in doses
    uint16_t slots_left = 0;    // slots of the window not processed yet
    uint16_t doses = 0;         // window in doses (days == 0), as started
    uint16_t limited = 0;       // 1 = the daily limit had no room for the share of a slot (up to 0.1.7: 0)
    int64_t start_utc = 0;
};
static_assert(sizeof(Boost) == 24);
// Time limit of the window; a window in doses has none, it ends with its last slot
inline int64_t boost_end(const Boost& b) {
    return b.days ? b.start_utc + int64_t(b.days) * 86400 : INT64_MAX;
}
// days > 0: window of days x 24 h holding `slots` slots (counted by the caller);
// days == 0: window of the next `slots` slots (1..kMaxBoostDoses)
void boost_start(Boost& b, uint32_t total_ul, uint16_t days, int64_t now, int slots);
bool boost_active(const Boost& b, int64_t now);
// Even share of the next slot of the window
uint32_t boost_share(const Boost& b);
// of the slot due at slot_utc: none after the window
inline uint32_t boost_share(const Boost& b, int64_t slot_utc) { return slot_utc > boost_end(b) ? 0 : boost_share(b); }
// A dose with ul of the boost has started
void boost_give(Boost& b, uint32_t ul);
// ul of it did not come out (a fault): the slots still to come in the window make it up. Never more
// than was given.
void boost_give_back(Boost& b, uint32_t ul);
// n slots up to slot_utc were processed (run or skipped). The boost ends
// with the last slot of its window.
void boost_pass(Boost& b, int64_t slot_utc, int n);
// Schedule changed: slots still to come in the window. A window in doses
// keeps its count; it ends only when the plan has no slot left (slots <= 0).
void boost_recount(Boost& b, int slots);

// ---------------------------------------------------------------------------
// Run state per pump, written after every processed slot and sealed like the
// dosing records (state_store.h).
struct RunState {
    Cursor cursor;
    Boost boost;
    uint32_t skipped = 0;   // slots skipped on skip_day
    int32_t skip_day = 0;   // local day number of the counter (older records: 0)
};
static_assert(sizeof(RunState) == 48);

struct RunRecord {
    uint32_t magic;
    uint16_t version;
    uint16_t size;
    uint32_t seq;
    uint32_t reserved;
    RunState state;
    uint32_t crc;
    uint32_t copy;  // 1 = the copy in NVS (state_store.h), not covered by crc
};
static_assert(sizeof(RunRecord) == 72);
constexpr uint32_t kRunMagic = 0x4C475343;  // "LGSC"
constexpr uint16_t kRunVersion = 2;  // 2: boost spread over slots

void seal(RunRecord& r, uint32_t seq, const RunState& s);
bool valid(const RunRecord& r);

// ---------------------------------------------------------------------------
// Forecast: days until the container is empty, based on the plan's average
// per day over one period of its day rule (7 days, or N days for "every N
// days"). The rest of a running boost (its window ends at boost_until) comes
// off the container first. < 0 = no consumption planned.
float remaining_days(const PumpSchedule& s, const Boost& b, int64_t boost_until, int32_t today, int64_t now,
                     int64_t remaining_ul);

}  // namespace doser::sched
