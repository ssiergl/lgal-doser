// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
// AT24C32 (0x57) on the clock module, at the I²C bus of the core
// (lgal/i2c_bus.h): 4 KB EEPROM (1 M write cycles) for frequently changed
// state: run state of the pumps (container level, retraction, daily amounts)
// and progress of the schedules.

#include <cstddef>
#include <cstdint>

#include "esp_err.h"

namespace doser::eeprom {
constexpr uint8_t kAddr = 0x57;
constexpr size_t kSize = 4096;
constexpr size_t kPage = 32;

// One access at a time: a read, a write (all its pages) or the erase. Each makes
// several tries: an error means that the chip does not answer, not that one
// transfer was disturbed.
esp_err_t init();  // after lgal::i2c::init()
bool present();    // found at the start
bool ok();         // present, and the last access worked
void recheck();    // tests it again if it does not work, for ok()
esp_err_t read(uint16_t addr, void* data, size_t len);
// Reads back what it wrote: ESP_ERR_INVALID_CRC if the chip did not keep it
esp_err_t write(uint16_t addr, const void* data, size_t len);
// Write/read test on the last page, content is restored
esp_err_t self_test();
// Whole EEPROM to 0xFF (factory reset). Every later write is refused
// (ESP_ERR_INVALID_STATE) until the restart: what a task still saves must not
// bring an old state back.
esp_err_t erase();
}  // namespace doser::eeprom
