// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
// Host stub: counts how often a task told the watchdog that it goes on
#include <atomic>

#include "esp_err.h"
struct TaskWdt {
    static inline std::atomic<int> resets{0};
};
inline esp_err_t esp_task_wdt_add(void*) { return ESP_OK; }
inline esp_err_t esp_task_wdt_reset() {
    ++TaskWdt::resets;
    return ESP_OK;
}
