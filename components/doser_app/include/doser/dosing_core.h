// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
// Dosing logic without hardware/ESP dependencies (host tests: tests/host).
//
// Units: amounts in µl (integer, 0.02 ml = 20 µl), times in UTC seconds.
// Calibration and retraction refer to one motor revolution (µl/rev and
// 1/1000 rev) and therefore stay valid when the microsteps are changed.

#include <cstddef>
#include <cstdint>

namespace doser::dose {

// Nominal value without calibration: ≈ 81 ml/min at 300 rpm (datasheet ≥ 80). Calibrated with
// water on board v1.0: 256 µl per revolution; a little above that, so that an uncalibrated pump
// rather doses too little than too much.
constexpr float kNominalUlPerRev = 270.0f;
constexpr int kTiers = 3;
constexpr uint32_t kMaxDoseUl = 1000000;  // 1 l per single job
constexpr uint32_t kMaxContainerUl = 100000000;  // 100 l: container size and remaining amount
constexpr uint32_t kMaxTubeHours = 100000;  // tube counter set by hand

enum class Mode : uint8_t { Auto = 0, ManualOnly = 1, Disabled = 2 };
enum class LimitMode : uint8_t { CalendarDay = 0, Rolling24h = 1 };
// A tracked container at 0 ml: keep dosing (the content is calculated, there may be some left)
// or pause the pump until it is refilled
enum class OnEmpty : uint8_t { Continue = 0, Pause = 1 };

const char* mode_str(Mode m);
bool parse_mode(const char* s, Mode* out);
const char* limit_mode_str(LimitMode m);
bool parse_limit_mode(const char* s, LimitMode* out);
const char* on_empty_str(OnEmpty o);
bool parse_on_empty(const char* s, OnEmpty* out);

// ---------------------------------------------------------------------------
// Global engineering parameters (functional spec 11.2)
struct Engineering {
    uint16_t retract_mrev = 250;            // anti-drip retraction [1/1000 rev] for pumps set to "global"
    uint32_t calib_target_ul = 10000;       // calibration target amount (default 10 ml)
    uint16_t tier_rpm[kTiers] = {100, 200, 300};  // slow / normal / fast
    uint16_t prime_max_s = 60;              // priming emergency timeout
    uint16_t prime_heartbeat_ms = 500;      // dead-man timeout while priming
    uint32_t min_dose_ul = 20;              // smallest single dose
    uint16_t tube_life_h = 1000;            // tube lifetime (BPT)
    LimitMode limit_mode = LimitMode::CalendarDay;
    // container thresholds in days of supply (defaults; a pump may set its own)
    uint8_t warn_days = 7;                  // warning (yellow) when it lasts fewer days, 0 = off
    uint8_t low_days = 4;                   // almost empty (alarm) below, 0 = off, <= warn_days
};
// nullptr = valid, otherwise name of the invalid field
const char* validate(const Engineering& e, uint16_t max_rpm);
// May the speeds and the steps per revolution of a pump go from `now` to `next`? Not above the speed
// that the step clocks can do (max_rpm in doser/limits.h). Unchanged ones always may: saved before
// this check, such a pump goes on dosing at the highest speed.
bool speeds_ok(const Engineering& now, uint32_t now_steps_per_rev, const Engineering& next, uint32_t next_steps_per_rev);

// ---------------------------------------------------------------------------
// Pump master data (user)
struct PumpSettings {
    char name[24] = "";
    Mode mode = Mode::Auto;
    uint8_t speed_tier = 1;        // 0..2
    float ul_per_rev = 0.0f;       // calibration, 0 = nominal value
    int16_t retract_mrev = 0;      // 0 = off (factory default), -1 = global value, >0 = own value
    uint32_t daily_limit_ul = 0;   // hard daily limit, 0 = none
    uint32_t capacity_ul = 0;      // container size, 0 = not tracked
    uint8_t warn_days = 0;         // own container thresholds in days, 0 = engineering default
    uint8_t low_days = 0;          //   (in the padding before calibrated_at: stored layout unchanged)
    uint8_t recal_months = 3;      // reminder to calibrate again after months, 0 = off
    OnEmpty on_empty = OnEmpty::Continue;  // in the last padding byte before calibrated_at
    int64_t calibrated_at = 0;     // UTC of the last calibration
};
static_assert(sizeof(PumpSettings) == 56, "stored layout");
constexpr uint8_t kMaxRecalMonths = 24;

float ul_per_rev(const PumpSettings& p);  // calibrated or nominal value
uint16_t retract_mrev(const PumpSettings& p, const Engineering& e);
// Container thresholds of a pump (days of supply): own value or the engineering default
uint8_t warn_days(const PumpSettings& p, const Engineering& e);
uint8_t low_days(const PumpSettings& p, const Engineering& e);
// May the thresholds of a pump go from `now` to `next`? The alarm one must not lie above the warning
// one. Unchanged ones always may: new engineering defaults can bring a pump with an own value there,
// and its other settings have to stay usable then.
bool thresholds_ok(const PumpSettings& now, const PumpSettings& next, const Engineering& e);
// The calibration is older than the reminder interval (months of 30.44
// days). false when off, never calibrated or without a valid time (now).
bool calibration_due(const PumpSettings& p, int64_t now);

// ---------------------------------------------------------------------------
// Conversion (rounded; 64 bit against overflow)
uint32_t ul_to_steps(uint32_t ul, float ul_per_rev, uint32_t steps_per_rev);
uint32_t steps_to_ul(uint32_t steps, float ul_per_rev, uint32_t steps_per_rev);
uint32_t mrev_to_steps(uint32_t mrev, uint32_t steps_per_rev);
float flow_ml_min(uint32_t rpm, float ul_per_rev);

// Calibration: steps_run steps pumped, measured_ul collected.
// Plausible is 0.25x to 4x the nominal value.
constexpr float kMinUlPerRev = kNominalUlPerRev / 4;
constexpr float kMaxUlPerRev = kNominalUlPerRev * 4;
// A calibration value the settings may hold: 0 (not calibrated) or a plausible one. The
// settings, a backup and the stored value at the start take no other.
bool valid_ul_per_rev(float v);
struct CalibResult {
    bool ok;
    float ul_per_rev;
    const char* error;  // "measured_out_of_range", "no_steps"
};
CalibResult calibrate(uint32_t steps_run, uint32_t steps_per_rev, uint32_t measured_ul);

// ---------------------------------------------------------------------------
// Daily limit: pumped amount in hourly buckets (ring over 26 h), enough for
// a calendar day with 25 hours (DST change). A bucket is a full hour of
// local time (ledger_hour()), so that the calendar day starts with one.
struct Ledger {
    static constexpr int kBuckets = 26;
    uint32_t newest_hour;            // ledger hour of the newest bucket
    uint32_t ul[kBuckets];

