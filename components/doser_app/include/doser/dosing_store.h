// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
// Persistence of the dosing data.
//
//  * Settings (rarely changed): NVS namespace "dose"
//      "eng"     engineering parameters (global)
//      "p0".."p4" pump master data
//  * Run state (before and after every run): EEPROM AT24C32 and a copy in NVS
//    (state_store.h)
//      0x000 + pump * 320 + slot * 160   (used up to 0x63F)
//      0xFE0..0xFFF                      self test (eeprom.h)
//      "s0".."s4"                        copy

#include "doser/dosing_core.h"
#include "esp_err.h"

namespace doser::dosing_store {

void load_engineering(dose::Engineering* e);
esp_err_t save_engineering(const dose::Engineering& e);

void load_settings(int pump, dose::PumpSettings* p);
esp_err_t save_settings(int pump, const dose::PumpSettings& p);

// false = no valid record found (nothing is changed). alarm: see dose::dose_alarm()
bool load_state(int pump, dose::PumpState* s, dose::RunningDose* running, uint8_t* alarm);
esp_err_t save_state(int pump, const dose::PumpState& s, const dose::RunningDose& running, uint8_t alarm);
bool copy_state(int pump);  // copy in NVS; true = it was behind

}  // namespace doser::dosing_store
