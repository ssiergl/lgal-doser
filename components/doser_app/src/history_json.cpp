// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

#include "doser/history_json.h"

#include <cstdio>
#include <cstring>

#include "doser/dosing_core.h"
#include "doser/schedule_core.h"
#include "doser/schedule_json.h"

namespace doser::history_json {

using history::Event;
using history::Kind;

namespace {
double ml(int64_t ul) { return static_cast<double>(ul) / 1000.0; }

// major*10000 + minor*100 + patch -> "1.2.3"
void fmt_version(int64_t v, char (&out)[16]) {
    if (v <= 0) {
        out[0] = '\0';
        return;
    }
    std::snprintf(out, sizeof(out), "%d.%d.%d", int(v / 10000 % 10000), int(v / 100 % 100), int(v % 100));
}

// esp_reset_reason_t (stored as number) in words
const char* reset_str(int32_t r) {
    switch (r) {
        case 1: return "power_on";
        case 2: return "external";
        case 3: return "restart";
        case 4: return "crash";
        case 5:
        case 6:
        case 7: return "watchdog";
        case 9:
        case 14: return "brownout";
        default: return "other";
    }
}

bool is_code(const Event& e, const char* c) { return std::strcmp(history::code_str(e.code), c) == 0; }

const char* mode_name(int32_t m) { return dose::mode_str(static_cast<dose::Mode>(m)); }

// Device "settings": the area (lgal::events::Area), "" = not recorded
const char* area_str(int32_t a) {
    switch (a) {
        case 1: return "language";
        case 2: return "time";
        case 3: return "led";
        case 4: return "name";
        default: return "";
    }
}

// Pump "settings": the changed groups as "name+speed"
void fmt_changed(int32_t m, char* out, size_t len) {
    size_t n = 0;
    out[0] = '\0';
    for (int b = 0; b < history::kChangedCount; ++b)
        if (m & (1 << b)) {
            const bool dir = (1 << b) == history::kChDirection;
            const int k = std::snprintf(out + n, len - n, "%s%s%s", n ? "+" : "", history::changed_str(b),
                                        !dir ? "" : m & history::kChNowCcw ? "(ccw)" : "(cw)");
            if (k < 0 || size_t(k) >= len - n) return;
            n += size_t(k);
        }
}
}  // namespace

void fmt_local_s(int64_t local, char (&out)[20]) {
    char m[17];
    sched_json::fmt_local(local, m);
    std::memcpy(out, m, 16);
    const int64_t s = local - sched::day_of(local) * int64_t(86400);
    const unsigned sec = static_cast<unsigned>(s % 60);
    out[16] = ':';
    out[17] = static_cast<char>('0' + sec / 10);
    out[18] = static_cast<char>('0' + sec % 10);
    out[19] = '\0';
}

void write_event(lgal::Json& j, const Event& e, int64_t local, bool leave_open) {
    char loc[20];
    fmt_local_s(local, loc);
    j.obj().kv("utc", static_cast<int64_t>(e.utc)).kv("local", loc).kv("kind", history::kind_str(e.kind));
    j.kv("pump", static_cast<int>(e.pump));
    if (e.source != history::Source::None) j.kv("source", history::source_str(e.source));
    j.kv("code", history::code_str(e.code));
    switch (e.kind) {
        case Kind::Dose:
        case Kind::Prime:
        case Kind::Drain:
        case Kind::CalibRun:
            j.kv("target_ml", ml(e.target_ul), 3).kv("done_ml", ml(e.done_ul), 3);
            // started over the lock time of this pump (user's choice)
            if (e.kind == Kind::Dose && (e.value & 0xFF)) j.kv("lock_overridden", static_cast<int64_t>(e.value & 0xFF));
            // (part of) the dose came from a container that is empty by calculation
            if (e.kind == Kind::Dose && (e.value & history::kDoseFromEmpty)) j.kv("from_empty", true);
            // what stopped the run (from 0.1.8)
            if (const char* f = history::run_fault(e)) j.kv("fault", f);
            break;
        case Kind::Skip:
            if (e.target_ul) j.kv("target_ml", ml(e.target_ul), 3);
            j.kv("count", static_cast<int64_t>(e.value));
            break;
        case Kind::Container:
            j.kv("remaining_ml", ml(e.value), 3).kv("capacity_ml", ml(e.target_ul), 3);
            // dosed or skipped since the container was empty (from 0.1.1)
            if (e.done_ul) j.kv("since_empty_ml", ml(e.done_ul), 3);
            break;
        case Kind::Calibration:
            j.kv("target_ml", ml(e.target_ul), 3).kv("measured_ml", ml(e.done_ul), 3).kv("ul_per_rev", e.value / 1000.0, 2);
            break;
        case Kind::Tube:
            j.kv("hours", static_cast<int64_t>(e.value));
            break;
        case Kind::Boost:
            j.kv("total_ml", ml(e.target_ul), 3);
            if (e.value > 0) j.kv("days", static_cast<int64_t>(e.value));
            if (e.value < 0) j.kv("doses", static_cast<int64_t>(-e.value));
            if (!is_code(e, "started")) j.kv("done_ml", ml(e.done_ul), 3);
            break;
        case Kind::Mode:
            j.kv("mode", mode_name(e.value));
            break;
        case Kind::Schedule:
            if (is_code(e, "set")) j.kv("daily_ml", ml(e.target_ul), 3).kv("doses", static_cast<int64_t>(e.value));
            break;
        case Kind::Locks:
            j.kv("rules", static_cast<int64_t>(e.value));
            break;
        case Kind::System:
            if (is_code(e, "boot")) {
                j.kv("reason", reset_str(e.value));
            } else if (is_code(e, "updated")) {
                char v[16], from[16];
                fmt_version(e.value, v);
                fmt_version(e.done_ul, from);
                j.kv("version", v);
                if (from[0]) j.kv("from", from);
            } else if (is_code(e, "channels")) {
                j.arr("pumps");
                for (int p = 0; p < kMaxPumps; ++p)
                    if (e.value & (1 << p)) j.v(p + 1);
                j.end();
            } else if (is_code(e, "settings") && area_str(e.value)[0]) {
                j.kv("area", area_str(e.value));
            }
            break;
        case Kind::Settings:
            if (e.value) {
                j.arr("changed");
                for (int b = 0; b < history::kChangedCount; ++b)
                    if (e.value & (1 << b)) j.v(history::changed_str(b));
                j.end();
                if (e.value & history::kChDirection) j.kv("direction", e.value & history::kChNowCcw ? "ccw" : "cw");
            }
            break;
        case Kind::Alarm:
        case Kind::AlarmEnd:
            break;
    }
    if (!leave_open) j.end();
}

bool parse_kinds(const char* s, uint32_t* out) {
    uint32_t m = 0;
    while (s && *s) {
        const char* comma = std::strchr(s, ',');
        const size_t n = comma ? size_t(comma - s) : std::strlen(s);
        char word[16];
        if (n == 0 || n >= sizeof(word)) return false;
        std::memcpy(word, s, n);
        word[n] = '\0';
        Kind k;
        if (!history::parse_kind(word, &k)) return false;
        m |= 1u << static_cast<uint8_t>(k);
        if (comma && !comma[1]) return false;  // trailing comma
        s = comma ? comma + 1 : nullptr;
    }
    *out = m;
    return true;
}

const char* csv_header() { return "utc,local,kind,pump,source,code,target_ml,done_ml,value\r\n"; }

size_t csv_line(const Event& e, int64_t local, char* out, size_t len) {
    char loc[20];
    fmt_local_s(local, loc);
    char value[128] = "";
    const auto append = [&value](const char* word) {
        const size_t n = std::strlen(value);
        std::snprintf(value + n, sizeof(value) - n, "%s%s", n ? " " : "", word);
    };
    switch (e.kind) {
        case Kind::Dose:  // pump whose lock time was passed over, "from_empty", cause of a fault
            if (e.value & 0xFF) std::snprintf(value, sizeof(value), "%ld", long(e.value & 0xFF));
            if (e.value & history::kDoseFromEmpty) append("from_empty");
            [[fallthrough]];
        case Kind::Prime:
        case Kind::Drain:
        case Kind::CalibRun:
            if (const char* f = history::run_fault(e)) append(f);
            break;
        case Kind::Container: std::snprintf(value, sizeof(value), "%.3f", ml(e.value)); break;
        case Kind::Calibration: std::snprintf(value, sizeof(value), "%.2f", e.value / 1000.0); break;
        case Kind::Tube:
        case Kind::Skip:
        case Kind::Boost:
        case Kind::Schedule:
        case Kind::Locks: std::snprintf(value, sizeof(value), "%ld", long(e.value)); break;
        case Kind::Mode: std::snprintf(value, sizeof(value), "%s", mode_name(e.value)); break;
        case Kind::System:
            if (is_code(e, "boot")) std::snprintf(value, sizeof(value), "%s", reset_str(e.value));
            else if (is_code(e, "updated")) {
                char v[16];
                fmt_version(e.value, v);
                std::snprintf(value, sizeof(value), "%s", v);
            } else if (is_code(e, "settings")) std::snprintf(value, sizeof(value), "%s", area_str(e.value));
            else if (e.value) std::snprintf(value, sizeof(value), "%ld", long(e.value));
            break;
        case Kind::Settings: fmt_changed(e.value, value, sizeof(value)); break;
        default: break;
    }
    const int n = std::snprintf(out, len, "%lu,%s,%s,%u,%s,%s,%.3f,%.3f,%s\r\n", static_cast<unsigned long>(e.utc), loc,
                                history::kind_str(e.kind), unsigned(e.pump), history::source_str(e.source),
                                history::code_str(e.code), ml(e.target_ul), ml(e.done_ul), value);
    return n > 0 && size_t(n) < len ? size_t(n) : 0;
}

void Daily::reset(int32_t today, int n_days) {
    *this = Daily{};
    days = n_days < 1 ? 1 : n_days > kMaxDays ? kMaxDays : n_days;
    first_day = today - days + 1;
}

void Daily::add(const Event& e, int64_t local) {
    if (e.pump < 1 || e.pump > kMaxPumps) return;
    const int32_t i = sched::day_of(local) - first_day;
    if (i < 0 || i >= days) return;
    const int p = e.pump - 1;
    if (e.kind == Kind::Dose) {
        dosed_ul[i][p] += e.done_ul;
        if (doses[i][p] < UINT16_MAX) ++doses[i][p];
    } else if (history::counted_skip(e)) {
        const uint32_t n = e.value > 0 ? uint32_t(e.value) : 1;
        skipped[i][p] = static_cast<uint16_t>(skipped[i][p] + n > UINT16_MAX ? UINT16_MAX : skipped[i][p] + n);
    }
}

void Daily::write(lgal::Json& j) const {
    j.arr("days");
    for (int i = 0; i < days; ++i) {
        char d[11];
        sched_json::fmt_date(first_day + i, d);
        j.obj().kv("date", d);
        j.arr("ml");
        for (int p = 0; p < kMaxPumps; ++p) j.v(ml(dosed_ul[i][p]), 3);
        j.end().arr("doses");
        for (int p = 0; p < kMaxPumps; ++p) j.v(static_cast<int>(doses[i][p]));
        j.end().arr("skipped");
        for (int p = 0; p < kMaxPumps; ++p) j.v(static_cast<int>(skipped[i][p]));
        j.end().end();
    }
    j.end();
}

}  // namespace doser::history_json
