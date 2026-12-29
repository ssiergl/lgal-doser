// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

#include "doser/schedule_store.h"

#include <cstdio>

#include "doser/state_store.h"
#include "lgal/nvs_blob.h"

namespace doser::schedule_store {

namespace {
namespace nvs_blob = lgal::nvs_blob;
constexpr const char* kNs = "sched";
constexpr uint16_t kVersion = 1;
constexpr uint16_t kScheduleVersion = 2;  // 2: one plan per pump (version 1 had programs)
constexpr uint16_t kEepromBase = 0x640;  // behind the dosing records (0x000..0x63F)
constexpr uint16_t kSlotSize = 96;       // 3 EEPROM pages per record
static_assert(sizeof(sched::RunRecord) <= kSlotSize);
static_assert(kEepromBase + sched::kPumps * 2 * kSlotSize <= 0xFE0, "collides with the EEPROM self test");

StateStore<sched::RunRecord> s_run({"sched_store", kEepromBase, kSlotSize, kNs, 'r'});

void key(char* buf, size_t len, char prefix, int pump) { snprintf(buf, len, "%c%d", prefix, pump); }
}  // namespace

void load_config(sched::Config* c) {
    sched::Config v;
    if (nvs_blob::load(kNs, "cfg", kVersion, &v) && sched::validate(v) == nullptr) *c = v;
}

esp_err_t save_config(const sched::Config& c) { return nvs_blob::save(kNs, "cfg", kVersion, c); }

void load_locks(sched::Locks* l) {
    sched::Locks v;
    if (nvs_blob::load(kNs, "locks", kVersion, &v) && v.count <= sched::kMaxLocks) *l = v;
}

esp_err_t save_locks(const sched::Locks& l) { return nvs_blob::save(kNs, "locks", kVersion, l); }

void load_schedule(int pump, sched::PumpSchedule* s) {
    char k[4];
    key(k, sizeof(k), 'p', pump);
    sched::PumpSchedule v;
    if (nvs_blob::load(kNs, k, kScheduleVersion, &v) && v.kind <= sched::Kind::Times && v.time_count <= sched::kMaxTimes)
        *s = v;
}

esp_err_t save_schedule(int pump, const sched::PumpSchedule& s) {
    char k[4];
    key(k, sizeof(k), 'p', pump);
    return nvs_blob::save(kNs, k, kScheduleVersion, s);
}

bool load_run(int pump, sched::RunState* s, bool* older) {
    sched::RunRecord r;
    if (!s_run.load(pump, &r, older)) return false;
    *s = r.state;
    return true;
}

esp_err_t save_run(int pump, const sched::RunState& s) {
    sched::RunRecord r;
    sched::seal(r, s_run.next_seq(pump), s);
    return s_run.save(pump, r);
}

bool copy_run(int pump) { return s_run.copy(pump); }

}  // namespace doser::schedule_store
