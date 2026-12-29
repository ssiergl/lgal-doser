// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

#include "doser/schedule_core.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

#include "doser/dosing_core.h"

namespace doser::sched {
namespace {
namespace tz = lgal::tz;

int gcd(int a, int b) {
    while (b) {
        const int t = a % b;
        a = b;
        b = t;
    }
    return a;
}

int mod(int64_t a, int m) { return static_cast<int>(((a % m) + m) % m); }

// A day rule as a set of congruences d ≡ r (mod m)
struct Congruence {
    int m, r;
};

int congruences(const DayRule& d, Congruence (&out)[7]) {
    if (d.mode == DayMode::Interval) {
        if (d.interval < 1) return 0;
        out[0] = {d.interval, mod(d.anchor_day, d.interval)};
        return 1;
    }
    int n = 0;
    for (int w = 0; w < 7; ++w)
        if (d.weekdays & (1u << w)) out[n++] = {7, mod(w - 3, 7)};  // day 0 was a Thursday (index 3)
    return n;
}

bool valid_days(const DayRule& d) {
    if (d.mode == DayMode::Interval) return d.interval >= 1 && d.interval <= kMaxInterval;
    return d.mode == DayMode::Weekdays && (d.weekdays & 0x7F) != 0 && (d.weekdays & 0x80) == 0;
}

bool before(int64_t utc_a, uint32_t tag_a, int64_t utc_b, uint32_t tag_b) {
    return utc_a < utc_b || (utc_a == utc_b && tag_a < tag_b);
}

// Minutes are unique within a plan; the factor 16 keeps run-state cursors of
// older firmware (minute * 16 + program + 1) valid.
uint32_t tag_of(uint32_t minute) { return minute * 16u + 1u; }

// Duration of one move with a trapezoidal (or triangular) ramp
double move_seconds(double revs, double rps, double accel_rps2) {
    if (revs <= 0) return 0;
    if (revs >= rps * rps / accel_rps2) return revs / rps + rps / accel_rps2;
    return 2.0 * std::sqrt(revs / accel_rps2);
}

}  // namespace

const char* kind_str(Kind k) { return k == Kind::Spread ? "spread" : k == Kind::Times ? "times" : "none"; }

bool parse_kind(const char* s, Kind* out) {
    if (!std::strcmp(s, "none")) *out = Kind::None;
    else if (!std::strcmp(s, "spread")) *out = Kind::Spread;
    else if (!std::strcmp(s, "times")) *out = Kind::Times;
    else return false;
    return true;
}

const char* power_loss_str(PowerLoss p) { return p == PowerLoss::CatchUpWindow ? "catch_up_window" : "skip_missed"; }

bool parse_power_loss(const char* s, PowerLoss* out) {
    if (!std::strcmp(s, "skip_missed")) *out = PowerLoss::SkipMissed;
    else if (!std::strcmp(s, "catch_up_window")) *out = PowerLoss::CatchUpWindow;
    else return false;
    return true;
}

const char* manual_during_lock_str(ManualDuringLock m) {
    return m == ManualDuringLock::Queue ? "queue" : m == ManualDuringLock::Ask ? "ask" : "reject";
}

bool parse_manual_during_lock(const char* s, ManualDuringLock* out) {
    if (!std::strcmp(s, "reject")) *out = ManualDuringLock::Reject;
    else if (!std::strcmp(s, "queue")) *out = ManualDuringLock::Queue;
    else if (!std::strcmp(s, "ask")) *out = ManualDuringLock::Ask;
    else return false;
    return true;
}

const char* validate(const Config& c) {
    // the grid must divide a day so that slots repeat on the same minutes
    if (c.grid_min < 1 || c.grid_min > 60 || kMinutesPerDay % c.grid_min) return "grid_min";
    if (c.max_delay_min < 1 || c.max_delay_min > 720) return "max_delay_min";
    return nullptr;
}

// ---------------------------------------------------------------------------
bool active_on(const DayRule& r, int32_t day) {
    if (r.mode == DayMode::Interval) return r.interval >= 1 && mod(int64_t(day) - r.anchor_day, r.interval) == 0;
    return (r.weekdays >> weekday_index(day)) & 1u;
}

bool every_day(const DayRule& r) {
    return r.mode == DayMode::Interval ? r.interval == 1 : (r.weekdays & 0x7Fu) == 0x7Fu;
}

bool can_coincide(const DayRule& a, const DayRule& b, int offset) {
    Congruence ca[7], cb[7];
    const int na = congruences(a, ca), nb = congruences(b, cb);
    for (int i = 0; i < na; ++i)
        for (int j = 0; j < nb; ++j) {
            // d ≡ ra (mod ma) and d + offset ≡ rb (mod mb): solvable iff the
            // residues agree modulo gcd(ma, mb)
            const int g = gcd(ca[i].m, cb[j].m);
            if (mod(int64_t(ca[i].r) - (cb[j].r - offset), g) == 0) return true;
        }
    return false;
}

// ---------------------------------------------------------------------------
int expand(const PumpSchedule& s, uint16_t grid_min, uint32_t min_dose_ul, Slot* out, int max, const char** err,
           int* entry) {
    auto fail = [&](const char* e, int at = -1) {
        if (err) *err = e;
        if (entry) *entry = at;
        return -1;
    };
    if (grid_min == 0) grid_min = 1;
    if (s.kind == Kind::None) return 0;
    if (!valid_days(s.days)) return fail("invalid_days");

    if (s.kind == Kind::Times) {
        const int n = s.time_count;
        if (n < 1 || n > kMaxTimes) return fail("invalid_count");
        if (n > max) return fail("too_many_slots");
        for (int i = 0; i < n; ++i) {
            const TimeDose& t = s.times[i];
            if (t.minute >= kMinutesPerDay) return fail("invalid_time", i);
            if (t.minute % grid_min) return fail("off_grid", i);
            if (i > 0 && t.minute == s.times[i - 1].minute) return fail("duplicate_time", i);
            if (i > 0 && t.minute < s.times[i - 1].minute) return fail("invalid_time", i);  // not sorted
            if (t.ul < min_dose_ul) return fail("dose_too_small", i);
            if (t.ul > dose::kMaxDoseUl) return fail("dose_too_large", i);
            out[i] = Slot{t.minute, static_cast<uint8_t>(i), 0, t.ul};
        }
        return n;
    }
    if (s.kind != Kind::Spread) return fail("invalid_kind");
    if (s.start_min >= kMinutesPerDay) return fail("invalid_time");
    if (s.start_min % grid_min) return fail("off_grid");
    const int n = s.count;
    if (n < 1 || n > kMaxSlotsPerDay) return fail("invalid_count");
    if (n > max) return fail("too_many_slots");
    if (n > 1) {
        if (s.end_min >= kMinutesPerDay) return fail("invalid_time");
        if (s.end_min % grid_min) return fail("off_grid");
        if (s.end_min <= s.start_min) return fail("invalid_range");
    }
    const uint32_t base = s.amount_ul / n, rest = s.amount_ul % n;
    if (base < min_dose_ul) return fail("dose_too_small");
    if (base + (rest ? 1 : 0) > dose::kMaxDoseUl) return fail("dose_too_large");

    const uint32_t span = n > 1 ? s.end_min - s.start_min : 0;
    for (int i = 0; i < n; ++i) {
        uint16_t minute = s.start_min;
        if (n > 1) {
            // even spacing, rounded to the grid (half up)
            const uint32_t num = 2u * i * span + uint32_t(n - 1) * grid_min;
            const uint32_t den = 2u * uint32_t(n - 1) * grid_min;
            minute = static_cast<uint16_t>(s.start_min + num / den * grid_min);
        }
        if (i > 0 && minute <= out[i - 1].minute) return fail("slots_too_dense");
        out[i] = Slot{minute, static_cast<uint8_t>(i), 0, base + (uint32_t(i) < rest ? 1u : 0u)};
    }
    return n;
}

bool same(const PumpSchedule& a, const PumpSchedule& b) {
    if (a.kind != b.kind) return false;
    if (a.kind == Kind::None) return true;
    const DayRule &x = a.days, &y = b.days;
    if (a.power_loss != b.power_loss || a.catch_up_min != b.catch_up_min || x.mode != y.mode) return false;
    if (x.mode == DayMode::Interval) {
        // another anchor on the same days is the same rule
        if (x.interval != y.interval || x.interval < 1 || mod(int64_t(x.anchor_day) - y.anchor_day, x.interval) != 0)
            return false;
    } else if (x.weekdays != y.weekdays) {
        return false;
    }
    if (a.kind == Kind::Spread)
        return a.count == b.count && a.start_min == b.start_min && a.end_min == b.end_min && a.amount_ul == b.amount_ul;
    if (a.time_count != b.time_count) return false;
    for (int i = 0; i < a.time_count && i < kMaxTimes; ++i)
        if (a.times[i].minute != b.times[i].minute || a.times[i].ul != b.times[i].ul) return false;
    return true;
}

bool runs_on(const PumpSchedule& s, int32_t day) {
    return s.kind != Kind::None && active_on(s.days, day);
}

int day_slots(const PumpSchedule& s, int32_t day, uint16_t grid_min, Slot* out, int max) {
    if (!runs_on(s, day)) return 0;
    const int n = expand(s, grid_min, 0, out, max, nullptr);
    return n < 0 ? 0 : n;
}

uint32_t day_total(const PumpSchedule& s, int32_t day) {
    return runs_on(s, day) ? plan_day_total(s) : 0;
}

uint32_t plan_day_total(const PumpSchedule& s) {
    if (s.kind == Kind::Spread) return s.amount_ul;
    uint32_t sum = 0;
    if (s.kind == Kind::Times)
        for (int i = 0; i < s.time_count && i < kMaxTimes; ++i) sum += s.times[i].ul;
    return sum;
}

int plan_day_doses(const PumpSchedule& s) {
    if (s.kind == Kind::Spread) return s.count;
    return s.kind == Kind::Times ? std::min<int>(s.time_count, kMaxTimes) : 0;
}

// ---------------------------------------------------------------------------
RunParams run_params(const dose::PumpSettings& p, const dose::Engineering& e, uint32_t accel, uint32_t steps_per_rev) {
    RunParams r;
    r.ul_per_rev = dose::ul_per_rev(p);
    r.rpm = std::min(e.tier_rpm[p.speed_tier < dose::kTiers ? p.speed_tier : 1], max_rpm(steps_per_rev));
    r.retract_mrev = dose::retract_mrev(p, e);
    const uint32_t rpm_s = steps_per_rev ? accel * 60 / steps_per_rev : 600;
    r.accel_rpm_s = static_cast<uint16_t>(rpm_s < 1 ? 1 : rpm_s > 60000 ? 60000 : rpm_s);
    return r;
}

uint32_t run_seconds(uint32_t ul, const RunParams& p) {
    const double rps = (p.rpm ? p.rpm : 1) / 60.0;
    const double accel = (p.accel_rpm_s ? p.accel_rpm_s : 600) / 60.0;
    const double upr = p.ul_per_rev > 0 ? p.ul_per_rev : dose::kNominalUlPerRev;
    const double retract = p.retract_mrev / 1000.0;
    const double t = move_seconds(ul / upr, rps, accel) + 2 * move_seconds(retract, rps, accel);
    return static_cast<uint32_t>(std::ceil(t)) + kRunMarginS;
}

// ---------------------------------------------------------------------------
int64_t lock_start(int64_t end) { return end - ((end % 60) + 60) % 60; }

int64_t lock_gap(const Locks& l, int pa, int pb) {
    int64_t gap = 0;
    const int n = l.count < kMaxLocks ? l.count : kMaxLocks;
    for (int i = 0; i < n; ++i) {
        const LockRule& r = l.rules[i];
        if ((r.a == pa && r.b == pb) || (r.a == pb && r.b == pa))
            if (int64_t(r.gap_min) * 60 > gap) gap = int64_t(r.gap_min) * 60;
    }
    return gap;
}

int64_t lock_until(const Locks& l, int pump, const int64_t (&last_end)[kPumps], const bool (&running)[kPumps],
                   int64_t now, int* by) {
    int64_t t = now;
    if (by) *by = -1;
    for (int q = 0; q < kPumps; ++q) {
        if (q == pump) continue;
        const int64_t gap = lock_gap(l, pump, q);
        if (!gap) continue;
        if (running[q]) {
            if (by) *by = q;
            return INT64_MAX;
        }
        if (last_end[q] && lock_start(last_end[q]) + gap > t) {
            t = lock_start(last_end[q]) + gap;
            if (by) *by = q;
        }
    }
    return t;
}

// ---------------------------------------------------------------------------
namespace {

struct Checker {
    const PumpSchedule (&all)[kPumps];
    const Context& ctx;
    Conflict* out;
    int max_out;
    int found = 0;

