// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
// Upper bounds of one device.

#include <cstdint>

namespace doser {

// Number of pumps. Stored records, backups, the API and the web UI are sized
// for it. A board has 1..kMaxPumps pumps (doser/pins.h), and of those only the
// fitted ones are used (doser/hwconfig.h).
inline constexpr int kMaxPumps = 5;

// Highest pump speed: the Kamoer KPHM100 conveys linearly up to it.
inline constexpr uint16_t kMaxRpm = 600;

// Highest rate of the step clocks [steps/s] (doser/ramp.h)
inline constexpr uint32_t kMaxSps = 100000;

// Highest speed with that many steps per revolution: kMaxRpm with up to 32 microsteps (200 full
// steps), then what the step clocks can do: 468 rpm with 64, 234 with 128, 117 with 256.
constexpr uint16_t max_rpm(uint32_t steps_per_rev) {
    const uint32_t rpm = steps_per_rev ? kMaxSps * 60 / steps_per_rev : kMaxRpm;
    return rpm < kMaxRpm ? static_cast<uint16_t>(rpm) : kMaxRpm;
}

}  // namespace doser
