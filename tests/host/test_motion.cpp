// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

// Host tests for the motion layer (doser/motion.h): motion.cpp unchanged with real threads
// (tests/host/stubs_threads); drivers, EN and step clocks are fakes.
//  - A lock that comes while run() sets up a driver must hold: once lock() has returned, no pump
//    runs and EN is off.
//  - A pump never turns the wrong way because a datagram to its driver got lost.
//  - A motor that is not connected stops the move, one that turns never does.
//  - How long a driver has been silent, for the alarm.
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <thread>

#include "doser/motion.h"
#include "doser/pins.h"
#include "doser/safe_init.h"
#include "doser/stepgen.h"
#include "doser/tmc2209.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"

using namespace doser;
using motion::LockBy;

static int g_checks = 0, g_fail = 0;
#define CHECK(cond)                                                          \
    do {                                                                     \
        ++g_checks;                                                          \
        if (!(cond)) {                                                       \
            ++g_fail;                                                        \
            std::printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);    \
        }                                                                    \
    } while (0)

bool g_log_verbose = false;
static const auto g_t0 = std::chrono::steady_clock::now();
int64_t esp_timer_get_time() {
    return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - g_t0).count();
}

namespace {
std::atomic<bool> g_en{false};
std::atomic<int> g_en_offs{0};          // calls of set_drivers_enabled(false)
std::atomic<int> g_tunings{0};          // IHOLD_IRUN writes with hold = run current (StealthChop tuning)
std::atomic<uint32_t> g_ihold_irun{0};  // last IHOLD_IRUN write
// Called once in the next set_drivers_enabled(true), before or after EN goes on
std::function<void()> g_hook;
bool g_hook_after_on = false;

bool tuning_value(uint32_t ihold_irun) { return (ihold_irun & 0x1F) == (ihold_irun >> 8 & 0x1F); }

// What the TMC2209 of a pump holds in its registers
struct FakeDriver {
    std::atomic<uint32_t> reg[128]{};
    std::atomic<int> lose_gconf{0};  // so many writes of GCONF get lost: the driver keeps the old value
    std::atomic<int> samples{0};     // how often the motion task looked at the running pump
    std::atomic<bool> mute{false};   // does not answer
};
FakeDriver g_driver[kMaxPumps];

FakeDriver& driver_at(const TmcBus* bus, uint8_t addr) {
    static const TmcBus* first = bus;  // the first one asked for is pump 1, on bus A
    const int b = bus == first ? 0 : 1;
    for (int i = 0; i < pins::kPumpCount; ++i)
        if (pins::kTmc[i].bus == b && pins::kTmc[i].addr == addr) return g_driver[i];
    std::abort();
}
}  // namespace

