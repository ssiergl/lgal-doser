// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
// Persistence of the schedules.
//
//  * Configuration (changed by the user): NVS namespace "sched"
//      "cfg"       scheduler parameters (engineering area)
//      "locks"     lock times between pumps + manual-dose policy
//      "p0".."p4"  plan per pump (blob version 2; older versions are dropped)
//  * Run state (after every processed slot): EEPROM AT24C32, behind the dosing
//    records, and a copy in NVS (state_store.h)
//      0x640 + pump * 192 + slot * 96   (used up to 0x9FF)
//      "r0".."r4"                       copy

#include "doser/schedule_core.h"
#include "esp_err.h"

namespace doser::schedule_store {

void load_config(sched::Config* c);
esp_err_t save_config(const sched::Config& c);

void load_locks(sched::Locks* l);
esp_err_t save_locks(const sched::Locks& l);

void load_schedule(int pump, sched::PumpSchedule* s);
esp_err_t save_schedule(int pump, const sched::PumpSchedule& s);

// false = no valid record found (s and older stay unchanged). *older: a copy, the last doses may be
// missing in it (the EEPROM does not answer)
bool load_run(int pump, sched::RunState* s, bool* older);
esp_err_t save_run(int pump, const sched::RunState& s);
bool copy_run(int pump);  // copy in NVS; true = it was behind

}  // namespace doser::schedule_store
