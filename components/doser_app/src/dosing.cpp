// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

#include "doser/dosing.h"

#include <algorithm>
#include <cinttypes>
#include <cstring>
#include <ctime>
#include <utility>

#include "doser/alarms.h"
#include "doser/dosing_store.h"
#include "doser/history.h"
#include "doser/hwconfig.h"
#include "doser/motion.h"
#include "esp_log.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lgal/timesync.h"

namespace doser::dosing {

namespace {
constexpr const char* TAG = "dosing";
constexpr int kN = kMaxPumps;
constexpr int kTickMs = 20;

struct Job {
    Activity act = Activity::Idle;
    Phase phase = Phase::None;
    Trigger trigger = Trigger::Manual;
    uint32_t sps = 0;
    uint32_t spr = 0;               // steps/rev at start
    uint32_t target_ul = 0;
    uint32_t main_steps = 0;
    uint32_t unretract_steps = 0;
    uint16_t unretract_mrev = 0;    // retraction being compensated
    uint32_t retract_steps = 0;
    uint16_t retract_mrev = 0;      // to be stored after the retraction
    uint32_t done_ul = 0;
    uint32_t sure_ul = 0;           // of which before a sign of an open coil
    // booking (dosing only)
    uint32_t booked_hour = 0;       // ledger hour
    uint32_t booked_ul = 0;
    bool ctr = false;               // container tracked: booked from it
    int32_t ctr_before = 0;         // container before the booking
    uint8_t empty_before = 0;       //   and its doses since empty
    bool booked_ledger = false;     // only with valid time
    // sequence
    int64_t phase_start_us = 0;
    int64_t prime_start_us = 0;
    int64_t last_beat_us = 0;
    bool stop_req = false;
    bool stopping = false;          // stop handed to motion
    bool aborted = false;
    const char* reason = nullptr;   // priming: reason for the end
    uint8_t lock_over = 0;          // dose started over the lock time of this pump (1..5), 0 = none
};

struct Pump {
    Job job;
    dose::PumpSettings set;
    dose::PumpState st{};
    dose::RunningDose running;  // goes with st into the storage: see save()
    const char* last_result = nullptr;
    const char* last_fault = nullptr;
    Activity last_act = Activity::Idle;
    uint32_t last_target = 0, last_done = 0;
    int64_t last_at = 0;
    int64_t last_dose_at = 0;  // Status::last_dose_at
    uint8_t alarm = 0;         // Status::dose_alarm as history code, saved with st
    uint32_t undosed = 0;      // take_undosed()
    bool calib_pending = false;
    uint32_t calib_steps = 0, calib_spr = 0, calib_target = 0;
};

SemaphoreHandle_t s_mx = nullptr;
Pump s_p[kN];
dose::Engineering s_eng;
sched::Locks s_locks;

struct Guard {
    Guard() { xSemaphoreTake(s_mx, portMAX_DELAY); }
    ~Guard() { xSemaphoreGive(s_mx); }
};

bool valid_pump(int i) { return i >= 0 && i < kN && s_mx; }

void save(int i) { dosing_store::save_state(i, s_p[i].st, s_p[i].running, s_p[i].alarm); }

// Settings only take effect once they are saved: the next start would bring the old ones back
bool take_over(int i, const dose::PumpSettings& s) {
    if (dosing_store::save_settings(i, s) != ESP_OK) return false;
    s_p[i].set = s;
    return true;
}

const char* alarm_reason(const Pump& p) { return p.alarm ? history::code_str(p.alarm) : nullptr; }

// See dosing::set_dose_alarm(); true = changed, to be saved
bool raise_alarm(Pump& p, const char* reason) {
    const auto level = alarms::dose_level(reason);
    if (level == alarms::Level::None || level < alarms::dose_level(alarm_reason(p))) return false;
    uint8_t code = history::code_of(reason);
    if (!code) code = history::code_of("fault");  // the history has no name for it: the move did not start
    return std::exchange(p.alarm, code) != code;
}

// Priming and draining run while the user holds the button (dead man)
bool held(Activity a) { return a == Activity::Priming || a == Activity::Draining; }

// The main move: draining turns backwards, back into the container
int32_t main_move(const Job& j) {
    return j.act == Activity::Draining ? -static_cast<int32_t>(j.main_steps) : static_cast<int32_t>(j.main_steps);
}

// utc 0 = now
void log_event(history::Kind kind, int i, Trigger trigger, const char* code, uint32_t target_ul, uint32_t done_ul,
               int32_t value = 0, uint32_t utc = 0) {
    history::Event e;
    e.utc = utc;
    e.kind = kind;
    e.pump = static_cast<uint8_t>(i + 1);
    e.source = source_of(trigger);
    e.code = history::code_of(code);
    e.target_ul = target_ul;
    e.done_ul = done_ul;
    e.value = value;
    history::record(e);
}

void log_setting(history::Kind kind, int i, const char* code, uint32_t target_ul, uint32_t done_ul, int32_t value) {
    log_event(kind, i, Trigger::Manual, code, target_ul, done_ul, value);
}

// The last run and the last dose of a pump are kept in RAM only. At the start
// they come back from the history: the newest finished job (dose, priming,
// draining, calibration run) of each pump, and its newest dose that delivered
// something. The query runs newest first and stops once every pump has both.
struct LastRuns {
    history::Event job[kN];
    bool found[kN] = {};
    uint32_t dose_utc[kN] = {};
    bool dosed[kN] = {};
    int missing = 2 * kN;
};

bool take_last_run(const history::Event& e, void* ctx) {
    auto& l = *static_cast<LastRuns*>(ctx);
    const int i = e.pump - 1;
    if (i < 0 || i >= kN) return true;
    if (!l.found[i]) {
        l.job[i] = e;
        l.found[i] = true;
        --l.missing;
    }
    if (!l.dosed[i] && e.kind == history::Kind::Dose && e.done_ul > 0) {
        l.dose_utc[i] = e.utc;
        l.dosed[i] = true;
        --l.missing;
    }
    return l.missing > 0;
}

Activity activity_of(history::Kind k) {
    switch (k) {
        case history::Kind::Prime:
            return Activity::Priming;
        case history::Kind::Drain:
            return Activity::Draining;
        case history::Kind::CalibRun:
            return Activity::Calibrating;
        default:
            return Activity::Dosing;
    }
}

// Returns the number of pumps whose last run is known again, in *doses those
// whose last dose is
int restore_last_runs(int* doses) {
    const auto bit = [](history::Kind k) { return 1u << static_cast<uint8_t>(k); };
    history::Filter f;
    f.kinds = bit(history::Kind::Dose) | bit(history::Kind::Prime) | bit(history::Kind::Drain) |
              bit(history::Kind::CalibRun);
    LastRuns l;
    history::query(f, take_last_run, &l);
    int n = 0;
    *doses = 0;
    for (int i = 0; i < kN; ++i) {
        Pump& p = s_p[i];
        if (l.dosed[i]) {
            p.last_dose_at = l.dose_utc[i];
            ++*doses;
        }
        const history::Event& e = l.job[i];
        // code 0 ("other"): a result the history has no name for; the run stays
        // unknown rather than showing an older one
        if (!l.found[i] || e.code == 0) continue;
        p.last_result = history::code_str(e.code);
        p.last_fault = history::run_fault(e);
        p.last_act = activity_of(e.kind);
        p.last_target = e.target_ul;
        p.last_done = e.done_ul;
        p.last_at = e.utc;
        ++n;
    }
    return n;
}

bool time_valid() { return lgal::timesync::status().valid; }
int64_t now_utc() { return lgal::timesync::status().utc; }

// Start of the local day of utc, or of the `days`-th one after it
int64_t local_midnight(int64_t utc, int days = 0) {
    time_t t = static_cast<time_t>(utc);
    tm lt{};
    localtime_r(&t, &lt);
    lt.tm_mday += days;
    lt.tm_hour = lt.tm_min = lt.tm_sec = 0;
    lt.tm_isdst = -1;
    return static_cast<int64_t>(mktime(&lt));
}

uint32_t used_in_window(const dose::Ledger& l) {
    const int64_t now = now_utc();
    return l.sum_from(dose::window_start_hour(s_eng.limit_mode, now, local_midnight(now)));
}

// Booked within the limit window, a running dose in full: for the daily limit
uint32_t used_today(const Pump& p) { return used_in_window(p.st.ledger); }

// The clock was set back since the last dose of a pump (a clock module that ran ahead, a wrong date
// set by hand), so its time lies in the future. The dose then counts as of now: otherwise its lock
// time would go on until the clock gets there, and its amount would use up the daily limit till then.
void settle_clock(int64_t now) {
    for (int q = 0; q < kN; ++q) {
        dose::PumpState& st = s_p[q].st;
        const bool amounts = st.ledger.newest_hour >= now / 3600 + dose::Ledger::kBuckets;  // days ahead
        if (st.last_end <= now && !amounts) continue;
        ESP_LOGW(TAG, "Pump %d: last dose lies in the future, counted as of now", q + 1);
        if (st.last_end > now) st.last_end = static_cast<uint32_t>(now);
        if (amounts) st.ledger.add(dose::ledger_hour(now, local_midnight(now)), 0);  // moves them to this hour
        save(q);
    }
}

// Speed tier argument for "the pump's own speed setting"
constexpr int kPumpTier = -1;

int tier_or_default(const Pump& p, int tier) {
    return (tier >= 0 && tier < dose::kTiers) ? tier : p.set.speed_tier;
}

// Step rate of the pump at a speed tier, never above what the step clocks can do (dose::speeds_ok)
uint32_t tier_sps(const Pump& p, const motion::PumpConfig& cfg, int tier) {
    return cfg.rpm_to_sps(std::min(s_eng.tier_rpm[tier_or_default(p, tier)], max_rpm(cfg.steps_per_rev())));
}

bool s_hold = false;  // Hold: no new job
const char* (*s_guard)() = nullptr;
const char* guard_reason() { return s_guard ? s_guard() : nullptr; }

const char* map_motion_err(esp_err_t e) {
    switch (e) {
        case ESP_OK: return nullptr;
        case ESP_ERR_NOT_FOUND: return "driver_unavailable";
        case ESP_ERR_INVALID_ARG: return "speed_out_of_range";
        case ESP_ERR_INVALID_STATE: return motion::locked() ? "locked" : "pump_busy";
        default: return "internal_error";
    }
}

esp_err_t start_move(int i, int32_t steps) {
    Job& j = s_p[i].job;
    motion::Move m{};
    m.steps = steps;
    m.sps = j.sps;
    j.phase_start_us = esp_timer_get_time();
    j.stopping = false;
    return motion::run(i, m);
}

// Common check before every job
const char* precheck(int i) {
    const Pump& p = s_p[i];
    if (!hwconfig::fitted(i)) return "pump_not_fitted";
    if (p.set.mode == dose::Mode::Disabled) return "pump_disabled";
    if (p.job.act != Activity::Idle || motion::status(i).running) return "pump_busy";
    if (const char* e = guard_reason()) return e;
    if (s_hold || motion::locked()) return "locked";
    return nullptr;
}

// Prepare job and start the first move (compensate retraction or main move)
const char* begin(int i, Activity act, uint32_t main_steps, int tier, uint16_t unretract_mrev) {
    Pump& p = s_p[i];
    Job& j = p.job;
    const auto cfg = motion::config(i);
    j = Job{};
    j.act = act;
    j.spr = cfg.steps_per_rev();
    j.sps = tier_sps(p, cfg, tier);
    j.main_steps = main_steps;
    j.unretract_mrev = unretract_mrev;
    j.unretract_steps = dose::mrev_to_steps(j.unretract_mrev, j.spr);
    // a drained tube has nothing left to drip
    j.retract_mrev = act == Activity::Draining ? 0 : dose::retract_mrev(p.set, s_eng);
    j.retract_steps = dose::mrev_to_steps(j.retract_mrev, j.spr);
    j.phase = j.unretract_steps ? Phase::Unretract : Phase::Main;
    const esp_err_t err = start_move(i, j.phase == Phase::Unretract ? static_cast<int32_t>(j.unretract_steps)
                                                                     : main_move(j));
    if (err != ESP_OK) {
        j = Job{};
        return map_motion_err(err);
    }
    return nullptr;
}

void refund(Pump& p, uint32_t ul) {
    Job& j = p.job;
    if (!ul || !j.booked_ul) return;
    if (ul > j.booked_ul) ul = j.booked_ul;
    if (j.booked_ledger) p.st.ledger.subtract(j.booked_hour, ul);
    p.st.total_ul -= ul;
    j.booked_ul -= ul;
    if (j.ctr) {
        p.st.remaining_ul = j.ctr_before;
        p.st.empty_doses = j.empty_before;
        dose::take_dose(p.st, j.booked_ul);
    }
}

// why: what the motion layer says about a fault
void finish(int i, bool fault, const char* why = nullptr) {
    Pump& p = s_p[i];
    Job& j = p.job;
    const char* blocked = fault ? guard_reason() : nullptr;
    const char* result = fault ? (blocked ? blocked : motion::locked() ? "locked" : "fault")
                         : j.aborted ? "aborted"
                         : (held(j.act) && j.reason) ? j.reason
                                                     : "success";
    // only a dose reaches the aquarium: priming and calibration go into a glass
    // or the measuring cup and start no lock time
    if (j.act == Activity::Dosing && time_valid()) p.st.last_end = static_cast<uint32_t>(now_utc());
    if (j.act == Activity::Dosing) {
        if (std::strcmp(result, "success") == 0) p.alarm = 0;
        else raise_alarm(p, result);
        if (fault && j.trigger == Trigger::Boost) p.undosed += j.target_ul - std::min(j.done_ul, j.target_ul);
    }
    p.running = {};
    save(i);
    if (std::strcmp(result, "fault") != 0) why = nullptr;
    p.last_result = result;
    p.last_fault = why;
    p.last_act = j.act;
    p.last_target = j.target_ul;
    p.last_done = j.done_ul;
    p.last_at = time_valid() ? now_utc() : 0;  // without a valid clock it would lie in 1970
    // the last dose: what reached the aquarium, whatever started it
    if (j.act == Activity::Dosing && j.done_ul > 0 && p.last_at) p.last_dose_at = p.last_at;
    if (j.target_ul)
        ESP_LOGI(TAG, "Pump %d: %s %s, %" PRIu32 " of %" PRIu32 " ul", i + 1, activity_str(j.act), result,
                 j.done_ul, j.target_ul);
    else  // priming and draining have no target amount
        ESP_LOGI(TAG, "Pump %d: %s %s, %" PRIu32 " ul", i + 1, activity_str(j.act), result, j.done_ul);
    const auto kind = j.act == Activity::Priming       ? history::Kind::Prime
                      : j.act == Activity::Draining    ? history::Kind::Drain
                      : j.act == Activity::Calibrating ? history::Kind::CalibRun
                                                       : history::Kind::Dose;
    // a dose (part of it) from a container that is empty by calculation
    const int32_t empty = j.act == Activity::Dosing && j.ctr && p.st.remaining_ul < 0 ? history::kDoseFromEmpty : 0;
    log_event(kind, i, j.trigger, result, j.target_ul, j.done_ul, j.lock_over | empty | history::fault_bits(why));
    j = Job{};
}

void tick_pump(int i) {
    Pump& p = s_p[i];
    Job& j = p.job;
    if (j.act == Activity::Idle) return;
    const auto ms = motion::status(i);
    const int64_t now_us = esp_timer_get_time();

    if (ms.running) {
        if (j.stopping) return;
        if (held(j.act) && j.phase == Phase::Main) {
            if (j.stop_req) j.reason = "success";
            else if (now_us - j.last_beat_us > int64_t(s_eng.prime_heartbeat_ms) * 1000) j.reason = "heartbeat_lost";
            else if (now_us - j.prime_start_us > int64_t(s_eng.prime_max_s) * 1000000) j.reason = "max_duration";
            if (j.reason) {
                if (std::strcmp(j.reason, "success") != 0)
                    ESP_LOGW(TAG, "Pump %d: %s stopped (%s)", i + 1, activity_str(j.act), j.reason);
                motion::stop(i, false);
                j.stopping = true;
            }
        } else if (j.stop_req && j.phase != Phase::Retract) {
            // Retraction always runs to the end (short), otherwise the compensation move is wrong
            motion::stop(i, false);
            j.stopping = true;
            j.aborted = true;
        }
        return;
    }

    // Move finished
    p.st.tube_ms += static_cast<uint64_t>((now_us - j.phase_start_us) / 1000);
    const bool fault = ms.fault != nullptr || motion::locked();
    const bool open = ms.fault && std::strcmp(ms.fault, motion::kMotorOpen) == 0;  // no motor connected
    const uint32_t moved = open ? ms.turned : ms.position;

    switch (j.phase) {
        case Phase::Unretract:
            if (fault) {
                p.st.retracted_mrev = 0;  // partially compensated: rather a little too little
                refund(p, j.booked_ul);
                finish(i, true, ms.fault);
            } else if (j.aborted) {
                refund(p, j.booked_ul);
                // Back to the retracted position
                j.retract_steps = moved;
                j.retract_mrev = j.unretract_mrev;
                if (moved && start_move(i, -static_cast<int32_t>(moved)) == ESP_OK) {
                    j.phase = Phase::Retract;
                } else {
                    p.st.retracted_mrev = moved ? 0 : j.unretract_mrev;
                    finish(i, false);
                }
            } else {
                j.phase = Phase::Main;
                if (const char* e = map_motion_err(start_move(i, main_move(j)))) {
                    refund(p, j.booked_ul);
                    finish(i, true, e);
                }
            }
            return;

        case Phase::Main: {
            const bool complete = moved >= j.main_steps && !held(j.act);
            const float upr = dose::ul_per_rev(p.set);
            const uint32_t ul = complete && j.act == Activity::Dosing ? j.target_ul
                                                                      : dose::steps_to_ul(moved, upr, j.spr);
            j.done_ul = ul;
            j.sure_ul = ms.turned < moved ? dose::steps_to_ul(ms.turned, upr, j.spr) : ul;
            if (j.act == Activity::Dosing) refund(p, j.booked_ul > ul ? j.booked_ul - ul : 0);
            if (j.act == Activity::Calibrating) {
                p.calib_pending = complete && !fault;
                p.calib_steps = moved;
                p.calib_spr = j.spr;
                p.calib_target = j.target_ul;
                if (!complete) j.aborted = true;
            }
            if (fault) {
                p.st.retracted_mrev = 0;
                finish(i, true, ms.fault);
            } else if (j.retract_steps) {
                j.phase = Phase::Retract;
                if (start_move(i, -static_cast<int32_t>(j.retract_steps)) != ESP_OK) {
                    p.st.retracted_mrev = 0;
                    finish(i, false);
                }
            } else {
                p.st.retracted_mrev = 0;
                finish(i, false);
            }
            return;
        }

        case Phase::Retract:
            if (open && !moved) {
                // A small dose was over before the driver showed for certain that no motor is
                // connected: it did not pump any more either from where the signs began
                if (j.act == Activity::Dosing) refund(p, j.done_ul - j.sure_ul);
                j.done_ul = j.sure_ul;
                p.calib_pending = false;
            }
            if (fault) {
                p.st.retracted_mrev = j.retract_steps
                                          ? static_cast<uint16_t>(uint64_t(j.retract_mrev) * moved / j.retract_steps)
                                          : 0;
            } else {
                p.st.retracted_mrev = j.retract_mrev;
            }
            finish(i, fault, ms.fault);
            return;

        default:
            j = Job{};
            return;
    }
}

void task(void*) {
    esp_task_wdt_add(nullptr);
    while (true) {
        esp_task_wdt_reset();
        {
            Guard g;
            for (int i = 0; i < kN; ++i) tick_pump(i);
        }
        vTaskDelay(pdMS_TO_TICKS(kTickMs));
    }
}
}  // namespace

// ---------------------------------------------------------------------------
const char* activity_str(Activity a) {
    switch (a) {
        case Activity::Dosing: return "dosing";
        case Activity::Priming: return "priming";
        case Activity::Calibrating: return "calibrating";
        case Activity::Draining: return "draining";
        default: return "idle";
    }
}

const char* phase_str(Phase p) {
    switch (p) {
        case Phase::Unretract: return "unretract";
        case Phase::Main: return "main";
        case Phase::Retract: return "retract";
        default: return "none";
    }
}

const char* trigger_str(Trigger t) {
    switch (t) {
        case Trigger::Api: return "api";
        case Trigger::Schedule: return "schedule";
        case Trigger::Boost: return "boost";
        case Trigger::Mqtt: return "mqtt";
        default: return "manual";
    }
}

void set_start_guard(const char* (*guard)()) { s_guard = guard; }

esp_err_t init() {
    if (s_mx) return ESP_OK;
    s_mx = xSemaphoreCreateMutex();
    if (!s_mx) return ESP_ERR_NO_MEM;
    dosing_store::load_engineering(&s_eng);
    for (int i = 0; i < kN; ++i) {
        dosing_store::load_settings(i, &s_p[i].set);
        auto& set = s_p[i].set;
        if (set.speed_tier >= dose::kTiers) set.speed_tier = 1;
        if (set.mode > dose::Mode::Disabled) set.mode = dose::Mode::Disabled;
        if (!dose::valid_ul_per_rev(set.ul_per_rev)) {
            ESP_LOGW(TAG, "Pump %d: implausible calibration (%.1f ul/rev) dropped", i + 1, set.ul_per_rev);
            set.ul_per_rev = 0.0f;
        }
        if (!dosing_store::load_state(i, &s_p[i].st, &s_p[i].running, &s_p[i].alarm)) s_p[i].st = dose::PumpState{};
    }
    // the history is mounted before (main.cpp); nothing runs yet, so no lock
    const int64_t t0 = esp_timer_get_time();
    int doses = 0;
    const int known = restore_last_runs(&doses);
    ESP_LOGI(TAG, "Last run of %d and last dose of %d pumps from the history (%" PRId64 " ms)", known, doses,
             (esp_timer_get_time() - t0) / 1000);
    ESP_LOGI(TAG, "Ready: tiers %u/%u/%u rpm, retraction %u/1000 rev, calibration %" PRIu32 " ul", s_eng.tier_rpm[0],
             s_eng.tier_rpm[1], s_eng.tier_rpm[2], s_eng.retract_mrev, s_eng.calib_target_ul);
    if (xTaskCreate(task, kTask, 4096, nullptr, 6, nullptr) != pdPASS) return ESP_ERR_NO_MEM;
    return ESP_OK;
}

void settle_interrupted() {
    if (!s_mx) return;
    uint8_t cut = 0;
    {
        Guard g;
        for (int i = 0; i < kN; ++i) {
            Pump& p = s_p[i];
            const dose::RunningDose d = p.running;
            if (!d.ul || p.job.act != Activity::Idle) continue;
            cut |= static_cast<uint8_t>(1u << i);
            // it ended at the latest when it would have been done, and before this start
            const auto cfg = motion::config(i);
            const auto run = sched::run_params(p.set, s_eng, cfg.accel_or_default(), cfg.steps_per_rev());
            int64_t end = d.timed ? int64_t(p.st.last_end) + sched::run_seconds(d.ul, run) : INT64_MAX;
            if (time_valid()) end = std::min(end, now_utc() - esp_timer_get_time() / 1000000);
            if (end == INT64_MAX) end = 0;  // no valid clock, neither then nor now
            const bool known = d.trigger <= static_cast<uint8_t>(Trigger::Mqtt);
            const auto trigger = known ? static_cast<Trigger>(d.trigger) : Trigger::Manual;
            const int32_t empty = p.set.capacity_ul && p.st.remaining_ul < 0 ? history::kDoseFromEmpty : 0;
            log_event(history::Kind::Dose, i, trigger, "interrupted", d.ul, d.ul, empty, static_cast<uint32_t>(end));
            ESP_LOGW(TAG, "Pump %d: the device went off during a dose of %" PRIu32 " ul, counted in full", i + 1,
                     d.ul);
            raise_alarm(p, "interrupted");
            p.last_result = "interrupted";
            p.last_fault = nullptr;
            p.last_act = Activity::Dosing;
            p.last_target = p.last_done = d.ul;
            p.last_at = end;
            if (end) {
                p.last_dose_at = end;
                p.st.last_end = static_cast<uint32_t>(end);
            }
            p.running = {};
        }
    }
    if (!cut) return;
    history::flush(1000);  // the entries first: a power cut right now would lose them otherwise
    Guard g;
    for (int i = 0; i < kN; ++i)
        if (cut >> i & 1) save(i);
}

bool copy_state() {
    if (!s_mx) return false;
    Guard g;
    bool behind = false;
    for (int i = 0; i < kN; ++i) behind |= dosing_store::copy_state(i);
    return behind;
}

uint32_t room_beside(int pump, int64_t at, const dose::HourAmounts& planned) {
    if (!valid_pump(pump)) return 0;
    Guard g;
    const Pump& p = s_p[pump];
    if (!p.set.daily_limit_ul) return UINT32_MAX;
    const int64_t day = local_midnight(at);
    return dose::room_beside(p.st.ledger, s_eng.limit_mode, p.set.daily_limit_ul, dose::ledger_hour(at, day),
                             dose::ledger_hour(day, day), dose::ledger_hour(local_midnight(at, 1), day), planned);
}

const char* dose(int pump, uint32_t ul, Trigger trigger, int tier, int64_t* retry_at, int* lock_pump,
                 bool override_lock) {
    if (!valid_pump(pump)) return "invalid_param";
    Guard g;
    Pump& p = s_p[pump];
    if (const char* e = precheck(pump)) return e;
    if ((trigger == Trigger::Schedule || trigger == Trigger::Boost) && p.set.mode != dose::Mode::Auto)
        return "pump_manual_only";
    // Lock times: the doses of the other pumps, without a valid clock only running ones
    const bool clock = time_valid();
    const int64_t start = clock ? now_utc() : 0;
    if (clock) settle_clock(start);
    int64_t last_end[kN];
    bool running[kN];
    for (int q = 0; q < kN; ++q) {
        last_end[q] = clock ? s_p[q].st.last_end : 0;
        running[q] = s_p[q].job.act == Activity::Dosing;
    }
    int by = -1;
    const int64_t until = sched::lock_until(s_locks, pump, last_end, running, start, &by);
    const bool locked = until > start;
    if (locked && !override_lock) {
        if (retry_at) *retry_at = until;
        if (lock_pump) *lock_pump = by;
        return "collision_lock";
    }
    if (p.set.daily_limit_ul && !time_valid()) return "time_invalid";  // limit cannot be checked
    if (const char* e = dose::check_dose(ul, p.set, s_eng, p.st, used_today(p))) return e;
    const uint32_t spr = motion::config(pump).steps_per_rev();
    const uint32_t steps = dose::ul_to_steps(ul, dose::ul_per_rev(p.set), spr);
    if (!steps) return "dose_too_small";
    // the scheduler tries again every second: nothing to book and save then
    if (!motion::status(pump).configured) return "driver_unavailable";

    // Book in full and save before the motor turns
    const dose::PumpState before = p.st;
    const int64_t now = now_utc();
    const bool ledger = time_valid();  // without a time no assignment to a day is possible
    const uint32_t hour = ledger ? dose::ledger_hour(now, local_midnight(now)) : 0;
    if (ledger) p.st.ledger.add(hour, ul);
    const bool ctr = p.set.capacity_ul != 0;
    if (ctr) dose::take_dose(p.st, ul);
    p.st.total_ul += ul;
    p.st.retracted_mrev = 0;  // will be compensated right away
    p.running = {ul, static_cast<uint8_t>(trigger), ledger};
    if (ledger) p.st.last_end = static_cast<uint32_t>(now);  // its start, until its end is known
    save(pump);

    const char* err = begin(pump, Activity::Dosing, steps, tier, before.retracted_mrev);
    if (err) {
        p.st = before;
        p.running = {};
        save(pump);
        return err;
    }
    Job& j = p.job;
    j.trigger = trigger;
    j.target_ul = ul;
    j.booked_hour = hour;
    j.booked_ul = ul;
    j.ctr = ctr;
    j.ctr_before = before.remaining_ul;
    j.empty_before = before.empty_doses;
    j.booked_ledger = ledger;
    j.lock_over = locked && by >= 0 ? static_cast<uint8_t>(by + 1) : 0;
    ESP_LOGI(TAG, "Pump %d: dose %" PRIu32 " ul (%s) = %" PRIu32 " steps at %" PRIu32 " steps/s", pump + 1, ul,
             trigger_str(trigger), steps, j.sps);
    if (j.lock_over) ESP_LOGW(TAG, "Pump %d: lock time to pump %u passed over", pump + 1, j.lock_over);
    return nullptr;
}

namespace {
// The tube moves on, so nothing is retracted any more. Saved at once: after a power cut during the
// run the next dose would make up for a retraction that is long gone.
void drop_retraction(int i) {
    Pump& p = s_p[i];
    if (!p.st.retracted_mrev) return;
    p.st.retracted_mrev = 0;
    save(i);
}

// Priming or draining: runs at the pump's speed as long as the heartbeat arrives
const char* hold_start(int pump, Activity act) {
    if (!valid_pump(pump)) return "invalid_param";
    Guard g;
    Pump& p = s_p[pump];
    if (p.job.act == act) {  // repeated start = heartbeat
        p.job.last_beat_us = esp_timer_get_time();
        return nullptr;
    }
    if (const char* e = precheck(pump)) return e;
    const uint32_t sps = tier_sps(p, motion::config(pump), kPumpTier);
    // Enough steps for the maximum duration; stopped via heartbeat/timeout
    const uint64_t steps = uint64_t(sps) * (s_eng.prime_max_s + 5);
    // The tube gets filled or drained anyway: no retraction compensation needed
    const char* err = begin(pump, act, steps > 0x7FFFFFFF ? 0x7FFFFFFF : uint32_t(steps), kPumpTier, 0);
    if (err) return err;
    drop_retraction(pump);
    const int64_t now = esp_timer_get_time();
    p.job.prime_start_us = now;
    p.job.last_beat_us = now;
    ESP_LOGI(TAG, "Pump %d: %s started", pump + 1, activity_str(act));
    return nullptr;
}

// Heartbeat and stop act on the activity they are meant for only: a beat or
// stop of priming leaves draining alone, and the other way round
const char* not_held(Activity act) { return act == Activity::Draining ? "not_draining" : "not_priming"; }

const char* hold_beat(int pump, Activity act) {
    if (!valid_pump(pump)) return "invalid_param";
    Guard g;
    Job& j = s_p[pump].job;
    if (j.act != act || j.stopping) return not_held(act);
    j.last_beat_us = esp_timer_get_time();
    return nullptr;
}

const char* hold_stop(int pump, Activity act) {
    if (!valid_pump(pump)) return "invalid_param";
    Guard g;
    Job& j = s_p[pump].job;
    if (j.act != act) return not_held(act);
    j.stop_req = true;
    return nullptr;
}
}  // namespace

const char* prime_start(int pump) { return hold_start(pump, Activity::Priming); }
const char* prime_beat(int pump) { return hold_beat(pump, Activity::Priming); }
const char* prime_stop(int pump) { return hold_stop(pump, Activity::Priming); }

const char* drain_start(int pump) { return hold_start(pump, Activity::Draining); }
const char* drain_beat(int pump) { return hold_beat(pump, Activity::Draining); }
const char* drain_stop(int pump) { return hold_stop(pump, Activity::Draining); }

const char* calibrate_start(int pump, uint32_t target_ul) {
    if (!valid_pump(pump)) return "invalid_param";
    Guard g;
    Pump& p = s_p[pump];
    if (const char* e = precheck(pump)) return e;
    if (!target_ul) target_ul = s_eng.calib_target_ul;
    if (target_ul < 1000 || target_ul > 200000) return "invalid_param";
    const uint32_t spr = motion::config(pump).steps_per_rev();
    const uint32_t steps = dose::ul_to_steps(target_ul, dose::ul_per_rev(p.set), spr);
    p.calib_pending = false;
    const char* err = begin(pump, Activity::Calibrating, steps, kPumpTier, p.st.retracted_mrev);
    if (err) return err;
    drop_retraction(pump);
    p.job.target_ul = target_ul;
    ESP_LOGI(TAG, "Pump %d: calibration run %" PRIu32 " ul = %" PRIu32 " steps", pump + 1, target_ul, steps);
    return nullptr;
}

const char* calibrate_apply(int pump, uint32_t measured_ul) {
    if (!valid_pump(pump)) return "invalid_param";
    Guard g;
    Pump& p = s_p[pump];
    if (!p.calib_pending) return "no_calibration_run";
    // a running dose is booked from the container: stopping it would put back the measured amount too
    if (p.job.act != Activity::Idle) return "pump_busy";
    const auto r = dose::calibrate(p.calib_steps, p.calib_spr, measured_ul);
    if (!r.ok) return r.error;
    dose::PumpSettings set = p.set;
    set.ul_per_rev = r.ul_per_rev;
    set.calibrated_at = time_valid() ? now_utc() : 0;
    if (!take_over(pump, set)) return "storage_error";
    p.calib_pending = false;
    // The collected amount is missing from the container
    if (p.set.capacity_ul) dose::take_aside(p.st, measured_ul);
    if (p.set.capacity_ul || (p.st.flags & dose::kTubeChanged)) {
        p.st.flags &= static_cast<uint8_t>(~dose::kTubeChanged);
        save(pump);
    }
    log_setting(history::Kind::Calibration, pump, "set", p.calib_target, measured_ul,
                static_cast<int32_t>(r.ul_per_rev * 1000.0f + 0.5f));
    ESP_LOGI(TAG, "Pump %d: calibrated %.1f ul/rev (%.2f ml/min at %u rpm)", pump + 1, r.ul_per_rev,
             dose::flow_ml_min(s_eng.tier_rpm[p.set.speed_tier], r.ul_per_rev), s_eng.tier_rpm[p.set.speed_tier]);
    return nullptr;
}

void calibrate_cancel(int pump) {
    if (!valid_pump(pump)) return;
    Guard g;
    s_p[pump].calib_pending = false;
}

void stop(int pump) {
    if (!valid_pump(pump)) return;
    Guard g;
    s_p[pump].job.stop_req = true;
}

void stop_all() {
    for (int i = 0; i < kN; ++i) stop(i);
}

namespace {
// The groups of settings that differ (history::Changed bits; the mode has its own event)
int32_t settings_changes(const dose::PumpSettings& a, const dose::PumpSettings& b) {
    int32_t m = 0;
    if (std::strcmp(a.name, b.name) != 0) m |= history::kChName;
    if (a.speed_tier != b.speed_tier) m |= history::kChSpeed;
    if (a.retract_mrev != b.retract_mrev) m |= history::kChRetract;
    if (a.daily_limit_ul != b.daily_limit_ul) m |= history::kChDailyLimit;
    if (a.capacity_ul != b.capacity_ul) m |= history::kChContainer;
    if (a.warn_days != b.warn_days || a.low_days != b.low_days) m |= history::kChThresholds;
    if (a.ul_per_rev != b.ul_per_rev) m |= history::kChCalibration;
    if (a.recal_months != b.recal_months) m |= history::kChReminder;
    if (a.on_empty != b.on_empty) m |= history::kChOnEmpty;
    return m;
}

// set_pump_config() with the Guard held: between two moves of a job the motor
// stands still, so only the job tells that the pump is busy
const char* apply_config(int i, const motion::PumpConfig& cfg, esp_err_t* driver_err) {
    if (s_p[i].job.act != Activity::Idle) return "pump_busy";
    const auto old = motion::config(i);
    const esp_err_t err = motion::set_config(i, cfg);
    if (err == ESP_ERR_INVALID_ARG) return "invalid_param";
    if (err == ESP_ERR_INVALID_STATE) return "pump_busy";  // a raw move of the engineering page
    if (hwconfig::save_pump(i, cfg) != ESP_OK) {
        motion::set_config(i, old);  // otherwise it would go back unnoticed at the next start
        return "storage_error";
    }
    if (driver_err) *driver_err = err;
    return nullptr;
}
}  // namespace

const char* set_settings(int pump, const dose::PumpSettings& s, history::Source source, Direction dir) {
    if (!valid_pump(pump)) return "invalid_param";
    if (s.speed_tier >= dose::kTiers || s.retract_mrev < -1 || s.retract_mrev > 2000 ||
        s.daily_limit_ul > 10000000 || s.capacity_ul > dose::kMaxContainerUl || !dose::valid_ul_per_rev(s.ul_per_rev) ||
        s.mode > dose::Mode::Disabled || s.on_empty > dose::OnEmpty::Pause || s.warn_days > 60 || s.low_days > 60 || s.recal_months > dose::kMaxRecalMonths ||
        dir > Direction::Ccw)
        return "invalid_param";
    Guard g;
    Pump& p = s_p[pump];
    if (!dose::thresholds_ok(p.set, s, s_eng)) return "invalid_param";
    // the direction first: the settings follow only when it is in effect
    int32_t turned = 0;  // its history bits
    if (dir != Direction::Keep) {
        auto cfg = motion::config(pump);
        const bool ccw = dir == Direction::Ccw;
        if (cfg.driver.invert != ccw) {
            cfg.driver.invert = ccw;
            if (const char* e = apply_config(pump, cfg, nullptr)) return e;
            turned = history::kChDirection | (ccw ? int32_t(history::kChNowCcw) : 0);
        }
    }
    const dose::PumpSettings before = p.set;
    dose::PumpSettings set = s;
    set.name[sizeof(set.name) - 1] = 0;
    const bool saved = take_over(pump, set);
    // "off" also ends what runs now, softly like a stop
    if (before.mode != dose::Mode::Disabled && p.set.mode == dose::Mode::Disabled) p.job.stop_req = true;
    if (source != history::Source::None) {
        if (before.mode != p.set.mode)
            history::note(history::Kind::Mode, pump, source, "set", 0, 0, static_cast<int32_t>(p.set.mode));
        const int32_t changed = settings_changes(before, p.set) | turned;
        if (changed) history::note(history::Kind::Settings, pump, source, "set", 0, 0, changed);
    }
    return saved ? nullptr : "storage_error";
}

const char* set_automatic(int pump, bool on, history::Source source) {
    if (!valid_pump(pump)) return "invalid_param";
    Guard g;
    dose::PumpSettings s = s_p[pump].set;
    if (s.mode == dose::Mode::Disabled) return "pump_disabled";
    const dose::Mode mode = on ? dose::Mode::Auto : dose::Mode::ManualOnly;
    if (s.mode == mode) return nullptr;
    s.mode = mode;
    if (!take_over(pump, s)) return "storage_error";
    history::note(history::Kind::Mode, pump, source, "set", 0, 0, static_cast<int32_t>(mode));
    return nullptr;
}

const char* set_pump_config(int pump, const motion::PumpConfig& cfg, esp_err_t* driver_err) {
    if (!valid_pump(pump)) return "invalid_param";
    Guard g;
    return apply_config(pump, cfg, driver_err);
}

void set_locks(const sched::Locks& l) {
    if (!s_mx) return;
    Guard g;
    s_locks = l;
}

sched::RunParams run_params(int pump) {
    if (!valid_pump(pump)) return {};
    Guard g;
    const auto cfg = motion::config(pump);
    return sched::run_params(s_p[pump].set, s_eng, cfg.accel_or_default(), cfg.steps_per_rev());
}

const char* set_engineering(const dose::Engineering& e) {
    if (dose::validate(e, kMaxRpm)) return "invalid_param";
    Guard g;
    if (dosing_store::save_engineering(e) != ESP_OK) return "storage_error";
    s_eng = e;
    return nullptr;
}

const char* set_container(int pump, int64_t remaining_ul, int64_t capacity_ul) {
    if (!valid_pump(pump)) return "invalid_param";
    Guard g;
    Pump& p = s_p[pump];
    if (p.job.act != Activity::Idle) return "pump_busy";
    const int64_t cap = capacity_ul >= 0 ? capacity_ul : p.set.capacity_ul;
    if (cap < 0 || cap > dose::kMaxContainerUl) return "invalid_param";
    // at most the container, or 100 l while it is not tracked (the state holds an int32_t)
    if (remaining_ul > (cap ? cap : int64_t(dose::kMaxContainerUl))) return "invalid_param";
    if (capacity_ul >= 0 && static_cast<uint32_t>(capacity_ul) != p.set.capacity_ul) {
        dose::PumpSettings set = p.set;
        set.capacity_ul = static_cast<uint32_t>(capacity_ul);
        if (!take_over(pump, set)) return "storage_error";
    }
    // the amount since empty goes into the history entry; a new amount starts the count again
    const uint32_t since_empty = dose::since_empty_ul(p.st);
    if (remaining_ul >= 0) dose::refill(p.st, static_cast<int32_t>(remaining_ul));
    else if (capacity_ul >= 0) dose::refill(p.st, static_cast<int32_t>(cap));  // new container: full
    save(pump);
    log_setting(history::Kind::Container, pump, remaining_ul < 0 ? "refilled" : "set", p.set.capacity_ul,
                since_empty, p.st.remaining_ul);
    ESP_LOGI(TAG, "Pump %d: container %" PRId32 " of %" PRIu32 " ul", pump + 1, p.st.remaining_ul, p.set.capacity_ul);
    return nullptr;
}

void count_missed(int pump, uint32_t ul) {
    if (!valid_pump(pump)) return;
    Guard g;
    Pump& p = s_p[pump];
    if (!p.set.capacity_ul) return;
    dose::take_dose(p.st, ul);
    save(pump);
}

void set_dose_alarm(int pump, const char* reason) {
    if (!valid_pump(pump)) return;
    Guard g;
    if (raise_alarm(s_p[pump], reason)) save(pump);
}

void clear_dose_alarm(int pump) {
    if (!valid_pump(pump)) return;
    Guard g;
    if (std::exchange(s_p[pump].alarm, uint8_t{0})) save(pump);
}

uint32_t take_undosed(int pump) {
    if (!valid_pump(pump)) return 0;
    Guard g;
    return std::exchange(s_p[pump].undosed, 0);
}

bool driver_silent(int pump) {
    return hwconfig::fitted(pump) && motion::status(pump).silent_ms >= alarms::kDriverSilentS * 1000;
}

void clear_today() {
    if (!s_mx) return;
    Guard g;
    for (int i = 0; i < kN; ++i) {
        Pump& p = s_p[i];
        p.st.ledger.clear();
        save(i);
    }
    ESP_LOGW(TAG, "Amounts of today cleared");
}

const char* set_tube_hours(int pump, uint32_t hours) {
    if (!valid_pump(pump) || hours > dose::kMaxTubeHours) return "invalid_param";
    Guard g;
    s_p[pump].st.tube_ms = uint64_t(hours) * 3600000ULL;
    if (hours == 0) s_p[pump].st.flags |= dose::kTubeChanged;  // a new tube: calibrate again
    save(pump);
    log_setting(history::Kind::Tube, pump, "set", 0, 0, static_cast<int32_t>(hours));
    return nullptr;
}

dose::Engineering engineering() {
    Guard g;
    return s_eng;
}

dose::PumpSettings settings(int pump) {
    if (!valid_pump(pump)) return {};
    Guard g;
    return s_p[pump].set;
}

Status status(int pump) {
    Status s{};
    if (!valid_pump(pump)) return s;
    Guard g;
    const Pump& p = s_p[pump];
    const Job& j = p.job;
    s.activity = j.act;
    s.phase = j.phase;
    s.trigger = j.trigger;
    s.target_ul = j.target_ul;
    s.steps_per_rev = motion::config(pump).steps_per_rev();
    if (j.act != Activity::Idle) {
        s.rpm = j.spr ? j.sps * 60.0f / j.spr : 0.0f;
        if (j.phase == Phase::Main)
            s.done_ul = dose::steps_to_ul(motion::status(pump).position, dose::ul_per_rev(p.set), j.spr);
        else if (j.phase == Phase::Retract)
            s.done_ul = j.done_ul;
        if (held(j.act)) s.prime_ms = uint32_t((esp_timer_get_time() - j.prime_start_us) / 1000);
    }
    s.last_result = p.last_result;
    s.last_fault = p.last_fault;
    s.last_activity = p.last_act;
    s.last_target_ul = p.last_target;
    s.last_done_ul = p.last_done;
    s.last_at = p.last_at;
    s.last_dose_at = p.last_dose_at;
    s.dose_alarm = alarm_reason(p);
    s.calib_pending = p.calib_pending;
    s.calib_steps = p.calib_steps;
    s.calib_target_ul = p.calib_target;
    // a running dose counts at its end (see Status): until then without its booking
    const uint32_t running = j.act == Activity::Dosing ? j.booked_ul : 0;
    dose::Ledger ledger = p.st.ledger;
    if (running && j.booked_ledger) ledger.subtract(j.booked_hour, running);
    s.used_today_ul = used_in_window(ledger);
    s.total_ul = p.st.total_ul > running ? p.st.total_ul - running : 0;
    s.time_valid = time_valid();
    s.state = p.st;
    s.settings = p.set;
    return s;
}

bool busy() {
    if (!s_mx) return false;
    Guard g;
    for (const auto& p : s_p)
        if (p.job.act != Activity::Idle) return true;
    return false;
}

Hold::Hold() {
    if (!s_mx) return;
    Guard g;
    for (const auto& p : s_p)
        if (p.job.act != Activity::Idle) return;
    if (s_hold) return;
    s_hold = held_ = true;
}

Hold::~Hold() {
    if (!held_) return;
    Guard g;
    s_hold = false;
}

bool service() {
    if (!s_mx) return false;
    Guard g;
    for (const auto& p : s_p)
        if (held(p.job.act) || p.job.act == Activity::Calibrating) return true;
    return false;
}

}  // namespace doser::dosing