namespace doser {
void set_drivers_enabled(bool on) {
    if (on && g_hook) {
        const auto hook = std::move(g_hook);
        g_hook = nullptr;
        if (!g_hook_after_on) hook();
        g_en = true;
        if (g_hook_after_on) hook();
        return;
    }
    if (!on) ++g_en_offs;
    g_en = on;
}
bool drivers_enabled() { return g_en; }

esp_err_t TmcBus::init(uart_port_t, gpio_num_t, gpio_num_t, uint32_t) { return ESP_OK; }
esp_err_t Tmc2209::probe(uint8_t* version) {
    if (driver_at(bus_, addr_).mute) return ESP_ERR_TIMEOUT;
    if (version) *version = 0x21;
    return ESP_OK;
}
esp_err_t Tmc2209::apply(const tmc::DriverRegs& r) {
    FakeDriver& d = driver_at(bus_, addr_);
    if (d.mute || d.lose_gconf > 0) return ESP_FAIL;  // reads GCONF back as well
    d.reg[tmc::reg::GCONF] = r.gconf;
    return ESP_OK;
}
esp_err_t Tmc2209::write(uint8_t reg, uint32_t value) {
    if (reg == tmc::reg::IHOLD_IRUN) {
        if (tuning_value(value)) ++g_tunings;
        g_ihold_irun = value;
    }
    FakeDriver& d = driver_at(bus_, addr_);
    if (reg == tmc::reg::GCONF && d.lose_gconf > 0) {
        --d.lose_gconf;
        return ESP_OK;  // nobody notices: a write has no reply
    }
    d.reg[reg] = value;
    return ESP_OK;
}
esp_err_t Tmc2209::read(uint8_t reg, uint32_t* value) {
    FakeDriver& d = driver_at(bus_, addr_);
    if (d.mute) return ESP_ERR_TIMEOUT;
    if (reg == tmc::reg::SG_RESULT) ++d.samples;  // read while the pump runs only
    *value = d.reg[reg];
    return ESP_OK;
}

namespace step {
struct FakeChannel : Channel {
    std::atomic<bool> running{false};
    std::atomic<int> starts{0};
    std::atomic<uint32_t> pos{0};
    uint32_t steps = 0;
    esp_err_t start(const RampParams& move) override {
        steps = move.steps;
        pos = 0;
        ++starts;
        running = true;
        return ESP_OK;
    }
    void stop(bool) override { running = false; }
    bool busy() const override { return running; }
    uint32_t position() const override { return pos; }
    uint32_t target() const override { return steps; }
    uint32_t velocity() const override { return 0; }
    const char* kind() const override { return "fake"; }
};
static FakeChannel g_channel[kMaxPumps];
esp_err_t init() { return ESP_OK; }
Channel* channel(int i) { return i >= 0 && i < kMaxPumps ? &g_channel[i] : nullptr; }
}  // namespace step
}  // namespace doser

