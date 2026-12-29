// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

#include "doser/dosing_api.h"

#include <cstdint>
#include <cstdio>
#include <cstring>

#include "doser/dosing.h"
#include "doser/event_source.h"
#include "doser/hwconfig.h"
#include "doser/motion.h"
#include "doser/schedule_api.h"
#include "doser/schedule_json.h"
#include "doser/scheduler.h"
#include "esp_log.h"
#include "lgal/http.h"
#include "lgal/json.h"
#include "lgal/timesync.h"
#include "lgal/ws.h"

namespace doser::dosing_api {

namespace {
using lgal::Json;
using lgal::JsonValue;
namespace http = lgal::http;

struct ErrInfo {
    const char* code;
    const char* status;
    const char* message;
};

constexpr ErrInfo kErrors[] = {
    {"invalid_param", "400 Bad Request", "Invalid parameter"},
    {"dose_too_small", "400 Bad Request", "Dose below the minimum"},
    {"dose_too_large", "400 Bad Request", "Dose too large"},
    {"measured_out_of_range", "400 Bad Request", "Measured volume is implausible (0.25x..4x nominal)"},
    {"no_steps", "400 Bad Request", "Calibration run has no steps"},
    {"pump_busy", "409 Conflict", "Pump is busy"},
    {"pump_disabled", "409 Conflict", "Pump is disabled"},
    {"pump_not_fitted", "409 Conflict", "Pump is not fitted"},
    {"pump_manual_only", "409 Conflict", "Pump is set to manual only"},
    {"locked", "409 Conflict", "Pumps are locked (update or restart in progress)"},
    {"supply_missing", "409 Conflict", "No 24 V supply"},
    {"supply_low", "409 Conflict", "24 V supply too low"},
    {"daily_limit", "409 Conflict", "Daily limit would be exceeded"},
    {"container_empty", "409 Conflict", "Container empty and the pump pauses then - refill it first"},
    {"time_invalid", "409 Conflict", "No valid time - daily limit cannot be checked"},
    {"driver_unavailable", "409 Conflict", "Driver not reachable or not configured"},
    {"speed_out_of_range", "400 Bad Request", "Speed out of range"},
    {"not_priming", "409 Conflict", "Pump is not priming"},
    {"not_draining", "409 Conflict", "Pump is not draining"},
    {"no_calibration_run", "409 Conflict", "No finished calibration run"},
    {"collision_lock", "409 Conflict", "Lock time to another pump is running"},
    {"queue_full", "409 Conflict", "A dose is already waiting for the lock time to end"},
    {"storage_error", "500 Internal Server Error", "Could not save"},
    {"internal_error", "500 Internal Server Error", "Internal error"},
};

esp_err_t fail(httpd_req_t* req, const char* code, const char* detail = nullptr) {
    for (const auto& e : kErrors) {
        if (std::strcmp(e.code, code) == 0)
            return http::send_error(req, e.status, code, detail ? detail : e.message);
    }
    return http::send_error(req, "500 Internal Server Error", code, detail ? detail : code);
}

esp_err_t ok(httpd_req_t* req) { return http::send_json(req, "{\"status\":\"ok\"}"); }

int pump_arg(httpd_req_t* req) {
    int64_t p = 0;
    if (!http::query_int(req, "pump", &p) || p < 1 || p > kMaxPumps) return -1;
    return static_cast<int>(p - 1);
}

// Whether the request names a speed tier. Only a manual dose takes one, as in the web UI;
// filling, emptying and calibrating run at the pump's speed and refuse it.
bool has_tier(httpd_req_t* req) { return http::query_has(req, "tier"); }

double ml(int64_t ul) { return ul / 1000.0; }

// UTC, 0 without a valid time
int64_t now_utc() {
    const auto ts = lgal::timesync::status();
    return ts.valid ? ts.utc : 0;
}

void write_pump(Json& j, int i) {
    const auto s = dosing::status(i);
    const auto& set = s.settings;
    const auto& st = s.state;
    const auto eng = dosing::engineering();
    const float upr = dose::ul_per_rev(set);
    const uint16_t rmrev = dose::retract_mrev(set, eng);

    j.obj()
        .kv("pump", i + 1)
        .kv("fitted", hwconfig::fitted(i))
        .kv("name", set.name)
        .kv("mode", dose::mode_str(set.mode))
        .kv("direction", motion::config(i).driver.invert ? "ccw" : "cw")
        .kv("activity", dosing::activity_str(s.activity))
        .kv("phase", dosing::phase_str(s.phase));
    if (s.activity != dosing::Activity::Idle) {
        j.kv("trigger", dosing::trigger_str(s.trigger))
            .kv("target_ml", ml(s.target_ul), 3)
            .kv("done_ml", ml(s.done_ul), 3)
            .kv("rpm", static_cast<double>(s.rpm), 1);
        if (s.activity == dosing::Activity::Priming || s.activity == dosing::Activity::Draining)
            j.kv("prime_s", s.prime_ms / 1000.0, 1);
    }
    j.obj("last");
    if (s.last_result) {
        j.kv("result", s.last_result)
            .kv("activity", dosing::activity_str(s.last_activity))
            .kv("target_ml", ml(s.last_target_ul), 3)
            .kv("done_ml", ml(s.last_done_ul), 3)
            .kv("at", s.last_at);
        if (s.last_fault) j.kv("fault", s.last_fault);
    }
    j.end();

    j.obj("calibration")
        .kv("calibrated", set.ul_per_rev > 0.0f)
        .kv("ml_per_rev", upr / 1000.0, 4)
        .kv("steps_per_ml", s.steps_per_rev ? s.steps_per_rev * 1000.0 / upr : 0.0, 1)
        .kv("calibrated_at", set.calibrated_at)
        .kv("remind_months", static_cast<int>(set.recal_months))
        .kv("due", dose::calibration_due(set, now_utc()))
        .kv("tube_changed", (s.state.flags & dose::kTubeChanged) != 0)  // calibrate again
        .kv("target_ml", ml(eng.calib_target_ul), 1)  // amount of a calibration run without ml=
        .kv("pending", s.calib_pending);
    if (s.calib_pending) j.kv("pending_steps", s.calib_steps).kv("pending_target_ml", ml(s.calib_target_ul), 3);
    j.end();

    j.obj("speed").kv("tier", static_cast<int>(set.speed_tier)).arr("tiers");
    for (int t = 0; t < dose::kTiers; ++t)
        j.obj().kv("rpm", eng.tier_rpm[t]).kv("ml_min", static_cast<double>(dose::flow_ml_min(eng.tier_rpm[t], upr)), 1).end();
    j.end().end();

    // setting: off (factory default) | global (engineering value) | own
    j.obj("retract")
        .kv("setting", set.retract_mrev < 0 ? "global" : set.retract_mrev == 0 ? "off" : "own")
        .kv("global_rev", eng.retract_mrev / 1000.0, 3)
        .kv("rev", rmrev / 1000.0, 3)
        .kv("ml", rmrev * upr / 1.0e6, 3)
        .kv("steps", dose::mrev_to_steps(rmrev, s.steps_per_rev))
        .kv("pending_rev", st.retracted_mrev / 1000.0, 3)
        .end();

    j.obj("daily")
        .kv("limit_ml", ml(set.daily_limit_ul), 3)
        .kv("used_ml", ml(s.used_today_ul), 3)
        .kv("mode", dose::limit_mode_str(eng.limit_mode))
        .kv("time_valid", s.time_valid)
        .end();

    const int32_t rem = st.remaining_ul > 0 ? st.remaining_ul : 0;
    j.obj("container").kv("tracked", set.capacity_ul > 0).kv("capacity_ml", ml(set.capacity_ul), 2).kv("remaining_ml", ml(rem), 2);
    if (set.capacity_ul) j.kv("percent", 100.0 * rem / set.capacity_ul, 1);
    // dosed (or skipped while paused) since the container was empty, until it is refilled
    j.kv("since_empty_ml", ml(dose::since_empty_ul(st)), 2).kv("since_empty_doses", static_cast<int>(st.empty_doses));
    j.kv("on_empty", dose::on_empty_str(set.on_empty));
    // thresholds in effect; own_* = 0: engineering default
    j.kv("warn_days", dose::warn_days(set, eng)).kv("low_days", dose::low_days(set, eng));
    j.kv("own_warn_days", set.warn_days).kv("own_low_days", set.low_days).end();

    const double tube_h = st.tube_ms / 3.6e6;
    j.obj("tube")
        .kv("hours", tube_h, 2)
        .kv("limit_h", eng.tube_life_h)
        .kv("percent", 100.0 * tube_h / eng.tube_life_h, 1)
        .end();

    j.kv("total_ml", ml(static_cast<int64_t>(s.total_ul)), 3);  // a running dose at its end
    j.end();
}

esp_err_t get_pumps(httpd_req_t* req) {
    if (!http::authorize(req)) return ESP_OK;
    Json j;
    j.obj().arr("pumps");
    for (int i = 0; i < kMaxPumps; ++i) write_pump(j, i);
    j.end().end();
    return http::send_json(req, j.c_str());
}

esp_err_t post_dose(httpd_req_t* req) {
    if (!http::authorize(req)) return ESP_OK;
    const int p = pump_arg(req);
    int64_t ul = 0;
    if (p < 0) return fail(req, "invalid_param", "pump=1..5 required");
    if (!http::query_decimal(req, "ml", 1000, &ul) || ul <= 0 || ul > dose::kMaxDoseUl)
        return fail(req, "invalid_param", "ml required");
    int tier = -1;  // none given: the pump's speed
    if (!http::optional_int(req, "tier", 0, dose::kTiers - 1, &tier)) return ESP_OK;
    // Through the scheduler: lock-time policy (reject, queue or ask) applies. With the policy
    // "ask" the caller chooses: lock=queue (wait for the end) or lock=override (dose anyway).
    auto choice = scheduler::LockChoice::Policy;
    const auto parse_lock = [&choice](const char* v) {
        if (!std::strcmp(v, "queue")) choice = scheduler::LockChoice::Queue;
        else if (!std::strcmp(v, "override")) choice = scheduler::LockChoice::Override;
        else return false;
        return true;
    };
    if (!http::optional_word(req, "lock", "lock=queue|override", parse_lock)) return ESP_OK;
    if (choice != scheduler::LockChoice::Policy && scheduler::locks().manual != sched::ManualDuringLock::Ask)
        return fail(req, "invalid_param", "lock= only with the lock-time policy ask");
    int64_t retry_at = 0;
    bool queued = false;
    int lock_pump = -1;
    const char* e = scheduler::manual_dose(p, static_cast<uint32_t>(ul), trigger_of(req), tier, &retry_at,
                                           &queued, choice, &lock_pump);
    if (e && !std::strcmp(e, "collision_lock")) {
        Json j;
        j.obj().obj("error").kv("code", e).kv("message", "Lock time to another pump is running");
        // "ask": the caller may choose with lock=queue|override; "pump": the pump holding the lock
        j.kv("ask", scheduler::locks().manual == sched::ManualDuringLock::Ask);
        if (lock_pump >= 0) j.kv("pump", lock_pump + 1);
        else j.null("pump");
        if (retry_at == INT64_MAX || retry_at <= 0) {
            j.null("retry_at").null("retry_local");  // other pump still running
        } else {
            char loc[17];
            sched_json::fmt_local(scheduler::to_local(retry_at), loc);
            j.kv("retry_at", retry_at).kv("retry_local", loc);
        }
        j.end().end();
        return http::send_json(req, j.c_str(), "409 Conflict");
    }
    if (e) return fail(req, e);
    if (queued) return http::send_json(req, "{\"status\":\"queued\"}", "202 Accepted");
    return http::send_json(req, "{\"status\":\"dosing\"}");
}

esp_err_t post_stop(httpd_req_t* req) {
    if (!http::authorize(req)) return ESP_OK;
    int64_t p = 0;
    if (!http::query_int(req, "pump", &p) || p < 1 || p > kMaxPumps) return fail(req, "invalid_param", "pump=1..5");
    scheduler::cancel_queued(static_cast<int>(p - 1));
    dosing::stop(static_cast<int>(p - 1));
    return http::send_json(req, "{\"status\":\"stopping\"}");
}

// Heartbeat and stop of priming or draining: each acts on its own activity only
const char* hold_beat(int p, bool drain) { return drain ? dosing::drain_beat(p) : dosing::prime_beat(p); }
const char* hold_stop(int p, bool drain) { return drain ? dosing::drain_stop(p) : dosing::prime_stop(p); }

// Priming or draining (hold to run)
esp_err_t post_hold(httpd_req_t* req, bool drain) {
    if (!http::authorize(req)) return ESP_OK;
    const int p = pump_arg(req);
    char action[8];
    if (p < 0) return fail(req, "invalid_param", "pump=1..5 required");
    if (!http::query_str(req, "action", action, sizeof(action))) action[0] = '\0';  // refused below
    if (has_tier(req)) return fail(req, "invalid_param", "no tier: runs at the pump's speed");
    const char* e = nullptr;
    if (!std::strcmp(action, "start")) e = drain ? dosing::drain_start(p) : dosing::prime_start(p);
    else if (!std::strcmp(action, "beat")) e = hold_beat(p, drain);
    // Ends priming (or draining on its route) only: when the device has ended it already
    // (heartbeat, maximum duration), a scheduled dose or the other one may have started in its
    // place and must keep running. Nothing to stop = ok.
    else if (!std::strcmp(action, "stop")) hold_stop(p, drain);
    else return fail(req, "invalid_param", "action=start|beat|stop");
    return e ? fail(req, e) : ok(req);
}

esp_err_t post_prime(httpd_req_t* req) { return post_hold(req, false); }

esp_err_t post_drain(httpd_req_t* req) { return post_hold(req, true); }

esp_err_t post_calibrate(httpd_req_t* req) {
    if (!http::authorize(req)) return ESP_OK;
    const int p = pump_arg(req);
    char action[8];
    if (p < 0) return fail(req, "invalid_param", "pump=1..5 required");
    if (!http::query_str(req, "action", action, sizeof(action))) action[0] = '\0';  // refused below
    if (has_tier(req)) return fail(req, "invalid_param", "no tier: runs at the pump's speed");
    const char* e = nullptr;
    int64_t ul = 0;
    if (!std::strcmp(action, "start")) {
        if (!http::optional_decimal(req, "ml", 1000, 1000, 200000, &ul)) return ESP_OK;
        e = dosing::calibrate_start(p, static_cast<uint32_t>(ul));  // 0: the amount of the engineering area
    } else if (!std::strcmp(action, "apply")) {
        if (!http::query_decimal(req, "measured_ml", 1000, &ul) || ul <= 0 || ul > 1000000)
            return fail(req, "invalid_param", "measured_ml required");
        e = dosing::calibrate_apply(p, static_cast<uint32_t>(ul));
    } else if (!std::strcmp(action, "cancel")) {
        dosing::calibrate_cancel(p);
    } else {
        return fail(req, "invalid_param", "action=start|apply|cancel");
    }
    return e ? fail(req, e) : ok(req);
}

esp_err_t post_settings(httpd_req_t* req) {
    if (!http::authorize(req)) return ESP_OK;
    const int p = pump_arg(req);
    if (p < 0) return fail(req, "invalid_param", "pump=1..5 required");
    auto s = dosing::settings(p);
    if (!http::optional_str(req, "name", s.name, sizeof(s.name), nullptr, "name: max. 23 bytes")) return ESP_OK;
    if (!http::optional_word(req, "mode", "mode=auto|manual_only|disabled",
                             [&s](const char* v) { return dose::parse_mode(v, &s.mode); }))
        return ESP_OK;
    const auto parse_retract = [req, &s](const char* v) {
        int64_t mrev = 0;
        if (!std::strcmp(v, "global")) mrev = -1;
        else if (std::strcmp(v, "off") != 0 &&
                 (!http::query_decimal(req, "retract_rev", 1000, &mrev) || mrev < 0 || mrev > 2000))
            return false;
        s.retract_mrev = static_cast<int16_t>(mrev);
        return true;
    };
    if (!http::optional_word(req, "retract_rev", "retract_rev=0..2|off|global", parse_retract)) return ESP_OK;
    if (!http::optional_int(req, "tier", 0, dose::kTiers - 1, &s.speed_tier) ||
        !http::optional_decimal(req, "daily_limit_ml", 1000, 0, 10000000, &s.daily_limit_ul) ||
        // own container thresholds, 0 = engineering default
        !http::optional_int(req, "warn_days", 0, 60, &s.warn_days) ||
        !http::optional_int(req, "low_days", 0, 60, &s.low_days) ||
        // reminder to calibrate again, 0 = off
        !http::optional_int(req, "remind_months", 0, dose::kMaxRecalMonths, &s.recal_months))
        return ESP_OK;
    if (!http::optional_word(req, "on_empty", "on_empty=continue|pause",
                             [&s](const char* v) { return dose::parse_on_empty(v, &s.on_empty); }))
        return ESP_OK;
    // Direction is the driver's GCONF.shaft (DIR is wired to GND); the engine
    // changes it only while no job of the pump runs, before the settings.
    auto dir = dosing::Direction::Keep;
    const auto parse_direction = [&dir](const char* v) {
        if (!std::strcmp(v, "cw")) dir = dosing::Direction::Cw;
        else if (!std::strcmp(v, "ccw")) dir = dosing::Direction::Ccw;
        else return false;
        return true;
    };
    if (!http::optional_word(req, "direction", "direction=cw|ccw", parse_direction)) return ESP_OK;
    if (const char* e = dosing::set_settings(p, s, source_of(req), dir)) return fail(req, e);
    return ok(req);
}

esp_err_t post_container(httpd_req_t* req) {
    if (!http::authorize(req)) return ESP_OK;
    const int p = pump_arg(req);
    if (p < 0) return fail(req, "invalid_param", "pump=1..5 required");
    int64_t rem = -1, cap = -1;  // -1: not given
    if (!http::optional_decimal(req, "remaining_ml", 1000, 0, dose::kMaxContainerUl, &rem) ||
        !http::optional_decimal(req, "capacity_ml", 1000, 0, dose::kMaxContainerUl, &cap))
        return ESP_OK;
    if (rem < 0 && cap < 0) return fail(req, "invalid_param", "remaining_ml or capacity_ml required");
    if (const char* e = dosing::set_container(p, rem, cap)) return fail(req, e);
    return ok(req);
}

esp_err_t post_tube(httpd_req_t* req) {
    if (!http::authorize(req)) return ESP_OK;
    const int p = pump_arg(req);
    int64_t h = 0;
    if (p < 0) return fail(req, "invalid_param", "pump=1..5 required");
    if (!http::query_int(req, "hours", &h) || h < 0 || h > dose::kMaxTubeHours)
        return fail(req, "invalid_param", "hours=0..100000 required");
    if (const char* e = dosing::set_tube_hours(p, static_cast<uint32_t>(h))) return fail(req, e);
    return ok(req);
}

void write_engineering(Json& j) {
    const auto e = dosing::engineering();
    j.obj()
        .kv("retract_rev", e.retract_mrev / 1000.0, 3)
        .kv("calib_ml", ml(e.calib_target_ul), 1)
        .arr("tier_rpm");
    for (int t = 0; t < dose::kTiers; ++t) j.v(static_cast<int>(e.tier_rpm[t]));
    j.end()
        .kv("prime_max_s", e.prime_max_s)
        .kv("prime_heartbeat_ms", e.prime_heartbeat_ms)
        .kv("min_dose_ml", ml(e.min_dose_ul), 3)
        .kv("tube_life_h", e.tube_life_h)
        .kv("limit_mode", dose::limit_mode_str(e.limit_mode))
        .kv("warn_days", e.warn_days)
        .kv("low_days", e.low_days)
        .kv("nominal_ml_per_rev", dose::kNominalUlPerRev / 1000.0, 3)
        .kv("max_rpm", kMaxRpm)
        .end();
}

esp_err_t get_engineering(httpd_req_t* req) {
    if (!http::authorize_engineering(req)) return ESP_OK;
    Json j;
    write_engineering(j);
    return http::send_json(req, j.c_str());
}

esp_err_t post_engineering(httpd_req_t* req) {
    if (!http::authorize_engineering(req)) return ESP_OK;
    auto e = dosing::engineering();
    static_assert(dose::kTiers == 3);
    if (!http::optional_decimal(req, "retract_rev", 1000, 0, 2000, &e.retract_mrev) ||
        !http::optional_decimal(req, "calib_ml", 1000, 1000, 200000, &e.calib_target_ul) ||
        !http::optional_int(req, "tier1_rpm", 10, kMaxRpm, &e.tier_rpm[0]) ||
        !http::optional_int(req, "tier2_rpm", 10, kMaxRpm, &e.tier_rpm[1]) ||
        !http::optional_int(req, "tier3_rpm", 10, kMaxRpm, &e.tier_rpm[2]) ||
        !http::optional_int(req, "prime_max_s", 5, 600, &e.prime_max_s) ||
        !http::optional_int(req, "prime_heartbeat_ms", 200, 5000, &e.prime_heartbeat_ms) ||
        !http::optional_decimal(req, "min_dose_ml", 1000, 1, 10000, &e.min_dose_ul) ||
        !http::optional_int(req, "tube_life_h", 10, 65535, &e.tube_life_h) ||
        !http::optional_int(req, "warn_days", 0, 60, &e.warn_days) ||
        !http::optional_int(req, "low_days", 0, 60, &e.low_days))
        return ESP_OK;
    if (!http::optional_word(req, "limit_mode", "limit_mode=calendar_day|rolling_24h",
                             [&e](const char* v) { return dose::parse_limit_mode(v, &e.limit_mode); }))
        return ESP_OK;
    if (const char* f = dose::validate(e, kMaxRpm)) return fail(req, "invalid_param", f);
    const auto now = dosing::engineering();
    // the speeds are for all pumps: the one with the most steps per revolution sets the limit
    int p = 0;
    uint32_t spr = 0;
    for (int i = 0; i < kMaxPumps; ++i) {
        const uint32_t n = hwconfig::fitted(i) ? motion::config(i).steps_per_rev() : 0;
        if (n > spr) p = i, spr = n;
    }
    if (!dose::speeds_ok(now, spr, e, spr)) return send_speed_too_high(req, p, spr);
    scheduler::SaveResult r;
    if (e.min_dose_ul > now.min_dose_ul && !scheduler::min_dose_fits(e.min_dose_ul, &r))
        return schedule_api::send_misfit(req, r, "Existing schedules do not fit the new parameters");
    if (const char* err = dosing::set_engineering(e)) return fail(req, err);
    note_system(req, "engineering");
    return get_engineering(req);
}

// ---------------------------------------------------------------------------
// WebSocket (lgal/ws.h)

// Live part of every pump for the status push: only what changes during
// operation, the full picture comes from GET /api/v1/pumps
void write_live(Json& j) {
    j.arr("pumps");
    for (int i = 0; i < kMaxPumps; ++i) {
        const auto s = dosing::status(i);
        const auto& set = s.settings;
        j.obj()
            .kv("pump", i + 1)
            .kv("activity", dosing::activity_str(s.activity))
            .kv("phase", dosing::phase_str(s.phase));
        if (s.activity != dosing::Activity::Idle) {
            j.kv("trigger", dosing::trigger_str(s.trigger))
                .kv("target_ml", ml(s.target_ul), 3)
                .kv("done_ml", ml(s.done_ul), 3)
                .kv("rpm", static_cast<double>(s.rpm), 1);
            if (s.activity == dosing::Activity::Priming || s.activity == dosing::Activity::Draining)
                j.kv("prime_s", s.prime_ms / 1000.0, 1);
        }
        const int32_t rem = s.state.remaining_ul > 0 ? s.state.remaining_ul : 0;
        j.kv("remaining_ml", ml(rem), 2);
        if (set.capacity_ul) j.kv("percent", 100.0 * rem / set.capacity_ul, 1);
        j.kv("since_empty_ml", ml(dose::since_empty_ul(s.state)), 2)
            .kv("since_empty_doses", static_cast<int>(s.state.empty_doses));
        j.kv("used_today_ml", ml(s.used_today_ul), 3);
        if (s.last_result) {
            j.obj("last")
                .kv("result", s.last_result)
                .kv("activity", dosing::activity_str(s.last_activity))
                .kv("done_ml", ml(s.last_done_ul), 3)
                .kv("at", s.last_at);
            if (s.last_fault) j.kv("fault", s.last_fault);
            j.end();
        }
        j.end();
    }
    j.end();
}

// Client that started priming or draining per pump, and which of the two. Only
// touched in the HTTP server task (messages and close hook), no lock needed.
struct Holder {
    int client = 0;  // WebSocket client + 1, 0 = none / REST
    bool drain = false;
};
Holder s_holder[kMaxPumps] = {};

// {"type":"prime"|"drain","pump":1..5,"action":"start|beat|stop"}
// Hold-to-run at the pump's speed (no "tier", as in the web UI): start once,
// beat every ~150 ms while the button is held. A missing beat
// (prime_heartbeat_ms) or a closed connection stops the pump.
const char* ws_hold(int client, const JsonValue& msg, Json& reply, bool drain) {
    int64_t pump = 0;
    char action[8] = "";
    if (!msg["pump"].get(&pump) || pump < 1 || pump > kMaxPumps) return "invalid_param";
    msg["action"].get(action, sizeof(action));
    if (msg["tier"].valid()) return "invalid_param";
    const int p = static_cast<int>(pump - 1);
    reply.kv("pump", pump).kv("action", action);
    const char* e = nullptr;
    if (!std::strcmp(action, "start")) {
        e = drain ? dosing::drain_start(p) : dosing::prime_start(p);
        if (!e) s_holder[p] = Holder{client + 1, drain};
    } else if (!std::strcmp(action, "beat")) {
        e = hold_beat(p, drain);
    } else if (!std::strcmp(action, "stop")) {
        e = hold_stop(p, drain);
        if (s_holder[p].drain == drain) s_holder[p] = Holder{};
    } else {
        return "invalid_param";
    }
    lgal::ws::notify();
    return e;
}

const char* ws_prime(int client, const JsonValue& msg, Json& reply) { return ws_hold(client, msg, reply, false); }

const char* ws_drain(int client, const JsonValue& msg, Json& reply) { return ws_hold(client, msg, reply, true); }

void ws_closed(int client) {
    for (int p = 0; p < kMaxPumps; ++p) {
        if (s_holder[p].client != client + 1) continue;
        const bool drain = s_holder[p].drain;
        s_holder[p] = Holder{};
        if (!hold_stop(p, drain))
            ESP_LOGW("dosing_api", "Pump %d: %s stopped (connection closed)", p + 1, drain ? "draining" : "priming");
    }
}
}  // namespace

esp_err_t send_speed_too_high(httpd_req_t* req, int pump, uint32_t steps_per_rev) {
    Json j;
    j.obj().obj("error").kv("code", "speed_too_high")
        .kv("message", "The step clocks cannot reach this speed with the microsteps of the pump")
        .kv("pump", pump + 1).kv("max_rpm", static_cast<int>(max_rpm(steps_per_rev))).end().end();
    return http::send_json(req, j.c_str(), "409 Conflict");
}

esp_err_t register_handlers(httpd_handle_t server) {
    if (!server) return ESP_ERR_INVALID_STATE;
    http::route(server, "/api/v1/pumps", HTTP_GET, get_pumps);
    http::route(server, "/api/v1/pumps/dose", HTTP_POST, post_dose);
    http::route(server, "/api/v1/pumps/stop", HTTP_POST, post_stop);
    http::route(server, "/api/v1/pumps/prime", HTTP_POST, post_prime);
    http::route(server, "/api/v1/pumps/drain", HTTP_POST, post_drain);
    http::route(server, "/api/v1/pumps/calibrate", HTTP_POST, post_calibrate);
    http::route(server, "/api/v1/pumps/settings", HTTP_POST, post_settings);
    http::route(server, "/api/v1/pumps/container", HTTP_POST, post_container);
    http::route(server, "/api/v1/pumps/tube", HTTP_POST, post_tube);
    http::route(server, "/api/v1/engineering/dosing", HTTP_GET, get_engineering);
    http::route(server, "/api/v1/engineering/dosing", HTTP_POST, post_engineering);
    lgal::ws::set_status_writer(write_live);
    lgal::ws::on_message("prime", ws_prime);
    lgal::ws::on_message("drain", ws_drain);
    lgal::ws::on_close(ws_closed);
    return ESP_OK;
}

}  // namespace doser::dosing_api
