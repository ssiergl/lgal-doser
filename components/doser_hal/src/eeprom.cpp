// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

#include "doser/eeprom.h"

#include <algorithm>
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

i2c_master_dev_handle_t s_eeprom = nullptr;
// One access at a time: a read does not run into the write cycle of another
// task's write, and a write does not mix its pages with the erase
SemaphoreHandle_t s_mx = nullptr;
bool s_erased = false;  // no write after the erase (factory reset) until the restart

struct Excl {
    Excl() { xSemaphoreTake(s_mx, portMAX_DELAY); }
    ~Excl() { xSemaphoreGive(s_mx); }
};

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
}  // namespace

esp_err_t init() {
    if (!i2c::probe(kAddr)) {
        ESP_LOGW(TAG, "AT24C32 (0x57) not found");
        return ESP_ERR_NOT_FOUND;
    }
    if (!s_mx && !(s_mx = xSemaphoreCreateMutex())) return ESP_ERR_NO_MEM;
    ESP_RETURN_ON_ERROR(i2c::add_device(kAddr, &s_eeprom), TAG, "device");
    ESP_LOGI(TAG, "AT24C32 found");
    return ESP_OK;
}

bool present() { return s_eeprom != nullptr; }

esp_err_t read(uint16_t addr, void* data, size_t len) {
    if (!s_eeprom) return ESP_ERR_INVALID_STATE;
    if (addr + len > kSize) return ESP_ERR_INVALID_SIZE;
    const uint8_t a[2] = {static_cast<uint8_t>(addr >> 8), static_cast<uint8_t>(addr)};
    Excl x;
    return i2c_master_transmit_receive(s_eeprom, a, 2, static_cast<uint8_t*>(data), len, i2c::kTimeoutMs);
}

esp_err_t write(uint16_t addr, const void* data, size_t len) {
    if (!s_eeprom) return ESP_ERR_INVALID_STATE;
    if (addr + len > kSize) return ESP_ERR_INVALID_SIZE;
    Excl x;
    if (s_erased) return ESP_ERR_INVALID_STATE;
    return write_pages(addr, static_cast<const uint8_t*>(data), len);
}

esp_err_t erase() {
    if (!s_eeprom) return ESP_ERR_INVALID_STATE;
    Excl x;
    s_erased = true;  // also if a page fails: the reset goes on
    uint8_t ff[kPage];
    std::memset(ff, 0xFF, sizeof(ff));
    for (size_t a = 0; a < kSize; a += kPage)
        ESP_RETURN_ON_ERROR(write_pages(static_cast<uint16_t>(a), ff, kPage), TAG, "erase");
    return ESP_OK;
}

esp_err_t self_test() {
    constexpr uint16_t kTestAddr = kSize - kPage;
    uint8_t saved[kPage], pattern[kPage], check[kPage];
    ESP_RETURN_ON_ERROR(read(kTestAddr, saved, kPage), TAG, "save");
    for (size_t i = 0; i < kPage; ++i) pattern[i] = static_cast<uint8_t>(0xA5 ^ (i * 37));
    esp_err_t err = write(kTestAddr, pattern, kPage);
    if (err == ESP_OK) err = read(kTestAddr, check, kPage);
    if (err == ESP_OK && std::memcmp(pattern, check, kPage) != 0) err = ESP_ERR_INVALID_CRC;
    const esp_err_t restore = write(kTestAddr, saved, kPage);
    return err != ESP_OK ? err : restore;
}

}  // namespace doser::eeprom
