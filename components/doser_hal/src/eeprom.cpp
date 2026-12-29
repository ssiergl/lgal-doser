// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

#include "doser/eeprom.h"

#include <algorithm>
#include <atomic>
#include <cstring>

#include "driver/i2c_master.h"
#include "esp_check.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lgal/i2c_bus.h"

namespace doser::eeprom {

namespace {
constexpr const char* TAG = "eeprom";
namespace i2c = lgal::i2c;

// Tries of an access and the pause between two; more patience at the start
constexpr int kTries = 3, kStartTries = 10;
constexpr int kPauseMs = 10, kStartPauseMs = 20;

i2c_master_dev_handle_t s_eeprom = nullptr;
std::atomic<bool> s_ok{false};  // the last access worked
// One access at a time: a read does not run into the write cycle of another
// task's write, and a write does not mix its pages with the erase
SemaphoreHandle_t s_mx = nullptr;
bool s_erased = false;  // no write after the erase (factory reset) until the restart

struct Excl {
    Excl() { xSemaphoreTake(s_mx, portMAX_DELAY); }
    ~Excl() { xSemaphoreGive(s_mx); }
};

template <typename Access>
esp_err_t tries(int n, int pause_ms, Access access) {
    esp_err_t err = access();
    while (err != ESP_OK && --n > 0) {
        vTaskDelay(pdMS_TO_TICKS(pause_ms));
        err = access();
    }
    return err;
}

esp_err_t wait_ready() {
    // Write cycle max. 10 ms; the chip only answers again afterwards (ACK polling)
    for (int i = 0; i < 20; ++i) {
        if (i2c::probe(kAddr)) return ESP_OK;
        vTaskDelay(pdMS_TO_TICKS(1));
    }
    return ESP_ERR_TIMEOUT;
}

esp_err_t write_pages(uint16_t addr, const uint8_t* src, size_t len) {
    while (len) {
        // Page writes must not cross a 32-byte boundary
        const size_t chunk = std::min(len, kPage - (addr % kPage));
        uint8_t buf[2 + kPage];
        buf[0] = static_cast<uint8_t>(addr >> 8);
        buf[1] = static_cast<uint8_t>(addr);
        std::memcpy(buf + 2, src, chunk);
        ESP_RETURN_ON_ERROR(i2c_master_transmit(s_eeprom, buf, chunk + 2, i2c::kTimeoutMs), TAG, "write");
        ESP_RETURN_ON_ERROR(wait_ready(), TAG, "busy");
        addr = static_cast<uint16_t>(addr + chunk);
        src += chunk;
        len -= chunk;
    }
    return ESP_OK;
}

esp_err_t read_bytes(uint16_t addr, uint8_t* data, size_t len) {
    const uint8_t a[2] = {static_cast<uint8_t>(addr >> 8), static_cast<uint8_t>(addr)};
    return i2c_master_transmit_receive(s_eeprom, a, 2, data, len, i2c::kTimeoutMs);
}

// Is it there? The chip also acknowledges what it does not keep.
esp_err_t compare(uint16_t addr, const uint8_t* src, size_t len) {
    uint8_t back[kPage];
    for (size_t at = 0; at < len; at += kPage) {
        const size_t chunk = std::min(len - at, kPage);
        ESP_RETURN_ON_ERROR(read_bytes(static_cast<uint16_t>(addr + at), back, chunk), TAG, "read back");
        if (std::memcmp(back, src + at, chunk) != 0) return ESP_ERR_INVALID_CRC;
    }
    return ESP_OK;
}
}  // namespace

esp_err_t init() {
    if (tries(kStartTries, kStartPauseMs, [] { return i2c::probe(kAddr) ? ESP_OK : ESP_ERR_NOT_FOUND; }) != ESP_OK) {
        ESP_LOGW(TAG, "AT24C32 (0x57) not found");
        return ESP_ERR_NOT_FOUND;
    }
    if (!s_mx && !(s_mx = xSemaphoreCreateMutex())) return ESP_ERR_NO_MEM;
    ESP_RETURN_ON_ERROR(i2c::add_device(kAddr, &s_eeprom), TAG, "device");
    s_ok = true;
    ESP_LOGI(TAG, "AT24C32 found");
    return ESP_OK;
}

bool present() { return s_eeprom != nullptr; }
bool ok() { return s_ok; }

void recheck() {
    if (s_eeprom && !s_ok && self_test() == ESP_OK) ESP_LOGI(TAG, "AT24C32 works again");
}

esp_err_t read(uint16_t addr, void* data, size_t len) {
    if (!s_eeprom) return ESP_ERR_INVALID_STATE;
    if (addr + len > kSize) return ESP_ERR_INVALID_SIZE;
    Excl x;
    const esp_err_t err =
        tries(kTries, kPauseMs, [&] { return read_bytes(addr, static_cast<uint8_t*>(data), len); });
    s_ok = err == ESP_OK;
    return err;
}

esp_err_t write(uint16_t addr, const void* data, size_t len) {
    if (!s_eeprom) return ESP_ERR_INVALID_STATE;
    if (addr + len > kSize) return ESP_ERR_INVALID_SIZE;
    const auto* src = static_cast<const uint8_t*>(data);
    Excl x;
    if (s_erased) return ESP_ERR_INVALID_STATE;
    const esp_err_t err = tries(kTries, kPauseMs, [&] {
        const esp_err_t e = write_pages(addr, src, len);
        return e == ESP_OK ? compare(addr, src, len) : e;
    });
    s_ok = err == ESP_OK;
    return err;
}

esp_err_t erase() {
    if (!s_eeprom) return ESP_ERR_INVALID_STATE;
    Excl x;
    s_erased = true;  // also if a page fails: the reset goes on
    uint8_t ff[kPage];
    std::memset(ff, 0xFF, sizeof(ff));
    for (size_t a = 0; a < kSize; a += kPage) {
        const auto page = [&] { return write_pages(static_cast<uint16_t>(a), ff, kPage); };
        ESP_RETURN_ON_ERROR(tries(kTries, kPauseMs, page), TAG, "erase");
    }
    return ESP_OK;
}

esp_err_t self_test() {
    constexpr uint16_t kTestAddr = kSize - kPage;
    uint8_t saved[kPage], pattern[kPage];
    ESP_RETURN_ON_ERROR(read(kTestAddr, saved, kPage), TAG, "save");
    for (size_t i = 0; i < kPage; ++i) pattern[i] = static_cast<uint8_t>(0xA5 ^ (i * 37));
    const esp_err_t err = write(kTestAddr, pattern, kPage);
    const esp_err_t restore = write(kTestAddr, saved, kPage);
    // a chip that keeps nothing "takes" its old content back: that proves nothing
    if (err != ESP_OK) s_ok = false;
    return err != ESP_OK ? err : restore;
}

}  // namespace doser::eeprom