    void add(const char* code, int pa, const Slot& a, int pb, const Slot& b, int next_day, int64_t gap) {
        if (found >= max_out) {
            ++found;
            return;
        }
        Conflict& c = out[found++];
        c.code = code;
        c.first = SlotRef{uint8_t(pa), 0, a.minute};
        c.second = SlotRef{uint8_t(pb), 0, b.minute};
        c.next_day = static_cast<uint8_t>(next_day);
        c.gap_min = static_cast<uint16_t>(gap / 60);
    }

    // A slot of pump pb (on the same day or the next) starts while a slot of
    // pump pa is still running or within `gap` after the minute of its end
    // (lock_start): a slot exactly the lock time after a short dose fits.
    void check_plans(int pa, int pb, int64_t gap, const char* code) {
        const PumpSchedule& a = all[pa];
        const PumpSchedule& b = all[pb];
        if (a.kind == Kind::None || b.kind == Kind::None) return;
        Slot sa[kMaxSlotsPerDay], sb[kMaxSlotsPerDay];
        const int na = expand(a, ctx.grid_min, 0, sa, kMaxSlotsPerDay, nullptr);
        const int nb = expand(b, ctx.grid_min, 0, sb, kMaxSlotsPerDay, nullptr);
        for (int next = 0; next <= 1; ++next) {
            if (!can_coincide(a.days, b.days, next)) continue;
            for (int x = 0; x < na; ++x) {
                const int64_t start = sa[x].minute * 60;
                const int64_t run_end = start + run_seconds(sa[x].ul, ctx.run[pa]);
                const int64_t end = gap ? lock_start(run_end) + gap : run_end;
                for (int y = 0; y < nb; ++y) {
                    const int64_t other = sb[y].minute * 60 + next * 86400;
                    if (pa == pb && x == y && !next) continue;
                    if (other < start || other >= end) continue;
                    // equal start times are found from both directions: report once
                    if (other == start && !next && pa > pb) continue;
                    add(code, pa, sa[x], pb, sb[y], next, gap);
                }
            }
        }
    }
};

}  // namespace

Validation validate(const PumpSchedule (&all)[kPumps], const Locks& locks, const Context& ctx, Conflict* out,
                    int max_out) {
    Validation v;
    Slot buf[kMaxSlotsPerDay];
    // 1. Every plan on its own
    for (int p = 0; p < kPumps; ++p) {
        if (all[p].power_loss == PowerLoss::CatchUpWindow && (all[p].catch_up_min < 1 || all[p].catch_up_min > 1440)) {
            v.error = "invalid_catch_up";
            v.pump = p;
            return v;
        }
        const char* err = nullptr;
        int entry = -1;
        if (expand(all[p], ctx.grid_min, ctx.min_dose_ul, buf, kMaxSlotsPerDay, &err, &entry) < 0) {
            v.error = err;
            v.pump = p;
            v.entry = entry;
            return v;
        }
    }
    // 2. Daily limit per day. Day rules repeat at most every lcm(7, interval)
    //    days; one year covers every combination that matters in practice.
    for (int p = 0; p < kPumps; ++p) {
        if (!ctx.daily_limit_ul[p] || all[p].kind == Kind::None) continue;
        for (int32_t d = ctx.today; d < ctx.today + 366; ++d) {
            if (day_total(all[p], d) > ctx.daily_limit_ul[p]) {
                v.error = "exceeds_daily_limit";
                v.pump = p;
                return v;
            }
        }
    }
    // 3. Lock rules
    for (int r = 0; r < locks.count; ++r) {
        const LockRule& l = locks.rules[r];
        if (r >= kMaxLocks || l.a >= kPumps || l.b >= kPumps || l.a == l.b || l.gap_min < 1 || l.gap_min > 1440) {
            v.error = "invalid_lock";
            v.rule = r;
            return v;
        }
    }
    // 4. Overlaps on the same pump and lock times between pumps
    Checker c{all, ctx, out, max_out};
    for (int p = 0; p < kPumps; ++p) c.check_plans(p, p, 0, "overlap");
    for (int pa = 0; pa < kPumps; ++pa)
        for (int pb = 0; pb < kPumps; ++pb) {
            if (pa == pb) continue;
            const int64_t gap = lock_gap(locks, pa, pb);
            if (gap) c.check_plans(pa, pb, gap, "collision_lock");
        }
    if (c.found) {
        v.error = "conflict";
        v.conflicts = c.found < max_out ? c.found : max_out;
    }
    return v;
}

// ---------------------------------------------------------------------------
namespace {
// Local days whose slots can lie in (after, until]: one day back, as a DST
// gap can move a slot of the previous local day. A range of more than 400
// days is cut at the front: older slots are neither found nor counted.
struct DayRange {
    int32_t first, last;
};

DayRange due_days(const tz::Zone& z, int64_t after_utc, int64_t until) {
    DayRange r{day_of(tz::to_local(z, after_utc)) - 1, day_of(tz::to_local(z, until))};
    if (r.last - r.first > 400) r.first = r.last - 400;
    return r;
}

// tz::to_utc gives local - offset with the standard or the DST offset, so a
// slot lies between local - hi and local - lo (UTC)
struct Offsets {
    int32_t lo, hi;
};

Offsets offsets(const tz::Zone& z) {
    if (!z.has_dst) return {z.std_offset, z.std_offset};
    return {std::min(z.std_offset, z.dst_offset), std::max(z.std_offset, z.dst_offset)};
}

// Latest slot in (after, until], the days walked backwards from `until`.
// slots, k: the plan's slots, the same on every day it runs.
bool latest_due(const PumpSchedule& s, const tz::Zone& z, const Slot* slots, int k, const Cursor& after,
                int64_t until, Due* out) {
    const DayRange days = due_days(z, after.utc, until);
    const Offsets o = offsets(z);
    bool found = false;
    for (int32_t d = days.last; d >= days.first; --d) {
        if (found && d < day_of(tz::to_local(z, out->utc)) - 1) break;  // earlier days only get earlier
        if (!active_on(s.days, d)) continue;
        const int64_t day = int64_t(d) * 86400;
        for (int i = k - 1; i >= 0; --i) {
            const int64_t local = day + slots[i].minute * 60;
            if (local - o.hi > until) continue;           // after `until` for sure
            if (local - o.lo < after.utc) break;          // this and the earlier ones: before the cursor
            if (found && local - o.lo < out->utc) break;  // this and the earlier ones: before the latest
            const int64_t utc = tz::to_utc(z, local);
            const uint32_t tag = tag_of(slots[i].minute);
            if (!before(after.utc, after.tag, utc, tag) || utc > until) continue;
            if (found && !before(out->utc, out->tag, utc, tag)) continue;
            *out = Due{utc, d, slots[i].minute, slots[i].ul, tag, k - i};
            found = true;
        }
    }
    return found;
}
}  // namespace

bool next_due(const PumpSchedule& s, const tz::Zone& z, uint16_t grid_min, const Cursor& after, int64_t until,
              Due* out) {
    if (until < after.utc) return false;
    Slot slots[kMaxSlotsPerDay];
    const int k = expand(s, grid_min, 0, slots, kMaxSlotsPerDay, nullptr);  // the same on every day the plan runs
    if (k <= 0) return false;
    const DayRange days = due_days(z, after.utc, until);
    const Offsets o = offsets(z);
    bool found = false;
    int32_t last = days.last;  // once found: up to the day after the earliest slot, later days only get later
    for (int32_t d = days.first; d <= last; ++d) {
        if (!active_on(s.days, d)) continue;
        const int64_t day = int64_t(d) * 86400;
        // only slots that can be after the cursor and before the earliest one so far need the time zone
        for (int i = 0; i < k; ++i) {
            const int64_t local = day + slots[i].minute * 60;
            if (local - o.lo < after.utc) continue;       // before the cursor for sure
            if (local - o.hi > until) break;              // this and the later ones: after `until`
            if (found && local - o.hi > out->utc) break;  // this and the later ones: after the earliest
            const int64_t utc = tz::to_utc(z, local);
            const uint32_t tag = tag_of(slots[i].minute);
            if (!before(after.utc, after.tag, utc, tag) || utc > until) continue;
            if (found && !before(utc, tag, out->utc, out->tag)) continue;
            *out = Due{utc, d, slots[i].minute, slots[i].ul, tag, k - i};
            found = true;
            last = std::min(days.last, day_of(tz::to_local(z, utc)) + 1);
        }
    }
    return found;
}

int count_due(const PumpSchedule& s, const tz::Zone& z, uint16_t grid_min, const Cursor& after, int64_t until,
              Due* last) {
    if (until < after.utc) return 0;
    Slot slots[kMaxSlotsPerDay];
    const int k = expand(s, grid_min, 0, slots, kMaxSlotsPerDay, nullptr);  // the same on every day the plan runs
    if (k <= 0) return 0;
    const DayRange days = due_days(z, after.utc, until);
    const Offsets o = offsets(z);
    // every slot of a day lies between its first slot - hi and its last slot - lo (UTC)
    const int64_t head = slots[0].minute * 60 - int64_t(o.hi), tail = slots[k - 1].minute * 60 - int64_t(o.lo);
    int n = 0;
    for (int32_t d = days.first; d <= days.last; ++d) {
        if (!active_on(s.days, d)) continue;
        const int64_t day = int64_t(d) * 86400;
        if (day + head > after.utc && day + tail <= until) {
            n += k;  // the whole day lies inside: no time zone needed
            continue;
        }
        for (int i = 0; i < k; ++i) {
            const int64_t local = day + slots[i].minute * 60;
            if (local - o.lo < after.utc) continue;  // before the cursor for sure
            if (local - o.hi > until) break;         // this and the later ones: after `until`
            const int64_t utc = tz::to_utc(z, local);
            if (before(after.utc, after.tag, utc, tag_of(slots[i].minute)) && utc <= until) ++n;
        }
    }
    if (n && last) latest_due(s, z, slots, k, after, until, last);  // found: the same slots match the same test
    return n;
}

void planned_by_hour(const PumpSchedule& s, const tz::Zone& z, uint16_t grid_min, const Cursor& after, int64_t hour0,
                     uint32_t* ul, int hours) {
    const int64_t until = hour0 + int64_t(hours) * 3600 - 1;
    Slot slots[kMaxSlotsPerDay];
    const int k = until < after.utc ? 0 : expand(s, grid_min, 0, slots, kMaxSlotsPerDay, nullptr);
    if (k <= 0) return;
    const DayRange days = due_days(z, after.utc, until);
    const Offsets o = offsets(z);
    for (int32_t d = days.first; d <= days.last; ++d) {
        if (!active_on(s.days, d)) continue;
        for (int i = 0; i < k; ++i) {
            const int64_t local = int64_t(d) * 86400 + slots[i].minute * 60;
            if (local - o.lo < after.utc) continue;  // before the cursor for sure
            if (local - o.hi > until) break;         // this and the later ones: after `until`
            const int64_t utc = tz::to_utc(z, local);
            if (before(after.utc, after.tag, utc, tag_of(slots[i].minute)) && utc <= until)
                ul[std::max<int64_t>(utc - hour0, 0) / 3600] += slots[i].ul;
        }
    }
}

Cursor handled_until(const Cursor& c, const tz::Zone& z) {
    if (!c.done) return c;
    const Cursor last{tz::to_utc(z, int64_t(c.done) * 60), tag_of(c.done % 1440), c.done};
    return before(c.utc, c.tag, last.utc, last.tag) ? last : c;
}

Cursor resume_point(const PumpSchedule& s, const Cursor& c, int64_t now) {
    const int64_t window = s.power_loss == PowerLoss::CatchUpWindow ? int64_t(s.catch_up_min) * 60 : kOnTimeTolerance;
    // Everything before now - window would be skipped anyway
    if (c.utc < now - window - 1) return Cursor{now - window - 1, UINT32_MAX};
    return c;
}

Action on_due(const PumpSchedule& s, const Due& d, int64_t now) {
    const int64_t late = now - d.utc;
    if (late <= kOnTimeTolerance) return Action::Run;
    if (s.power_loss == PowerLoss::CatchUpWindow && late <= int64_t(s.catch_up_min) * 60) return Action::Run;
    return Action::SkipMissed;
}

// ---------------------------------------------------------------------------
namespace {
uint16_t slot_count(int n) { return static_cast<uint16_t>(n < 0 ? 0 : n > 0xFFFF ? 0xFFFF : n); }
}  // namespace

void boost_start(Boost& b, uint32_t total_ul, uint16_t days, int64_t now, int slots) {
    b = Boost{};
    if (!total_ul || slots <= 0 || (!days && slots > kMaxBoostDoses)) return;
    b.remaining_ul = total_ul;
    b.total_ul = total_ul;
    b.days = days;
    b.slots_left = slot_count(slots);
    if (!days) b.doses = b.slots_left;
    b.start_utc = now;
}

bool boost_active(const Boost& b, int64_t now) {
    return b.remaining_ul > 0 && b.slots_left > 0 && now <= boost_end(b);
}

uint32_t boost_share(const Boost& b) {
    if (!b.remaining_ul || !b.slots_left) return 0;
    return b.slots_left == 1 ? b.remaining_ul : b.remaining_ul / b.slots_left;
}

void boost_give(Boost& b, uint32_t ul) { b.remaining_ul -= std::min(ul, b.remaining_ul); }

void boost_give_back(Boost& b, uint32_t ul) { b.remaining_ul += std::min(ul, b.total_ul - b.remaining_ul); }

void boost_pass(Boost& b, int64_t slot_utc, int n) {
    if (!b.total_ul || n <= 0) return;
    if (slot_utc > boost_end(b) || n >= b.slots_left) {
        b = Boost{};  // last slot of the window processed: what is left cannot be dosed
        return;
    }
    b.slots_left = static_cast<uint16_t>(b.slots_left - n);
}

void boost_recount(Boost& b, int slots) {
    if (!b.remaining_ul) return;
    if (slots <= 0) b = Boost{};
    else if (b.days) b.slots_left = slot_count(slots);
}

// ---------------------------------------------------------------------------
void seal(RunRecord& r, uint32_t seq, const RunState& s) {
    std::memset(&r, 0, sizeof(r));
    r.magic = kRunMagic;
    r.version = kRunVersion;
    r.size = sizeof(RunRecord);
    r.seq = seq;
    r.state = s;
    r.crc = dose::crc32(&r, offsetof(RunRecord, crc));
}

bool valid(const RunRecord& r) {
    return r.magic == kRunMagic && r.version == kRunVersion && r.size == sizeof(RunRecord) &&
           r.crc == dose::crc32(&r, offsetof(RunRecord, crc));
}

// ---------------------------------------------------------------------------
float remaining_days(const PumpSchedule& s, const Boost& b, int64_t boost_until, int32_t today, int64_t now,
                     int64_t remaining_ul) {
    // One period of the day rule holds each of its days equally often, so its
    // average is the same from whatever day it starts: "every 14 days" has a
    // dose day in any 14 days in a row, but only in every other week.
    const int period = s.days.mode == DayMode::Interval ? std::max<int>(s.days.interval, 1) : 7;
    double planned = 0;
    for (int32_t d = today; d < today + period; ++d) planned += day_total(s, d);
    const double per_day = planned / period;
    if (per_day <= 0) return -1.0f;
    if (remaining_ul <= 0) return 0.0f;
    double rest = double(remaining_ul);
    if (boost_active(b, now)) {
        // The boost rest is dosed on top of the plan by the end of its window;
        // what is left after it lasts at the plan's average. A container that
        // runs dry before the window ends lasts at both rates together; the two
        // meet when it runs dry just at the end of the window.
        const double boost = b.remaining_ul, window = double(std::max<int64_t>(boost_until - now, 0)) / 86400;
        if (rest < boost + per_day * window)
            return window > 0 ? static_cast<float>(rest / (per_day + boost / window)) : 0.0f;
        rest -= boost;
    }
    return static_cast<float>(rest / per_day);
}

}  // namespace doser::sched
