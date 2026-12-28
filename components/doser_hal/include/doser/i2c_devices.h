// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
// I²C bus (SDA GPIO8, SCL GPIO14, 4.7 kΩ on the board) with
//   DS3231 (0x68)   real-time clock, stores UTC
//   AT24C32 (0x57)  4 KB EEPROM (1 M write cycles) for frequently changed
//                   state: run state of the pumps (container level,
//                   retraction, daily amounts) and progress of the schedules
// Connector J16 brings the bus out for later extensions (display).

#include <cstddef>
#include <cstdint>

#include "esp_err.h"

namespace doser::i2c {
esp_err_t init();  // logs a bus scan once
bool probe(uint8_t addr);
void scan();  // logs every address that answers
}  // namespace doser::i2c

namespace doser::rtc {
constexpr uint8_t kAddr = 0x68;

esp_err_t init();
bool present();
// time_lost = oscillator stopped (battery empty/missing) -> value unusable
esp_err_t read(int64_t* utc, bool* time_lost);
esp_err_t write(int64_t utc);  // also clears the "time lost" flag
esp_err_t temperature(float* celsius);
esp_err_t aging(int8_t* offset);
esp_err_t set_aging(int8_t offset);  // drift fine adjustment, ~0.1 ppm/LSB
// The oscillator had stopped when init() ran (battery empty or missing while
// the device was off); write() clears the flag in the chip, not this value
bool lost_at_boot();
// Waits for the next RTC second (max. 1.5 s) and returns RTC time minus
// system time at that edge in ms (resolution about 1 ms). An RTC that is off
// by more than 24 days is reported with the limits of int32.
esp_err_t edge_offset(int32_t* offset_ms);
// Writes the system time exactly at the start of a system second, so the
// RTC second runs in phase with it (blocks up to 1 s)
esp_err_t write_aligned();
}  // namespace doser::rtc

namespace doser::eeprom {
constexpr uint8_t kAddr = 0x57;
constexpr size_t kSize = 4096;
constexpr size_t kPage = 32;

// One access at a time: a read, a write (all its pages) or the erase
esp_err_t init();
bool present();
esp_err_t read(uint16_t addr, void* data, size_t len);
esp_err_t write(uint16_t addr, const void* data, size_t len);
// Write/read test on the last page, content is restored
esp_err_t self_test();
// Whole EEPROM to 0xFF (factory reset). Every later write is refused
// (ESP_ERR_INVALID_STATE) until the restart: what a task still saves must not
// bring an old state back.
esp_err_t erase();
}  // namespace doser::eeprom
