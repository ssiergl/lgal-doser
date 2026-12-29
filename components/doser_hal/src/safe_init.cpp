// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

#include "doser/safe_init.h"

#include <atomic>

#include "doser/pins.h"
#include "driver/gpio.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_private/esp_gpio_reserve.h"
#include "soc/gpio_reg.h"
#include "soc/soc.h"

// Crash: drivers off before anything else. ESP-IDF writes the crash report (serial console, core
// dump in the flash) before it restarts. The step clocks run in hardware and go on by themselves
// meanwhile, so a pump that was running would dose on without anyone counting. Linked in front of
// ESP-IDF's handler with --wrap (CMakeLists.txt); without that option the firmware does not link.
extern "C" {
void __real_esp_panic_handler(void* info);
void __wrap_esp_panic_handler(void* info);
void IRAM_ATTR __wrap_esp_panic_handler(void* info) {
    static_assert(doser::pins::kDriverEnable < 32, "GPIO_OUT_W1TS_REG holds GPIO 0-31");
    REG_WRITE(GPIO_OUT_W1TS_REG, 1u << doser::pins::kDriverEnable);  // only the register: nothing else is safe here
    __real_esp_panic_handler(info);
}
}

namespace doser {

namespace {
constexpr const char* TAG = "doser_hal";
std::atomic<bool> s_enabled{false};
}  // namespace

void safe_init() {
    // Set the level first, then switch to output -> no glitch on EN
    gpio_set_level(pins::kDriverEnable, 1);
    gpio_config_t en{};
    en.pin_bit_mask = 1ULL << pins::kDriverEnable;
    en.mode = GPIO_MODE_OUTPUT;
    en.pull_up_en = GPIO_PULLUP_DISABLE;  // external 10k pull-up present
    en.pull_down_en = GPIO_PULLDOWN_DISABLE;
    en.intr_type = GPIO_INTR_DISABLE;
    gpio_config(&en);
    gpio_set_level(pins::kDriverEnable, 1);
    s_enabled = false;

    uint64_t step_mask = 0;
    for (auto pin : pins::kStep) {
        gpio_set_level(pin, 0);
        step_mask |= 1ULL << pin;
    }
    gpio_config_t step{};
    step.pin_bit_mask = step_mask;
    step.mode = GPIO_MODE_OUTPUT;
    step.pull_up_en = GPIO_PULLUP_DISABLE;
    step.pull_down_en = GPIO_PULLDOWN_DISABLE;
    step.intr_type = GPIO_INTR_DISABLE;
    gpio_config(&step);
    for (auto pin : pins::kStep) gpio_set_level(pin, 0);
    // Since ESP-IDF 6.1 gpio_config() reserves every output pin. The step clocks (RMT, MCPWM)
    // take these pins over later and reserve them themselves; give the reservation back so they
    // do not report a conflict. Only the bookkeeping changes, the pins stay LOW outputs.
    esp_gpio_revoke(step_mask);

    ESP_LOGI(TAG, "Drivers disabled (EN=HIGH), STEP pins LOW");
}

void release_driver_enable() {
    gpio_config_t en{};
    en.pin_bit_mask = 1ULL << pins::kDriverEnable;
    en.mode = GPIO_MODE_INPUT;
    en.pull_up_en = GPIO_PULLUP_DISABLE;
    en.pull_down_en = GPIO_PULLDOWN_DISABLE;
    en.intr_type = GPIO_INTR_DISABLE;
    gpio_config(&en);
    s_enabled = false;
    ESP_LOGI(TAG, "EN released (board without 24 V)");
}

void set_drivers_enabled(bool enabled) {
    gpio_set_level(pins::kDriverEnable, enabled ? 0 : 1);
    s_enabled = enabled;
}

bool drivers_enabled() { return s_enabled; }

}  // namespace doser
