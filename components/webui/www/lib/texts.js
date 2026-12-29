// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

// Texts of the core that say more on the doser, and the error codes of its API.
import { add } from 'lgal/lib/i18n.js';

add({
  en: {
    // Header
    'notime': 'The device has no valid time – schedules and daily limits are paused.',
    'nosupply': 'No 24 V supply – pumps, LAN and clock module are off. Connect the power supply; the device then restarts by itself.',
    'lowsupply': 'The 24 V supply is too low ({v} V) – no new doses start.',
    // Settings
    'set.mode.hint': 'Simple shows what daily use needs. Pro adds detailed schedules, pump fine-tuning, rules between pumps and network options. Settings made in Pro stay active in Simple. Stored in this browser.',
    'led.s.critical': 'Red, fast blinking – alarm: container empty, daily limit reached, dose failed, driver or clock module fault, no 24 V supply, emergency mode (dosing without the network)',
    'led.s.ota': 'White, fast blinking – firmware update running, pumps locked',
    'led.s.service': 'Magenta pulsing – calibration, filling or emptying the tube',
    'led.s.active': 'Blue pulsing – a pump is dosing',
    'led.s.warning': 'Yellow, slow blinking – warning: container almost empty (lasts fewer days than the alarm threshold, standard 4), dose missed, pump tube worn, no network, no valid time, memory of the clock module faulty or 24 V supply too low',
    'led.n.service': 'Magenta – calibration / filling / emptying',
    'led.n.active': 'Blue – dosing',
    'led.why': 'The overview shows which pump it is about.',
    'led.night.hint': 'Dims or switches off the green ready light at night. Alarms, warnings and dosing stay fully visible.',
    'mq.discovery.h': 'Creates the device with all pumps in Home Assistant (MQTT integration required).',
    'mq.control.h': 'Home Assistant – and anyone with access to the broker – can then start and stop doses and pause schedules. Daily limits and lock rules still apply.',
    // Maintenance
    'mt.update.hint': 'Choose the firmware file (.bin). Pumps are locked while it is written; the device then restarts with the new firmware. If it does not start properly, the device goes back to the current version by itself.',
    'mt.busy': 'A pump is running – the update is possible once it has finished.',
    'mt.restart.hint': 'Schedules, calibration and settings are kept. Running doses are stopped.',
    'mt.fac.h': 'Deletes everything: settings, schedules, calibration, counters, history, passwords and API keys. Afterwards the device starts the first-time setup again (setup Wi-Fi and the password on the label). Tip: export the schedules on the pump pages first.',
    'mt.rel.ask': 'Install firmware {v}? Pumps are locked while it is written; the device then restarts.',
    'mt.ch.on': 'Beta channel: release candidates may contain bugs that lead to wrong doses. Test the water more often after an update.',
    'mt.ch.ask': 'Release candidates are not fully tested yet and may contain bugs that lead to wrong doses.',
    'mt.ch.ask.3': 'Test the water more often after an update.',
  },
});

add({
  en: {
    'err.pump_busy': 'Pump is busy',
    'err.pump_disabled': 'Pump is disabled',
    'err.pump_manual_only': 'Pump is set to manual only',
    'err.pump_running': 'A pump is running – try again when it has finished',
    'err.locked': 'Pumps are locked (update in progress)',
    'err.supply_missing': 'No 24 V supply',
    'err.supply_low': '24 V supply too low',
    'err.daily_limit': 'Daily limit would be exceeded',
    'err.container_empty': 'The container is empty and the pump pauses then – refill it first',
    'err.time_invalid': 'No valid time',
    'err.driver_unavailable': 'Driver not reachable',
    'err.dose_too_small': 'Amount below the minimum dose',
    'err.dose_too_large': 'Amount too large',
    'err.not_priming': 'Filling has already stopped',
    'err.not_draining': 'Emptying has already stopped',
    'err.collision_lock': 'Lock time running',
    'err.no_calibration_run': 'No calibration run to apply',
    'err.measured_out_of_range': 'Measured amount is implausible – please measure again',
    'err.speed_out_of_range': 'Speed not possible with the driver settings',
    'err.queue_full': 'Too many waiting doses',
  },
});
