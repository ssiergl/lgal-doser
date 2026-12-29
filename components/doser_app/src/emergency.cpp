// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

#include "doser/emergency.h"

namespace doser::emergency {

namespace {
constexpr uint32_t kKey = 0x4C47414C;

void set(Memory& m, uint32_t crashes) {
    m.crashes = crashes;
    m.check = crashes ^ kKey;
}
}  // namespace

bool begin(Memory& m, Start start) {
    uint32_t n = m.check == (m.crashes ^ kKey) ? m.crashes : 0;
    if (start == Start::Crash) ++n;
    if (start == Start::Other) n = 0;
    set(m, n);
    return n / kCrashes % 2 == 1;
}

bool poll(Memory& m, bool emergency, int64_t uptime_s, bool busy) {
    if (!emergency) {
        if (m.crashes && uptime_s >= kStableS) clear(m);
        return false;
    }
    if (uptime_s < kRetryS || busy) return false;
    set(m, kCrashes - 1);  // the next crash leads back at once
    return true;
}

void clear(Memory& m) { set(m, 0); }

}  // namespace doser::emergency
