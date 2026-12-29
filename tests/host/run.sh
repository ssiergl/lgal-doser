#!/bin/sh
# SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
# SPDX-License-Identifier: GPL-3.0-or-later

# Builds and runs the host tests of the doser (no ESP-IDF needed); those of the core are in
# components/lgal_core/tests/host.
#   tests/host/run.sh        Tests
#   tests/host/run.sh -v     simulations with engine log
#   SAN=1 tests/host/run.sh  under AddressSanitizer and UndefinedBehaviorSanitizer
#   HOST_CXX=clang++ …       other compiler (default c++)
set -e
cd "$(dirname "$0")/../.."
OUT="${TMPDIR:-/tmp}/lgal_host_tests"
mkdir -p "$OUT"
CXX="${HOST_CXX:-c++} -std=c++20 -O1 -Wall -Wextra -Werror"
if [ -n "$SAN" ]; then
    CXX="$CXX -g -fno-omit-frame-pointer -fsanitize=address,undefined -fno-sanitize-recover=all"
    export ASAN_OPTIONS=detect_leaks=0  # LeakSanitizer is not available on macOS
fi

$CXX \
    -I components/doser_hal/include \
    -I components/doser_app/include \
    tests/host/test_main.cpp \
    components/doser_hal/src/tmc2209_proto.cpp \
    components/doser_hal/src/ramp.cpp \
    components/doser_app/src/dosing_core.cpp \
    components/doser_app/src/emergency.cpp \
    -o "$OUT/core"
"$OUT/core"

echo
# Motion layer unchanged with real threads against fake drivers and step clocks (lock races)
$CXX -pthread \
    '-DLGAL_BOARD_HEADER="doser/boards/d5v1.h"' \
    -I tests/host/stubs_threads \
    -I tests/host/stubs \
    -I components/doser_hal/include \
    -I components/lgal_core/include \
    tests/host/test_motion.cpp \
    components/doser_hal/src/motion.cpp \
    components/doser_hal/src/tmc2209_proto.cpp \
    -o "$OUT/motion"
"$OUT/motion" $1

echo
# EEPROM driver against a simulated AT24C32 with real threads (erase during a write)
$CXX -pthread \
    '-DLGAL_BOARD_HEADER="doser/boards/d5v1.h"' \
    -I tests/host/stubs_threads \
    -I tests/host/stubs \
    -I components/doser_hal/include \
    -I components/lgal_core/include \
    tests/host/test_eeprom.cpp \
    components/doser_hal/src/eeprom.cpp \
    components/lgal_core/src/i2c_bus.cpp \
    -o "$OUT/eeprom"
"$OUT/eeprom" $1

echo
# Storage of the run state against a simulated EEPROM and NVS (stubs first)
$CXX \
    -I tests/host/stubs \
    -I components/doser_hal/include \
    -I components/doser_app/include \
    -I components/lgal_core/include \
    tests/host/test_state_store.cpp \
    components/doser_app/src/dosing_store.cpp \
    components/doser_app/src/schedule_store.cpp \
    components/doser_app/src/dosing_core.cpp \
    components/doser_app/src/schedule_core.cpp \
    components/lgal_core/src/posix_tz.cpp \
    -o "$OUT/state_store"
"$OUT/state_store" $1

echo
# Dosing engine unchanged against simulated motor/storage (stubs first)
$CXX \
    -I tests/host/stubs \
    -I components/doser_hal/include \
    -I components/doser_app/include \
    -I components/lgal_core/include \
    tests/host/test_dosing.cpp \
    components/doser_app/src/dosing.cpp \
    components/doser_app/src/history_core.cpp \
    components/doser_app/src/dosing_core.cpp \
    components/doser_app/src/schedule_core.cpp \
    components/lgal_core/src/posix_tz.cpp \
    components/doser_hal/src/tmc2209_proto.cpp \
    components/doser_app/src/alarms.cpp \
    -o "$OUT/dosing"
"$OUT/dosing" $1

echo
# The same engine at its start after a power cut during a dose
$CXX \
    -I tests/host/stubs \
    -I components/doser_hal/include \
    -I components/doser_app/include \
    -I components/lgal_core/include \
    tests/host/test_power_cut.cpp \
    components/doser_app/src/dosing.cpp \
    components/doser_app/src/history_core.cpp \
    components/doser_app/src/dosing_core.cpp \
    components/doser_app/src/schedule_core.cpp \
    components/lgal_core/src/posix_tz.cpp \
    components/doser_hal/src/tmc2209_proto.cpp \
    components/doser_app/src/alarms.cpp \
    -o "$OUT/power_cut"
"$OUT/power_cut" $1

echo
$CXX \
    -I components/lgal_core/include \
    -I components/doser_hal/include \
    -I components/doser_app/include \
    tests/host/test_schedule.cpp \
    components/doser_app/src/schedule_core.cpp \
    components/doser_app/src/dosing_core.cpp \
    components/lgal_core/src/posix_tz.cpp \
    -o "$OUT/schedule"
