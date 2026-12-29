// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
// Event history (functional spec chapter 9): dosing runs, skipped slots,
// container and calibration changes and alarms as fixed 24-byte records,
// one file per UTC day ("<day>.ev") in a directory. Days older than the
// retention time are deleted as a whole; when the space runs out, the oldest
// days go first. Plain stdio/dirent, so the same
// code runs on LittleFS (device) and in a temp directory (host tests).
// Not thread-safe; history.cpp serializes all access.

#include <cstddef>
#include <cstdint>

namespace doser::history {

// Retention in days (spec 9: configurable, default 90). The daily view and
// the queries cover at most kKeepDaysMax days. A shorter time than
// kKeepDaysMin (allowed up to 0.1.0-rc.2) is raised to it when loaded.
constexpr uint16_t kKeepDaysMin = 30;
constexpr uint16_t kKeepDaysMax = 90;
constexpr uint16_t kKeepDaysDefault = 90;

enum class Kind : uint8_t {
    Dose = 1,     // dosing run finished (target, done, result)
    Prime,        // filling the tube finished (done, result)
    CalibRun,     // calibration run finished (target, done, result)
    Skip,         // scheduled slot not dosed (target, reason)
    Container,    // container set or refilled (value = remaining µl, target = capacity µl)
    Calibration,  // calibration applied (value = µl per revolution × 1000, done = measured µl)
    Tube,         // tube counter set (value = hours)
    Alarm,        // alarm or warning started (code)
    Boost,        // "started" (target = total µl, value = days or -doses), "cancelled"/"finished" (done = dosed µl)
    Mode,         // pump mode changed (value = dose::Mode)
    Schedule,     // plan changed: "set" (target = µl per day, value = doses per day) or "cleared"
    Settings,     // other pump settings changed (name, speed, limits, thresholds, direction)
    Locks,        // lock rules changed (device, value = number of rules)
    AlarmEnd,     // alarm or warning over (code)
    System,       // device (pump 0), code: "boot" (value = esp_reset_reason), "updated" (value = new,
                  // done = previous version as major*10000+minor*100+patch), "restored" (value = backup
                  // parts), "time_set", "cleared" (history), "settings" (device), "channels" (value = mask),
                  // "engineering", "network", "mqtt", "password", "key_added", "key_removed", "emergency"
                  // (started without the network, see doser/emergency.h)
    Drain,        // emptying the tube (backwards into the container) finished (done, result)
};
constexpr uint8_t kKindMax = static_cast<uint8_t>(Kind::Drain);
static_assert(kKindMax < 32, "Filter::kinds is a 32 bit mask");

enum class Source : uint8_t { None, Manual, Api, Schedule, Boost, Mqtt };

// Value of a pump "settings" event: the groups that changed (0 = not recorded)
enum Changed : int32_t {
    kChName = 1 << 0,
    kChSpeed = 1 << 1,
    kChRetract = 1 << 2,
    kChDailyLimit = 1 << 3,
    kChContainer = 1 << 4,    // container size
    kChThresholds = 1 << 5,   // warning and alarm days
    kChCalibration = 1 << 6,  // µl per revolution entered by hand
    kChReminder = 1 << 7,     // calibration reminder
    kChDirection = 1 << 8,
    kChOnEmpty = 1 << 9,      // dose on or pause at an empty container
    kChNowCcw = 1 << 16,      // with kChDirection: turns counter-clockwise now
};
constexpr int kChangedCount = 10;
// Value of a "dose" event: the lock time passed over (pump 1..5) in the low
// byte, and this bit when the dose (or part of it) came from a container that
// is empty by calculation
constexpr int32_t kDoseFromEmpty = 1 << 8;
// Value of any run (dose, prime, drain, calib_run) with the result "fault": its
// cause ("motor_open", "driver_lost" ...) as a code in the third byte, 0 = not known
constexpr int kFaultShift = 16;
const char* changed_str(int bit);  // name of bit 0..kChangedCount-1

struct Event {
    uint32_t utc = 0;
    Kind kind = Kind::Dose;
    uint8_t pump = 0;  // 1..5, 0 = device
    Source source = Source::None;
    uint8_t code = 0;  // result, reason or alarm, see code_str()
    uint32_t target_ul = 0;
    uint32_t done_ul = 0;
    int32_t value = 0;
};

constexpr size_t kRecordSize = 24;

const char* kind_str(Kind k);
bool parse_kind(const char* s, Kind* out);
const char* source_str(Source s);
// Results, skip reasons and alarms share one table; unknown -> "other" (0)
const char* code_str(uint8_t code);
uint8_t code_of(const char* s);
// The cause of a fault as part of the value of a run, and back (nullptr = not known, or no fault)
inline int32_t fault_bits(const char* cause) { return int32_t(code_of(cause)) << kFaultShift; }
const char* run_fault(const Event& e);
// Reason of a "skip": a dose waited to start, and the plan saved meanwhile does not have it any more
constexpr const char* kPlanChanged = "plan_changed";
// A "skip" that counts as a skipped dose of the plan: not one that a new plan took away on purpose,
// nor a dose by hand that was dropped while it waited for a lock time
bool counted_skip(const Event& e);

void encode(const Event& e, uint8_t (&out)[kRecordSize]);
bool decode(const uint8_t* in, Event* out);  // false: empty or damaged record

inline int32_t day_of_utc(uint32_t utc) { return static_cast<int32_t>(utc / 86400); }

struct Filter {
    uint32_t from = 0;           // utc, inclusive
    uint32_t to = UINT32_MAX;    // utc, inclusive
    uint8_t pump = 0;            // 0 = all
    uint32_t kinds = 0;          // bit (1 << kind), 0 = all
    bool match(const Event& e) const {
        return e.utc >= from && e.utc <= to && (!pump || e.pump == pump) &&
               (!kinds || (kinds & (1u << static_cast<uint8_t>(e.kind))));
    }
};

class Store {
public:
    // dir without trailing slash, below 40 chars, must exist
    explicit Store(const char* dir);

    // Upper limit for the day files together (0 = none). When an append would
    // exceed it, or the file system is full (ENOSPC), the oldest day files are
    // deleted first; the day the event belongs to is never deleted.
    void set_budget(uint64_t bytes) { budget_ = bytes; }
    bool append(const Event& e);
    // Matching events, newest first; cb returns false to stop. Returns the
    // number of matching events passed to cb.
    size_t query(const Filter& f, bool (*cb)(const Event&, void*), void* ctx) const;
    // Delete day files older than keep_days before the day of now_utc, and
    // those after the next day (written while the clock was ahead)
    int prune(uint32_t now_utc, uint16_t keep_days);
    // Number of day files and their total size
    void usage(int* files, uint64_t* bytes) const;
    // Delete everything
    int clear();

private:
    void path_of(int32_t day, char (&out)[64]) const;
    int days(int32_t* out, int max) const;  // sorted newest first
    bool write(int32_t day, const Event& e);
    bool drop_oldest(int32_t keep_day);      // false: no other day left
    uint64_t used();                         // total size of the day files, cached
    char dir_[40];
    uint64_t budget_ = 0;
    uint64_t used_ = 0;
    bool used_known_ = false;
};

}  // namespace doser::history
