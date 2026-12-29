// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

#include "doser/dosing_core.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "doser/limits.h"

namespace doser::dose {

const char* mode_str(Mode m) {
    switch (m) {
        case Mode::ManualOnly: return "manual_only";
        case Mode::Disabled: return "disabled";
        default: return "auto";
    }
}

bool parse_mode(const char* s, Mode* out) {
    if (!std::strcmp(s, "auto")) *out = Mode::Auto;
    else if (!std::strcmp(s, "manual_only")) *out = Mode::ManualOnly;
    else if (!std::strcmp(s, "disabled")) *out = Mode::Disabled;
    else return false;
    return true;
}

const char* limit_mode_str(LimitMode m) { return m == LimitMode::Rolling24h ? "rolling_24h" : "calendar_day"; }

bool parse_limit_mode(const char* s, LimitMode* out) {
    if (!std::strcmp(s, "calendar_day")) *out = LimitMode::CalendarDay;
    else if (!std::strcmp(s, "rolling_24h")) *out = LimitMode::Rolling24h;
    else return false;
    return true;
}

const char* on_empty_str(OnEmpty o) { return o == OnEmpty::Pause ? "pause" : "continue"; }

bool parse_on_empty(const char* s, OnEmpty* out) {
    if (!std::strcmp(s, "continue")) *out = OnEmpty::Continue;
    else if (!std::strcmp(s, "pause")) *out = OnEmpty::Pause;
    else return false;
    return true;
}

const char* validate(const Engineering& e, uint16_t max_rpm) {
    if (e.retract_mrev > 2000) return "retract";  // max. 2 revolutions
    if (e.calib_target_ul < 1000 || e.calib_target_ul > 200000) return "calib_target";
    for (int i = 0; i < kTiers; ++i) {
        if (e.tier_rpm[i] < 10 || e.tier_rpm[i] > max_rpm) return "tier_rpm";
        if (i && e.tier_rpm[i] < e.tier_rpm[i - 1]) return "tier_rpm";  // ascending
    }
    if (e.prime_max_s < 5 || e.prime_max_s > 600) return "prime_max";
    if (e.prime_heartbeat_ms < 200 || e.prime_heartbeat_ms > 5000) return "prime_heartbeat";
    if (e.min_dose_ul < 1 || e.min_dose_ul > 10000) return "min_dose";
    if (e.tube_life_h < 10) return "tube_life";
    if (e.limit_mode != LimitMode::CalendarDay && e.limit_mode != LimitMode::Rolling24h) return "limit_mode";
    if (e.warn_days > 60) return "warn_days";
    if (e.low_days > e.warn_days) return "low_days";
    return nullptr;
}

float ul_per_rev(const PumpSettings& p) { return p.ul_per_rev > 0.0f ? p.ul_per_rev : kNominalUlPerRev; }

uint16_t retract_mrev(const PumpSettings& p, const Engineering& e) {
    return p.retract_mrev >= 0 ? static_cast<uint16_t>(p.retract_mrev) : e.retract_mrev;
}

bool calibration_due(const PumpSettings& p, int64_t now) {
    if (!p.recal_months || p.ul_per_rev <= 0.0f || p.calibrated_at <= 0 || now < p.calibrated_at) return false;
    return now - p.calibrated_at >= int64_t(p.recal_months) * 2629746;  // 30.44 days
}

uint8_t warn_days(const PumpSettings& p, const Engineering& e) { return p.warn_days ? p.warn_days : e.warn_days; }
uint8_t low_days(const PumpSettings& p, const Engineering& e) { return p.low_days ? p.low_days : e.low_days; }

bool speeds_ok(const Engineering& now, uint32_t now_spr, const Engineering& next, uint32_t next_spr) {
    for (int t = 0; t < kTiers; ++t)
        if (next.tier_rpm[t] > max_rpm(next_spr) && (next.tier_rpm[t] != now.tier_rpm[t] || next_spr != now_spr))
            return false;
    return true;
}

bool thresholds_ok(const PumpSettings& now, const PumpSettings& next, const Engineering& e) {
    if (next.warn_days == now.warn_days && next.low_days == now.low_days) return true;
    return low_days(next, e) <= warn_days(next, e);
}

uint32_t ul_to_steps(uint32_t ul, float upr, uint32_t spr) {
    if (upr <= 0.0f) return 0;
    const double steps = static_cast<double>(ul) * spr / upr;
    return steps >= 4294967295.0 ? 0xFFFFFFFFu : static_cast<uint32_t>(std::llround(steps));
}

uint32_t steps_to_ul(uint32_t steps, float upr, uint32_t spr) {
    if (spr == 0) return 0;
    return static_cast<uint32_t>(std::llround(static_cast<double>(steps) * upr / spr));
}

uint32_t mrev_to_steps(uint32_t mrev, uint32_t spr) {
    return static_cast<uint32_t>((static_cast<uint64_t>(mrev) * spr + 500) / 1000);
}

float flow_ml_min(uint32_t rpm, float upr) { return rpm * upr / 1000.0f; }

bool valid_ul_per_rev(float v) { return v == 0.0f || (v >= kMinUlPerRev && v <= kMaxUlPerRev); }

CalibResult calibrate(uint32_t steps_run, uint32_t spr, uint32_t measured_ul) {
    if (steps_run == 0 || spr == 0) return {false, 0.0f, "no_steps"};
    const float upr = static_cast<float>(static_cast<double>(measured_ul) * spr / steps_run);
    if (upr < kMinUlPerRev || upr > kMaxUlPerRev) return {false, upr, "measured_out_of_range"};
    return {true, upr, nullptr};
}

// ---------------------------------------------------------------------------
void Ledger::add(uint32_t h, uint32_t amount) {
    if (h > newest_hour) {
        // Clear buckets of the skipped hours (at most once around)
        const uint32_t gap = h - newest_hour;
        const uint32_t n = gap >= static_cast<uint32_t>(kBuckets) ? kBuckets : gap;
        for (uint32_t i = 1; i <= n; ++i) ul[(newest_hour + i) % kBuckets] = 0;
        newest_hour = h;
    } else if (newest_hour - h >= static_cast<uint32_t>(kBuckets)) {
        // Clock jumped far back: old buckets can no longer be assigned.
        // Conservative: keep the sum and add it to the current hour.
        uint32_t keep = sum_from(0);
        std::memset(ul, 0, sizeof(ul));
        newest_hour = h;
        ul[h % kBuckets] = keep;
    }
    uint32_t& b = ul[h % kBuckets];
    b = (b > 0xFFFFFFFFu - amount) ? 0xFFFFFFFFu : b + amount;
}

void Ledger::subtract(uint32_t h, uint32_t amount) {
    if (h > newest_hour || newest_hour - h >= static_cast<uint32_t>(kBuckets)) return;
    uint32_t& b = ul[h % kBuckets];
    b = b > amount ? b - amount : 0;
}

uint32_t Ledger::sum_from(uint32_t from_hour) const {
    uint64_t sum = 0;
    for (int i = 0; i < kBuckets; ++i) {
        if (static_cast<uint32_t>(i) > newest_hour) break;  // (only right after clear())
        const uint32_t h = newest_hour - i;
        if (h < from_hour) break;
        sum += ul[h % kBuckets];
    }
    return sum > 0xFFFFFFFFu ? 0xFFFFFFFFu : static_cast<uint32_t>(sum);
}

uint32_t ledger_hour(int64_t utc, int64_t local_midnight_utc) {
    // minutes and seconds of local midnight past the full UTC hour
    const int64_t shift = (local_midnight_utc % 3600 + 3600) % 3600;
    return utc - shift <= 0 ? 0u : static_cast<uint32_t>((utc - shift) / 3600);
}

uint32_t window_start_hour(LimitMode m, int64_t now_utc, int64_t local_midnight_utc) {
    if (m == LimitMode::Rolling24h) {
        const uint32_t now_h = ledger_hour(now_utc, local_midnight_utc);
        return now_h >= 23 ? now_h - 23 : 0;
    }
    return ledger_hour(local_midnight_utc, local_midnight_utc);
}

int64_t hour_start(uint32_t hour, int64_t local_midnight_utc) {
    return int64_t(hour) * 3600 + (local_midnight_utc % 3600 + 3600) % 3600;
}

uint32_t room_beside(const Ledger& l, LimitMode m, uint32_t limit_ul, uint32_t hour, uint32_t day_start,
                     uint32_t day_end, const HourAmounts& planned) {
    const bool rolling = m == LimitMode::Rolling24h;
    // the hours from which a dose looks back on this one: 24, or the rest of the day
    const uint32_t hours = std::min<uint32_t>(rolling ? 24 : day_end > hour ? day_end - hour : 1, Ledger::kBuckets);
    uint64_t planned_sum = 0, most = 0;  // the fullest of the windows that hold this dose
    for (uint32_t h = 0; h < hours; ++h) {
        if (!planned[h]) continue;  // the limit is checked when a dose starts
        planned_sum += planned[h];
        const uint32_t from = rolling ? (hour + h >= 23 ? hour + h - 23 : 0) : day_start;
        most = std::max(most, l.sum_from(from) + planned_sum);
    }
    return most < limit_ul ? static_cast<uint32_t>(limit_ul - most) : 0;
}

const char* check_dose(uint32_t ul, const PumpSettings& p, const Engineering& e, const PumpState& s,
                       uint32_t used_today_ul) {
    if (p.mode == Mode::Disabled) return "pump_disabled";
    if (p.capacity_ul && p.on_empty == OnEmpty::Pause && s.remaining_ul <= 0) return "container_empty";
    if (ul < e.min_dose_ul) return "dose_too_small";
    if (ul > kMaxDoseUl) return "dose_too_large";
    if (p.daily_limit_ul && static_cast<uint64_t>(used_today_ul) + ul > p.daily_limit_ul) return "daily_limit";
    return nullptr;
}

void take_dose(PumpState& s, uint32_t ul) {
    if (!ul) return;
    const int64_t r = int64_t(s.remaining_ul) - ul;
    if (r < 0 && s.empty_doses < UINT8_MAX) ++s.empty_doses;
    s.remaining_ul = static_cast<int32_t>(r < -int64_t(kMaxContainerUl) ? -int64_t(kMaxContainerUl) : r);
}

void take_aside(PumpState& s, uint32_t ul) {
    if (s.remaining_ul <= 0) return;
    s.remaining_ul = ul >= uint32_t(s.remaining_ul) ? 0 : s.remaining_ul - static_cast<int32_t>(ul);
}

void refill(PumpState& s, int32_t remaining_ul) {
    s.remaining_ul = remaining_ul;
    s.empty_doses = 0;
}

// ---------------------------------------------------------------------------
uint32_t crc32(const void* data, size_t len, uint32_t crc) {
    const auto* p = static_cast<const uint8_t*>(data);
    crc = ~crc;
    while (len--) {
        crc ^= *p++;
        for (int k = 0; k < 8; ++k) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

// Record::beside: the running dose with its amount in the lower 20 bits, the trigger in the next 3
// and "timed" in bit 23, above it the dose alarm
static_assert(kMaxDoseUl < 1u << 20);

RunningDose running_dose(const Record& r) {
    RunningDose d;
    d.ul = r.beside & 0xFFFFF;
    d.trigger = static_cast<uint8_t>(r.beside >> 20 & 7);
    d.timed = r.beside >> 23 & 1;
    return d;
}

uint8_t dose_alarm(const Record& r) { return static_cast<uint8_t>(r.beside >> 24); }

void seal(Record& r, uint32_t seq, const PumpState& s, const RunningDose& running, uint8_t alarm) {
    std::memset(&r, 0, sizeof(r));
    r.magic = kRecordMagic;
    r.version = kRecordVersion;
    r.size = sizeof(Record);
    r.seq = seq;
    if (running.ul) r.beside = running.ul | (running.trigger & 7u) << 20 | uint32_t(running.timed) << 23;
    r.beside |= uint32_t(alarm) << 24;
    r.state = s;
    r.crc = crc32(&r, offsetof(Record, crc));
}

bool valid(const Record& r) {
    return r.magic == kRecordMagic && r.version == kRecordVersion && r.size == sizeof(Record) &&
           r.crc == crc32(&r, offsetof(Record, crc));
}

}  // namespace doser::dose
