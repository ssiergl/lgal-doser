// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

#include "doser/alarms.h"

#include <algorithm>
#include <cstring>
#include <initializer_list>

namespace doser::alarms {

namespace {
bool one_of(const char* s, std::initializer_list<const char*> list) {
    return std::any_of(list.begin(), list.end(), [s](const char* x) { return std::strcmp(s, x) == 0; });
}
bool empty(const Pump& p) { return p.tracked && p.empty; }
// Lasts fewer days than the threshold; at 0 ml also without a schedule (no
// range then), so that "almost empty" holds as long as "empty" does
bool low(const Pump& p) {
    if (!p.tracked || p.low_days <= 0.0f) return false;
    return p.empty || (p.remaining_days >= 0.0f && p.remaining_days < p.low_days);
}
bool worn(const Pump& p) { return p.tube_percent >= 100.0f; }
}  // namespace

Level dose_level(const char* reason) {
    if (!reason) return Level::None;
    if (one_of(reason, {"success", "aborted", "pump_disabled", "pump_manual_only", "daily_limit", "container_empty"}))
        return Level::None;
    if (one_of(reason, {"missed", "interrupted", "collision_lock", "delay_timeout", "locked", "pump_busy",
                        "dose_too_small", "dose_too_large"}))
        return Level::Warning;
    return Level::Critical;
}

Output evaluate(const Input& in) {
    Output o;
    o.critical = !in.rtc_ok || in.supply_missing;
    o.warning = !in.clock_valid || !in.eeprom_ok || in.supply_low;
    for (const Pump& p : in.pumps) {
        if (!p.active) continue;
        const Level dose = dose_level(p.dose_alarm);
        if (p.fault || p.limit_hit_today || empty(p) || dose == Level::Critical) o.critical = true;
        if (low(p) || worn(p) || dose == Level::Warning) o.warning = true;
    }
    return o;
}

uint64_t conditions(const Input& in) {
    uint64_t m = in.rtc_ok ? 0 : uint64_t(1) << kRtcBit;
    if (in.supply_missing) m |= uint64_t(1) << kSupplyMissingBit;
    if (in.supply_low) m |= uint64_t(1) << kSupplyLowBit;
    if (!in.eeprom_ok) m |= uint64_t(1) << kEepromBit;
    for (int i = 0; i < kMaxPumps; ++i) {
        const Pump& p = in.pumps[i];
        if (!p.active) continue;
        if (low(p)) m |= cond_bit(i, Cond::ContainerLow);
        if (worn(p)) m |= cond_bit(i, Cond::TubeWorn);
        if (empty(p)) m |= cond_bit(i, Cond::ContainerEmpty);
        const Level dose = dose_level(p.dose_alarm);
        if (dose == Level::None) continue;
        const bool driver = std::strcmp(p.dose_alarm, kDriverUnavailable) == 0;
        m |= cond_bit(i, driver ? Cond::Driver : dose == Level::Critical ? Cond::DoseFailed : Cond::DoseMissed);
    }
    return m;
}

const char* cond_code(Cond c) {
    switch (c) {
        case Cond::ContainerLow: return "container_low";
        case Cond::TubeWorn: return "tube_worn";
        case Cond::ContainerEmpty: return "container_empty";
        case Cond::Driver: return kDriverUnavailable;
        case Cond::DoseFailed: return "dose_failed";
        case Cond::DoseMissed: return "dose_missed";
    }
    return "other";
}

std::vector<std::string> condition_codes(uint64_t conditions) {
    std::vector<std::string> codes;
    for (const auto& d : kDeviceConds)
        if (conditions >> d.bit & 1) codes.push_back(d.code);
    for (int p = 0; p < kMaxPumps; ++p)
        for (int c = 0; c < kConds; ++c) {
            const auto cond = static_cast<Cond>(c);
            if (conditions & cond_bit(p, cond)) codes.push_back("pump" + std::to_string(p + 1) + "_" + cond_code(cond));
        }
    return codes;
}

}  // namespace doser::alarms
