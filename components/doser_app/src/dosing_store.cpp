// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

#include "doser/dosing_store.h"

#include <cstdio>

#include "doser/limits.h"
#include "doser/state_store.h"
#include "lgal/nvs_blob.h"

namespace doser::dosing_store {

namespace {
namespace nvs_blob = lgal::nvs_blob;
constexpr const char* kNs = "dose";
constexpr uint16_t kVersion = 1;

StateStore<dose::Record> s_state({"dose_store", 0x000, sizeof(dose::Record), kNs, 's'});

template <typename T>
bool nvs_load(const char* key, T* out) {
    return nvs_blob::load(kNs, key, kVersion, out);
}

template <typename T>
esp_err_t nvs_save(const char* key, const T& v) {
    return nvs_blob::save(kNs, key, kVersion, v);
}

void key(char* buf, size_t len, char prefix, int pump) { snprintf(buf, len, "%c%d", prefix, pump); }
}  // namespace

void load_engineering(dose::Engineering* e) {
    dose::Engineering v;
    if (nvs_load("eng", &v) && dose::validate(v, kMaxRpm) == nullptr) *e = v;
}

esp_err_t save_engineering(const dose::Engineering& e) { return nvs_save("eng", e); }

void load_settings(int pump, dose::PumpSettings* p) {
    char k[4];
    key(k, sizeof(k), 'p', pump);
    if (!nvs_load(k, p)) return;
    p->name[sizeof(p->name) - 1] = 0;
    // stored before the reminder: the byte was padding
    if (p->recal_months > dose::kMaxRecalMonths) p->recal_months = dose::PumpSettings{}.recal_months;
    // stored before 0.1.1: the byte was padding
    if (p->on_empty > dose::OnEmpty::Pause) p->on_empty = dose::OnEmpty::Continue;
}

esp_err_t save_settings(int pump, const dose::PumpSettings& p) {
    char k[4];
    key(k, sizeof(k), 'p', pump);
    return nvs_save(k, p);
}

bool load_state(int pump, dose::PumpState* s, dose::RunningDose* running, uint8_t* alarm) {
    dose::Record r;
    bool older = false;  // the log tells it, the engine goes on with it all the same
    if (!s_state.load(pump, &r, &older)) return false;
    *s = r.state;
    *running = dose::running_dose(r);
    *alarm = dose::dose_alarm(r);
    return true;
}

esp_err_t save_state(int pump, const dose::PumpState& s, const dose::RunningDose& running, uint8_t alarm) {
    dose::Record r;
    dose::seal(r, s_state.next_seq(pump), s, running, alarm);
    return s_state.save(pump, r);
}

bool copy_state(int pump) { return s_state.copy(pump); }

}  // namespace doser::dosing_store