"$OUT/schedule"

echo
$CXX \
    -I components/lgal_core/include \
    -I components/doser_hal/include \
    -I components/doser_app/include \
    tests/host/test_schedule_json.cpp \
    components/doser_app/src/schedule_json.cpp \
    components/doser_app/src/schedule_core.cpp \
    components/doser_app/src/dosing_core.cpp \
    components/lgal_core/src/posix_tz.cpp \
    components/lgal_core/src/json.cpp \
    components/lgal_core/src/json_reader.cpp \
    -o "$OUT/schedule_json"
"$OUT/schedule_json"

echo
# Scheduler with the real dosing engine against simulated motor/clock/storage
$CXX \
    -I tests/host/stubs \
    -I components/doser_hal/include \
    -I components/doser_app/include \
    -I components/lgal_core/include \
    tests/host/test_scheduler.cpp \
    components/doser_app/src/scheduler.cpp \
    components/doser_app/src/alarms.cpp \
    components/doser_app/src/history_core.cpp \
    components/doser_app/src/schedule_core.cpp \
    components/doser_app/src/schedule_json.cpp \
    components/doser_app/src/backup_json.cpp \
    components/doser_app/src/dosing.cpp \
    components/doser_app/src/dosing_core.cpp \
    components/lgal_core/src/posix_tz.cpp \
    components/doser_hal/src/tmc2209_proto.cpp \
    components/lgal_core/src/device_name.cpp \
    components/lgal_core/src/mqtt_config.cpp \
    components/lgal_core/src/net_config.cpp \
    components/lgal_core/src/json.cpp \
    components/lgal_core/src/json_reader.cpp \
    -o "$OUT/scheduler"
"$OUT/scheduler" $1

echo
$CXX \
    -I components/doser_app/include \
    -I components/doser_hal/include \
    -I components/lgal_core/include \
    tests/host/test_alarms.cpp \
    components/doser_app/src/alarms.cpp \
    -o "$OUT/alarms"
"$OUT/alarms"

echo
# Clock trim stored by firmware up to 0.1.6, read back with the trim of the core (stubs first)
$CXX \
    -I tests/host/stubs \
    -I components/doser_app/include \
    -I components/lgal_core/include \
    tests/host/test_rtc_trim_adopt.cpp \
    components/doser_app/src/rtc_trim_adopt.cpp \
    components/lgal_core/src/rtc_trim.cpp \
    components/lgal_core/src/rtc_trim_core.cpp \
    -o "$OUT/rtc_trim_adopt"
"$OUT/rtc_trim_adopt" $1

echo
$CXX \
    -I components/doser_app/include \
    -I components/doser_hal/include \
    tests/host/test_history.cpp \
    components/doser_app/src/history_core.cpp \
    -o "$OUT/history"
"$OUT/history"

echo
$CXX \
    -I components/doser_app/include \
    -I components/doser_hal/include \
    -I components/lgal_core/include \
    tests/host/test_history_json.cpp \
    components/doser_app/src/history_json.cpp \
    components/doser_app/src/history_core.cpp \
    components/doser_app/src/schedule_json.cpp \
    components/doser_app/src/schedule_core.cpp \
    components/doser_app/src/dosing_core.cpp \
    components/lgal_core/src/posix_tz.cpp \
    components/lgal_core/src/json.cpp \
    components/lgal_core/src/json_reader.cpp \
    -o "$OUT/history_json"
"$OUT/history_json"

echo
$CXX \
    -I components/doser_app/include \
    -I components/doser_hal/include \
    -I components/lgal_core/include \
    tests/host/test_ha.cpp \
    components/doser_app/src/ha_core.cpp \
    components/doser_app/src/alarms.cpp \
    components/lgal_core/src/json.cpp \
    components/lgal_core/src/json_reader.cpp \
    -o "$OUT/ha"
"$OUT/ha"

echo
$CXX \
    -I components/doser_app/include \
    -I components/doser_hal/include \
    tests/host/test_event_cursor.cpp \
    components/doser_app/src/event_cursor.cpp \
    -o "$OUT/event_cursor"
"$OUT/event_cursor"

echo
$CXX \
    -I tests/host/stubs \
    -I components/doser_app/include \
    -I components/doser_hal/include \
    -I components/lgal_core/include \
    tests/host/test_backup_json.cpp \
    components/doser_app/src/backup_json.cpp \
    components/lgal_core/src/device_name.cpp \
    components/lgal_core/src/mqtt_config.cpp \
    components/doser_app/src/schedule_json.cpp \
    components/doser_app/src/schedule_core.cpp \
    components/doser_app/src/dosing_core.cpp \
    components/lgal_core/src/posix_tz.cpp \
    components/doser_hal/src/tmc2209_proto.cpp \
    components/lgal_core/src/net_config.cpp \
    components/lgal_core/src/json.cpp \
    components/lgal_core/src/json_reader.cpp \
    -o "$OUT/backup_json"
"$OUT/backup_json"
