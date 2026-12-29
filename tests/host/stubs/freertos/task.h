// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <setjmp.h>

#include <cstdlib>

#include "freertos/FreeRTOS.h"
typedef void (*TaskFunction_t)(void*);
// The test remembers the task function and runs it with run_once(): vTaskDelay jumps out of its
// endless loop, so that it makes one pass per call. A jump, as an exception costs a hundred times
// as much; nothing with a destructor may live where a task waits.
struct TaskPass {
    static inline jmp_buf back;
    static inline bool running = false;
};
inline void task_yield() {
    if (!TaskPass::running) std::abort();  // a delay outside of a task
    _longjmp(TaskPass::back, 1);
}
inline void run_once(TaskFunction_t fn) {
    TaskPass::running = true;
    if (_setjmp(TaskPass::back) == 0) fn(nullptr);
    TaskPass::running = false;
}
BaseType_t xTaskCreate(TaskFunction_t fn, const char*, uint32_t, void*, int, void*);
inline void vTaskDelay(TickType_t) { task_yield(); }
// Notifications: only for modules whose task the test does not run
enum eNotifyAction { eSetBits };
inline BaseType_t xTaskNotify(TaskHandle_t, uint32_t, eNotifyAction) { return pdPASS; }
inline BaseType_t xTaskNotifyWait(uint32_t, uint32_t, uint32_t*, TickType_t) {
    task_yield();
    return pdPASS;
}
