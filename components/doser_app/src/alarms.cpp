// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

#include "doser/alarms.h"

namespace doser::alarms {

namespace {
bool empty(const Pump& p) { return p.tracked && p.empty; }
// Lasts fewer days than the threshold; at 0 ml also without a schedule (no
// range then), so that "almost empty" holds as long as "empty" does
bool low(const Pump& p) {
    if (!p.tracked || p.low_days <= 0.0f) return false;
    return p.empty || (p.remaining_days >= 0.0f && p.remaining_days < p.low_days);
}
bool worn(const Pump& p) { return p.tube_percent >= 100.0f; }
}  // namespace

Output evaluate(const Input& in) {
    Output o;
    o.critical = !in.rtc_ok || in.supply_missing;
    o.warning = !in.clock_valid || !in.eeprom_ok || in.supply_low;
    for (const Pump& p : in.pumps) {
        if (!p.active) continue;
        if (p.fault || p.limit_hit_today || empty(p)) o.critical = true;
        if (low(p) || worn(p)) o.warning = true;
    }
    return o;
}

uint32_t conditions(const Input& in) {
    uint32_t m = in.rtc_ok ? 0 : uint32_t(1u) << kRtcBit;
    if (in.supply_missing) m |= uint32_t(1u) << kSupplyMissingBit;
    if (in.supply_low) m |= uint32_t(1u) << kSupplyLowBit;
    if (!in.eeprom_ok) m |= uint32_t(1u) << kEepromBit;
    for (int i = 0; i < kMaxPumps; ++i) {
        const Pump& p = in.pumps[i];
        if (!p.active) continue;
        if (low(p)) m |= cond_bit(i, Cond::ContainerLow);
        if (worn(p)) m |= cond_bit(i, Cond::TubeWorn);
        if (empty(p)) m |= cond_bit(i, Cond::ContainerEmpty);
    }
    return m;
}

const char* cond_code(Cond c) {
    switch (c) {
        case Cond::ContainerLow: return "container_low";
        case Cond::TubeWorn: return "tube_worn";
        case Cond::ContainerEmpty: return "container_empty";
    }
    return "other";
}

}  // namespace doser::alarms
