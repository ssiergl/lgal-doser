// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
// Dosing engine (M2): amount in µl -> steps, anti-drip retraction,
// calibration, priming and draining with dead-man heartbeat, container,
// daily limit, tube runtime.
//
// Sequence of one run per pump:
//   [compensate retraction] -> main move -> [retraction]
// Amounts are booked in full at start (container, daily limit) and saved;
// an abort credits back the amount not pumped. If power fails during the
// move, the full amount stays booked (safe side).
//
// All functions are thread-safe. Return const char*: nullptr = ok,
// otherwise an error code (English, snake_case) for API and UI. What cannot
// be saved ("storage_error") does not take effect either.

#include <cstdint>

#include "doser/dosing_core.h"
#include "doser/history_core.h"
#include "doser/schedule_core.h"
#include "esp_err.h"

namespace doser::motion {
struct PumpConfig;
}

namespace doser::dosing {

enum class Activity : uint8_t { Idle, Dosing, Priming, Calibrating, Draining };
enum class Phase : uint8_t { None, Unretract, Main, Retract };
enum class Trigger : uint8_t { Manual, Api, Schedule, Boost, Mqtt };
// Direction of rotation seen from the front (driver GCONF.shaft, DIR is wired to GND)
enum class Direction : uint8_t { Keep, Cw, Ccw };

const char* activity_str(Activity a);
const char* phase_str(Phase p);
const char* trigger_str(Trigger t);
// Who a dose comes from, as the history names it
inline history::Source source_of(Trigger t) { return static_cast<history::Source>(static_cast<uint8_t>(t) + 1); }
static_assert(static_cast<int>(history::Source::Manual) == 1 + static_cast<int>(Trigger::Manual) &&
              static_cast<int>(history::Source::Mqtt) == 1 + static_cast<int>(Trigger::Mqtt));

struct Status {
    Activity activity;
    Phase phase;
    Trigger trigger;
    uint32_t target_ul;      // running job
    uint32_t done_ul;        // of which pumped (main move)
    float rpm;               // main move
    uint32_t prime_ms;       // priming or draining: duration so far
    // last finished job
    const char* last_result;  // "success", "aborted", "fault", "locked", start guard reason, nullptr
    const char* last_fault;   // result "fault": its cause (motion::PumpStatus::fault, "driver_unavailable" ...),
                              // nullptr = not known
    Activity last_activity;
    uint32_t last_target_ul;
    uint32_t last_done_ul;
    int64_t last_at;          // its end, 0 = no valid time then
    // end of the last dose that delivered something, whatever started it (plan,
    // boost, by hand, API, MQTT); priming, draining and calibration runs do not
    // count. 0 = unknown.
    int64_t last_dose_at;
    // Why the last dose failed or was missed, whatever started it (alarms::dose_level: red or yellow).
    // It stays, also over a restart, until a dose succeeds or clear_dose_alarm(). nullptr = nothing.
    const char* dose_alarm;
    // calibration run finished, waiting for the measured amount
    bool calib_pending;
    uint32_t calib_steps;
    uint32_t calib_target_ul;
    // Dosed, as reported: a dose is booked in full at its start (the safe side
    // at a power cut) and an abort credits its rest, so a running dose counts
    // here only at its end, with what it delivered, and the counters never
    // drop (Home Assistant total_increasing). The booking is in state.
    uint32_t used_today_ul;  // within the limit window
    uint64_t total_ul;
    bool time_valid;
    uint32_t steps_per_rev;
    dose::PumpState state;
    dose::PumpSettings settings;
};

esp_err_t init();  // after motion::init and eeprom::init
inline constexpr char kTask[] = "dosing";  // under the task watchdog, like motion::kTask

// Once after init(), as soon as the clock is up and before anything can start a dose: a dose that a
// power cut or a crash ended gets its entry in the history. Its amount stays booked in full (nobody
// knows how much of it came out) and its lock time counts.
void settle_interrupted();

// Copy of the run state in NVS, for a start at which the EEPROM does not answer (state_store.h);
// true = it was behind
bool copy_state();

// The most that a dose of the plan at the time `at` can take on top (a boost) without costing itself
// or a dose planned after it its place under the daily limit; UINT32_MAX without a limit.
// planned: see dose::room_beside
uint32_t room_beside(int pump, int64_t at, const dose::HourAmounts& planned);

// Start guard of the device (24 V supply, lgal/supply.h; an update in progress):
// returns the reason code that blocks every new job ("supply_missing",
// "supply_low", "locked") or nullptr.
// A job that ends with a fault while it blocks reports that reason.
// nullptr (default) = no guard.
void set_start_guard(const char* (*guard)());

// Dosing (amount in µl, speed tier 0..2 or -1 = pump setting).
// "collision_lock": a lock time to another pump is running; *retry_at is the
// UTC from which the dose is allowed (INT64_MAX: the other pump is still
// running, end unknown), *lock_pump the pump holding the lock (0..4).
// override_lock: dose anyway (chosen by the user); the history entry of the
// dose names the pump whose lock time was passed over.
const char* dose(int pump, uint32_t ul, Trigger trigger, int tier = -1, int64_t* retry_at = nullptr,
                 int* lock_pump = nullptr, bool override_lock = false);

// Priming ("fill tube"): runs at the pump's speed as long as prime_beat()
// arrives in time
const char* prime_start(int pump);
// Heartbeat and end of priming only (other activities keep running);
// "not_priming" when it does not run
const char* prime_beat(int pump);
const char* prime_stop(int pump);
// Draining ("empty tube"): runs backwards, back into the container, as long
// as drain_beat() arrives in time, at the pump's speed
const char* drain_start(int pump);
// The same for draining: "not_draining" when it does not run
const char* drain_beat(int pump);
const char* drain_stop(int pump);

// Calibration: pumps the target amount (0 = engineering default) with the
// current calibration value, always at the pump's speed (the speed it doses
// at, as the amount per revolution depends a little on it); then apply or
// discard the measured amount. Applying needs a pump that stands still
// ("pump_busy"); the run stays pending until then.
const char* calibrate_start(int pump, uint32_t target_ul = 0);
const char* calibrate_apply(int pump, uint32_t measured_ul);
void calibrate_cancel(int pump);

// Soft stop of the running job (retraction is still executed)
void stop(int pump);
// Resets the amounts pumped today (history cleared); the daily limit counts from zero again
void clear_today();
void stop_all();

// The mode "disabled" also stops the running job of the pump, like stop().
// Records a mode change (history "mode") and any other change ("settings",
// with the groups that changed). source None records nothing (backup restore
// logs on its own). dir: the direction, which is not in PumpSettings but in
// the driver configuration, as set_pump_config() changes it; it comes first,
// and the settings are only saved when it is in effect. If they cannot be
// saved then, the new direction is still recorded.
const char* set_settings(int pump, const dose::PumpSettings& s, history::Source source = history::Source::None,
                         Direction dir = Direction::Keep);
// The switch "Schedule" of Home Assistant: mode automatic or manual only, and nothing else of the
// settings. A pump that is switched off stays off ("pump_disabled").
const char* set_automatic(int pump, bool on, history::Source source);
// Driver configuration of a pump (currents, microsteps, direction, ramp):
// applied and saved under the lock of the engine, so that no job of the pump
// starts or moves on to its next move meanwhile. "pump_busy" while a job of
// the pump runs (also between its moves), "invalid_param", "storage_error"
// (the old configuration stays in effect). A driver that does not answer gets
// the configuration when it is configured again: it is saved anyway, and
// *driver_err tells (otherwise ESP_OK).
const char* set_pump_config(int pump, const motion::PumpConfig& cfg, esp_err_t* driver_err = nullptr);
// Chemical lock times between pumps, checked on every dose (all triggers)
// against the doses of the other pumps. Priming and calibration neither wait
// for one nor start one: they go into a glass or the measuring cup.
void set_locks(const sched::Locks& l);
// Parameters for the run-time estimate of scheduled doses
sched::RunParams run_params(int pump);
const char* set_engineering(const dose::Engineering& e);
// Container: set remaining amount (refill), capacity (-1 = unchanged). The
// amount since empty starts again.
const char* set_container(int pump, int64_t remaining_ul, int64_t capacity_ul);
// A scheduled dose of ul was skipped because the container is empty and the
// pump pauses then: it counts as since empty (the aquarium misses it)
void count_missed(int pump, uint32_t ul);
// The dose alarm (Status) for a dose that never came to run: skipped, or given up while it waited.
// The engine sets it on its own for one that ran and failed. A red reason stays until a dose succeeds,
// a yellow one gives way to a newer one.
void set_dose_alarm(int pump, const char* reason);
void clear_dose_alarm(int pump);  // no plan runs any more that would dose again
// What a fault (driver, 24 V) kept from being dosed of a dose with a share of the boost, since the last
// call; a dose that was stopped by hand does not count
uint32_t take_undosed(int pump);
// The driver of a fitted pump has not answered for alarms::kDriverSilentS, although there are 24 V
bool driver_silent(int pump);
// Tube counter: reset (0 = new tube, the pump has to be filled and calibrated
// again) or set to hours
const char* set_tube_hours(int pump, uint32_t hours);

dose::Engineering engineering();
dose::PumpSettings settings(int pump);
Status status(int pump);

bool busy();     // any job active (OTA lock)
bool service();  // calibration, priming or draining active (LED)

// No job starts while it lives ("locked", as during an update; a scheduled dose that comes due
// waits), so that a restored backup is in effect completely before the next dose. false: a job
// was running, nothing is held.
class Hold {
public:
    Hold();
    ~Hold();
    Hold(const Hold&) = delete;
    Hold& operator=(const Hold&) = delete;
    explicit operator bool() const { return held_; }

private:
    bool held_ = false;
};

}  // namespace doser::dosing