namespace {
const motion::Move kMove{3200, 1000, 0, 0, false};
const motion::Move kBack{-800, 1000, 0, 0, false};
std::thread g_locker;

step::FakeChannel& pump(int i) { return step::g_channel[i]; }

bool any_pump_running() {
    for (const auto& ch : step::g_channel)
        if (ch.busy()) return true;
    return false;
}

// lock(true, by) from another thread, as the supply watch or the OTA task does. Waits (at most
// 2 s) until it has stopped the pumps and switched EN off: lock() does that at once, before it
// waits for a run() that is setting up a driver.
bool lock_from_other_thread(LockBy by) {
    const int offs = g_en_offs;
    g_locker = std::thread([by] { motion::lock(true, by); });
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (g_en_offs == offs) {
        if (std::chrono::steady_clock::now() > until) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return true;
}

bool wait_for(const std::function<bool()>& ok, int ms) {
    const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    while (!ok()) {
        if (std::chrono::steady_clock::now() > until) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return true;
}

struct LockedRun {
    esp_err_t err;
    bool lock_came;  // the lock came while run() set up the driver
    bool at_once;    // lock() stopped the pumps and switched EN off without waiting for run()
    bool stopped;    // ...and no pump was running any more then
};

// Moves pump i; the lock comes from another thread in run()'s next set_drivers_enabled(true),
// just before EN goes on or just after. Returns once run() and lock() have both returned.
LockedRun run_with_lock(int i, LockBy by, bool after_on) {
    LockedRun r{};
    g_hook_after_on = after_on;
    g_hook = [&r, by] {
        r.lock_came = true;
        r.at_once = lock_from_other_thread(by);
        r.stopped = !any_pump_running();
    };
    r.err = motion::run(i, kMove);
    g_hook = nullptr;
    if (g_locker.joinable()) g_locker.join();
    return r;
}
}  // namespace

// Board without 24 V: the motion layer is never started (no mutex), the OTA lock and the factory
// reset lock all the same
static void test_lock_without_init() {
    std::printf("Motion: lock without init\n");
    motion::lock(true, LockBy::Ota);
    CHECK(motion::locked() && !g_en);
    motion::lock(false, LockBy::Ota);
    CHECK(!motion::locked());
}

static void test_lock_reasons() {
    std::printf("Motion: lock reasons\n");
    motion::lock(true, LockBy::Ota);
    CHECK(motion::run(0, kMove) == ESP_ERR_INVALID_STATE);
    motion::lock(true, LockBy::Supply);
    motion::lock(false, LockBy::Ota);
    CHECK(motion::locked());  // the supply still locks
    CHECK(motion::run(0, kMove) == ESP_ERR_INVALID_STATE);
    motion::lock(false, LockBy::Supply);
    CHECK(!motion::locked());
    CHECK(pump(0).starts == 0 && g_tunings == 0);  // refused before the driver was touched
}

// Pump 1 moves for the first time (StealthChop tuning: 150 ms standstill with EN on) while pump 2
// runs; the 24 V supply goes just before the tuning switches EN on, or in the pause
static void test_lock_while_tuning(bool in_pause) {
    std::printf("Motion: lock %s\n", in_pause ? "in the tuning pause" : "before the tuning switches EN on");
    CHECK(motion::run(1, kMove) == ESP_OK && pump(1).busy() && g_en);
    const int tunings = g_tunings;
    const auto r = run_with_lock(0, LockBy::Supply, in_pause);
    CHECK(r.lock_came && r.at_once && r.stopped);  // pump 2 stops at once, not after the tuning
    CHECK(r.err == ESP_ERR_INVALID_STATE);         // the move is refused,
    CHECK(pump(0).starts == 0);                    // pump 1 never started
    CHECK(!any_pump_running() && !g_en);
    // the cut-short tuning restored the hold current
    CHECK(g_tunings == tunings + 1 && !tuning_value(g_ihold_irun));
    motion::lock(false, LockBy::Supply);
}

// Pump 2 is tuned: the lock comes after run() checked it, just before the move starts. run() may
// start it; lock() stops it again before it returns.
static void test_lock_before_start() {
    std::printf("Motion: lock just before a move starts\n");
    const auto r = run_with_lock(1, LockBy::Ota, false);
    CHECK(r.lock_came && r.at_once);
    CHECK(r.err == ESP_OK || r.err == ESP_ERR_INVALID_STATE);
    CHECK(!any_pump_running() && !g_en);
    motion::lock(false, LockBy::Ota);
}

// The cut-short tuning runs on the next move
static void test_tuning_after_lock() {
    std::printf("Motion: tuning after a lock\n");
    const int tunings = g_tunings;
    CHECK(motion::run(0, kMove) == ESP_OK);
    CHECK(g_tunings == tunings + 1 && !tuning_value(g_ihold_irun));
    CHECK(pump(0).starts == 1 && pump(0).busy() && g_en);
    motion::lock(true, LockBy::Ota);
    CHECK(!any_pump_running() && !g_en);
    motion::lock(false, LockBy::Ota);
}

// The direction is a register of the driver. If the write gets lost, the pump would turn the wrong
// way from then on: draw a dose back out of the aquarium and count it as pumped.
static void test_direction_lost() {
    std::printf("Motion: direction lost on the way to the driver\n");
    constexpr int kP = 2;
    FakeDriver& d = g_driver[kP];
    const auto forward = tmc::gconf_for(motion::config(kP).driver, false);
    const auto back = tmc::gconf_for(motion::config(kP).driver, true);
    CHECK(forward != back);
    d.lose_gconf = 2;  // noticed and written again
    CHECK(motion::run(kP, kBack) == ESP_OK);
    CHECK(d.reg[tmc::reg::GCONF] == back && motion::status(kP).reverse);
    pump(kP).stop(true);

    d.lose_gconf = 1000;  // the driver never takes it: the pump does not turn at all
    const int starts = pump(kP).starts;
    CHECK(motion::run(kP, kMove) == ESP_ERR_NOT_FOUND);
    CHECK(pump(kP).starts == starts && !motion::status(kP).configured);
    CHECK(motion::run(kP, kBack) == ESP_ERR_NOT_FOUND);  // nor in the direction it had before
    d.lose_gconf = 0;
    CHECK(wait_for([] { return motion::status(kP).configured; }, 3000));  // the health check sets it up again
    CHECK(motion::run(kP, kMove) == ESP_OK);
    CHECK(d.reg[tmc::reg::GCONF] == forward && !motion::status(kP).reverse);
    pump(kP).stop(true);
}

// What the driver of a pump reports while it runs
void driver_reports(int i, uint32_t drv_status, uint32_t pwm_scale) {
    g_driver[i].reg[tmc::reg::DRV_STATUS] = drv_status;
    g_driver[i].reg[tmc::reg::PWM_SCALE] = pwm_scale;
}

// Waits until the motion task has looked at the running pump n more times, or has stopped it
void wait_samples(int i, int n) {
    const int until = g_driver[i].samples + n;
    CHECK(wait_for([&] { return g_driver[i].samples >= until || !pump(i).busy(); }, 3000));
    motion::status(i);  // and has finished the last look (it holds the mutex meanwhile)
}

bool open_fault(int i) {
    const char* f = motion::status(i).fault;
    return f && std::strcmp(f, motion::kMotorOpen) == 0;
}

// A motor that is not plugged in: the driver sets its open load flag, and its current control goes
// up to the limit. Only both together, for a while, stop the move.
static void test_motor_open() {
    std::printf("Motion: motor not connected\n");
    constexpr uint32_t kTurns = 1u << 30;  // StealthChop
    constexpr uint32_t kOpenA = kTurns | 1u << 6, kOpenB = kTurns | 1u << 7;
    constexpr uint32_t kLimit = tmc::kPwmScaleLimit;
    const motion::Move forced{3200, 1000, 0, 0, true};

    driver_reports(0, kOpenA, 150);     // the flag alone: also with a motor that turns
    driver_reports(1, kTurns, kLimit);  // the limit alone
    driver_reports(2, kOpenB, kLimit);  // no motor, but a forced move (bench test without one)
    driver_reports(3, kOpenA, kLimit);  // signs that go away again in between
    driver_reports(4, kTurns, 120);
    for (int i : {0, 1, 3, 4}) CHECK(motion::run(i, kMove) == ESP_OK);
    CHECK(motion::run(2, forced) == ESP_OK);
    const int samples = g_driver[0].samples;
    wait_samples(3, 3);
    driver_reports(3, kOpenA, 200);
    // pump 5 loses its motor on the way: first the flag, some revolutions later the limit
    pump(4).pos = 1200;
    driver_reports(4, kOpenB, 180);
    wait_samples(4, 2);
    pump(4).pos = 2000;
    CHECK(pump(4).busy() && !motion::status(4).fault);
    driver_reports(3, kOpenA, kLimit);
    driver_reports(4, kOpenB, kLimit);
    wait_samples(3, 3);
    driver_reports(3, kTurns, 120);
    CHECK(wait_for([] { return !pump(4).busy(); }, 3000));
    const auto st = motion::status(4);
    CHECK(open_fault(4) && st.position == 2000);
    CHECK(st.turned == 1200);  // up to the flag: what came after it was not pumped
    CHECK(wait_for([&] { return g_driver[0].samples >= samples + 10; }, 5000));
    for (int i : {0, 1, 2, 3}) {
        CHECK(pump(i).busy() && !motion::status(i).fault);
        pump(i).stop(true);
        driver_reports(i, kTurns, 120);
    }

    // Small doses end before the signs have been there for long enough: they count together
    int doses = 0;
    do {
        const int tunings = g_tunings;
        CHECK(motion::run(4, kMove) == ESP_OK);
        CHECK(!motion::status(4).fault);             // the fault of the last move is over
        CHECK(g_tunings == tunings + (doses == 0));  // after it the driver finds its current again first
        pump(4).pos = 300;
        wait_samples(4, 2);
        pump(4).stop(true);
        ++doses;
    } while (!open_fault(4) && doses < 5);
    CHECK(doses == 2 || doses == 3);       // two or three looks per dose, five in a row
    CHECK(motion::status(4).turned == 0);  // the flag was there from the start: nothing was pumped

    // Plugged in again: it just runs
    driver_reports(4, kTurns, 120);
    CHECK(motion::run(4, kMove) == ESP_OK);
    pump(4).pos = 3200;
    wait_samples(4, 7);
    CHECK(pump(4).busy() && !motion::status(4).fault && motion::status(4).turned == 3200);
    pump(4).stop(true);
}

// A driver that does not answer, or answers and does not take its configuration: how long it has been
// like that. Without 24 V no driver answers, which is not its fault.
static void test_silent_driver() {
    std::printf("Motion: driver does not answer\n");
    constexpr int kP = 3;
    constexpr uint32_t kLong = 1500;  // a driver that works is looked at once per second
    FakeDriver& d = g_driver[kP];
    const auto silent = [](int i) { return motion::status(i).silent_ms; };
    const auto answers = [&](int i) { return wait_for([&] { return silent(i) < 500; }, 5000); };
    CHECK(answers(kP));
    d.mute = true;
    CHECK(wait_for([&] { return silent(kP) >= kLong; }, 5000));
    CHECK(!motion::status(kP).present && motion::run(kP, kMove) == ESP_ERR_NOT_FOUND);
    CHECK(answers(kP - 1) && silent(kP) >= kLong);  // the others answer
    d.lose_gconf = 1000;
    d.mute = false;
    CHECK(wait_for([] { return motion::status(kP).present; }, 5000));
    CHECK(!motion::status(kP).configured && silent(kP) >= kLong);
    d.lose_gconf = 0;
    CHECK(answers(kP) && motion::status(kP).configured);

    motion::lock(true, LockBy::Supply);
    d.mute = true;
    CHECK(wait_for([] { return !motion::status(kP).present; }, 5000));
    CHECK(answers(kP));
    motion::lock(false, LockBy::Supply);
    motion::lock(true, LockBy::Ota);  // an update does not silence it
    CHECK(wait_for([&] { return silent(kP) >= kLong; }, 5000));
    motion::lock(false, LockBy::Ota);
    d.mute = false;
    CHECK(answers(kP));
}

// Every pass of the task tells the watchdog; one that is stuck (here at the mutex, which run()
// holds while it switches EN on) does not
static void test_watchdog() {
    std::printf("Motion: watchdog\n");
    const int before = TaskWdt::resets;
    CHECK(wait_for([&] { return TaskWdt::resets >= before + 5; }, 3000));
    int stuck = 0;
    g_hook_after_on = true;
    g_hook = [&stuck] {
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        const int at = TaskWdt::resets;
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        stuck = TaskWdt::resets - at;
        ++stuck;  // the hook ran
    };
    CHECK(motion::run(1, kMove) == ESP_OK);
    CHECK(stuck == 1);
    pump(1).stop(true);
}

int main(int argc, char**) {
    g_log_verbose = argc > 1;
    test_lock_without_init();
    motion::PumpConfig cfgs[kMaxPumps]{};
    for (auto& c : cfgs) c.driver.hold_ma = 100;  // EN stays on when idle: only the lock switches it off
    CHECK(motion::init(cfgs) == ESP_OK);
    test_lock_reasons();
    test_lock_while_tuning(false);
    test_lock_while_tuning(true);
    test_lock_before_start();
    test_tuning_after_lock();
    test_direction_lost();
    test_motor_open();
    test_silent_driver();
    test_watchdog();
    std::printf("\n%d checks, %d failures\n", g_checks, g_fail);
    std::fflush(stdout);
    std::_Exit(g_fail ? 1 : 0);  // the motion task keeps running: no static destructors under it
}