    void clear() { *this = Ledger{}; }
    void add(uint32_t hour, uint32_t amount_ul);
    void subtract(uint32_t hour, uint32_t amount_ul);  // credit (abort)
    // sum of all buckets from hour from_hour (inclusive), including "future" ones
    uint32_t sum_from(uint32_t from_hour) const;
};
// Ledger hour of a time: hours since 1970 that start at the full hours of
// local time. local_midnight_utc: start of the local calendar day in UTC;
// with a time zone offset of hh:30 or hh:45 the hours start at hh:30 or
// hh:15 UTC.
uint32_t ledger_hour(int64_t utc, int64_t local_midnight_utc);
// First ledger hour of the limit window:
// - CalendarDay: the hour that starts at local midnight
// - Rolling24h: the hours started within the last 24 h, the current one and
//   the 23 before it. A dose drops out 23 to 24 h later, before the dose at
//   the same time on the next day.
uint32_t window_start_hour(LimitMode m, int64_t now_utc, int64_t local_midnight_utc);
// Start (UTC) of a ledger hour, with the shift of the time zone as above
int64_t hour_start(uint32_t hour, int64_t local_midnight_utc);

// Amounts planned from an hour on, hour by hour: [0] = that hour
using HourAmounts = uint32_t[Ledger::kBuckets];
// The most a dose in the hour `hour` can take on top of its planned amount so that it and the doses
// planned after it still fit under the daily limit; 0 = nothing. planned: from `hour` on, that dose
// included. day_start, day_end: first hour of its calendar day and of the next one.
uint32_t room_beside(const Ledger& l, LimitMode m, uint32_t limit_ul, uint32_t hour, uint32_t day_start,
                     uint32_t day_end, const HourAmounts& planned);

// ---------------------------------------------------------------------------
// Run state (written often -> EEPROM, NVS as fallback)
struct PumpState {
    // Remaining amount in the container. Below 0 it counts on: -remaining_ul is
    // the amount dosed (or skipped while paused) since the container was empty,
    // until it is refilled. Up to 0.1.1-rc.2 it stopped at 0.
    int32_t remaining_ul;
    uint16_t retracted_mrev; // executed retraction [1/1000 rev], compensate before the next run
    uint8_t flags;          // kTubeChanged (older records: 0)
    uint8_t empty_doses;    // doses since the container was empty, up to 255 (older records: 0)
    uint64_t tube_ms;       // tube runtime
    uint64_t total_ul;      // total dosed (statistics)
    Ledger ledger;
    uint32_t last_end;      // UTC end of the last dose (lock times between pumps), 0 = unknown
};
static_assert(sizeof(PumpState) == 136);

// The tube counter was reset (new tube) after the last calibration: the
// pump has to be calibrated again; a calibration clears it.
constexpr uint8_t kTubeChanged = 1;
// Bit 2 marked a drained or new tube in 0.1.1 pre-releases and may still be
// set in a stored state: do not reuse it.

// Amount since the container was empty (0 while it has content)
inline uint32_t since_empty_ul(const PumpState& s) {
    return s.remaining_ul < 0 ? static_cast<uint32_t>(-int64_t(s.remaining_ul)) : 0;
}
// Take a dose of ul from the tracked container. A dose that ends below 0 counts
// as a dose since empty; the amount stops at -kMaxContainerUl.
void take_dose(PumpState& s, uint32_t ul);
// Take ul that did not reach the aquarium (calibration into a measuring cup):
// it empties the container down to 0 but never counts as since empty.
void take_aside(PumpState& s, uint32_t ul);
// A new amount (refill or correction): the count since empty starts again
void refill(PumpState& s, int32_t remaining_ul);

// Check before starting a dose. nullptr = allowed, otherwise error code:
// "pump_disabled", "dose_too_small", "dose_too_large", "daily_limit"
const char* check_dose(uint32_t ul, const PumpSettings& p, const Engineering& e, const PumpState& s,
                       uint32_t used_today_ul);

// A dose that runs. It is saved with the run state before the motor turns, and its end saves the
// state without it: one that the start of the device finds was cut short by a power cut or a crash.
struct RunningDose {
    uint32_t ul = 0;      // its amount, 0 = none
    uint8_t trigger = 0;  // who started it (dosing::Trigger)
    bool timed = false;   // its start is in PumpState::last_end (the clock was valid)
};

// ---------------------------------------------------------------------------
// Sealed record with sequence number and CRC32 (state_store.h)
struct Record {
    uint32_t magic;
    uint16_t version;
    uint16_t size;
    uint32_t seq;
    uint32_t beside;  // see running_dose() and dose_alarm() (up to 0.1.7 always 0)
    PumpState state;
    uint32_t crc;
    uint32_t copy;  // 1 = the copy in NVS (state_store.h), not covered by crc
};
static_assert(sizeof(Record) == 160);
constexpr uint32_t kRecordMagic = 0x4C474453;  // "LGDS"
constexpr uint16_t kRecordVersion = 1;

uint32_t crc32(const void* data, size_t len, uint32_t crc = 0);
void seal(Record& r, uint32_t seq, const PumpState& s, const RunningDose& running = {}, uint8_t alarm = 0);
RunningDose running_dose(const Record& r);
// Why the last dose failed or was missed (history code), 0 = nothing: dosing::Status::dose_alarm
uint8_t dose_alarm(const Record& r);
bool valid(const Record& r);

}  // namespace doser::dose
