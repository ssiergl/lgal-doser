<!-- SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life -->
<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# LGAL Doser – firmware project

Dosing system for aquariums ("LG Aquatic Life"). First device: board v1.0 – 11/2026 with five pumps;
board v1.1 keeps the pin assignment, differences are noted where they apply.
This file describes the **finished hardware**. Pin assignment and circuit are fixed and must
not be questioned by the firmware. If something is unclear, ask – do not guess.

---

## 1. Hardware overview

| Assembly | Part | Connection |
|---|---|---|
| MCU | Waveshare ESP32-S3-DEV-KIT-N16R8 (16 MB flash, 8 MB octal PSRAM) | plugged into socket headers |
| Pumps | 5× Kamoer KPHM100-ST (stepper motor, 24 V, no gearbox) | JST-XH 4-pin |
| Drivers | 5× TMC2209 StepStick (Ulegqin V2.0) | STEP individual, UART bus, EN shared |
| Ethernet | USR-ES1 (W5500) | SPI |
| Clock | DS3231 module (with AT24C32 EEPROM) | I²C |
| J11–J15 | 5× JST-XH 3-pin (3.3 V / signal / GND), reserved; board v1.0 only | GPIO |
| Status | RGB light Mentor 2660.8302, common anode | 3× NPN low side |
| Button | Multimec 3F (reset/setup) | GPIO0 |
| Supply | 24 V external → R-78E5.0 (5 V) → ESP; R-78E3.3 (3.3 V) → logic | |

**Important:** Inside the enclosure the ESP board is **not reachable via USB**. The first firmware
is flashed on the computer before the board is plugged in; after that all updates run **over
the air (OTA)**. OTA must work reliably from the start (partition scheme with two OTA slots,
rollback on a failed start).

---

## 2. ESP32-S3 pin assignment

| GPIO | Function | Direction | Note |
|---|---|---|---|
| 40 | STEP pump 1 (driver U4) | out | |
| 41 | STEP pump 2 (U5) | out | |
| 42 | STEP pump 3 (U6) | out | |
| 2 | STEP pump 4 (U7) | out | |
| 1 | STEP pump 5 (U8) | out | |
| 21 | EN of all drivers | out | **active low**, external 10 kΩ pull-up → drivers OFF after reset |
| 38 | UART bus A TX (pumps 1–4) | out | through 1 kΩ to the bus, see section 3 |
| 4 | UART bus A RX | in | directly on the bus |
| 39 | UART bus B TX (pump 5) | out | through 1 kΩ to the bus |
| 5 | UART bus B RX | in | directly on the bus |
| 11 | ETH MOSI | out | W5500 |
| 12 | ETH SCLK | out | |
| 13 | ETH MISO | in | |
| 10 | ETH CS | out | |
| 9 | ETH INT | in | |
| – | ETH RST | – | 10 kΩ pull-up only, **no GPIO** (W5500 reset by software) |
| 8 | I²C SDA | bi | 4.7 kΩ pull-up on the board |
| 14 | I²C SCL | out | 4.7 kΩ pull-up |
| 48 | LED red | out | HIGH = on (NPN), PWM possible |
| 47 | LED green | out | HIGH = on |
| 45 | LED blue | out | HIGH = on. **Strapping pin**, do not drive during boot |
| 0 | Button | in | active low, 100 nF debounce. **Strapping pin** (pressed at power-on = download mode) |
| 7 | J11 (v1.0) / free (v1.1) | – | not used by the firmware; **no external pull-up** |
| 15 | J12 (v1.0) / free (v1.1) | – | not used by the firmware |
| 16 | J13 (v1.0) / free (v1.1) | – | not used by the firmware |
| 17 | J14 (v1.0) / free (v1.1) | – | not used by the firmware |
| 18 | J15 (v1.0) / free (v1.1) | – | not used by the firmware |
| 6 | 24 V sense (v1.1) / free (v1.0) | in | ADC1_CH5. v1.1: divider +24 V – 100 kΩ (R15) – GPIO 6 – 10 kΩ (R16) – GND, 100 nF (C16); 24.0 V ≈ 2.18 V at the pin (factor 11). v1.0: not connected, floating |
| 3, 46 | free | – | strapping pins, limited use only |
| 35–37 | taken | – | octal PSRAM, do not use |

Pump numbering = labels on enclosure and board: seen from the front, pump 1 is on the left.

---

## 3. TMC2209 stepper drivers

- **UART mode**, configuration through registers only (no potentiometer, no VREF).
- **Addresses** (hard-wired via MS1/MS2):

| Pump | Driver | UART bus | Address |
|---|---|---|---|
| 1 | U4 | A (TX 38, RX 4) | 0 |
| 2 | U5 | A | 1 |
| 3 | U6 | A | 2 |
| 4 | U7 | A | 3 |
| 5 | U8 | B (TX 39, RX 5) | 0 |

- **UART in the two-pin standard circuit:** per bus, TX drives PDN_UART of all drivers on that
  bus through 1 kΩ, RX sits directly on the bus. Bus A: TX = GPIO 38, RX = GPIO 4. Bus B:
  TX = GPIO 39, RX = GPIO 5. TX is a normal UART output (push-pull, not open drain), e.g.
  `uart_set_pin(UART_NUM_1, 38, 4, …)` and `uart_set_pin(UART_NUM_2, 39, 5, …)`. RX also hears
  the request: its echo comes back and must be discarded. Baud rate e.g. 115200.
  Board v1.0 only routes TX; its RX lines are added as two wires (rework, see
  `hardware/d5v1/pcb/README.md`). Board v1.1 routes the RX lines on the board. Both versions
  have the board ID `d5v1`.
- **DIR is hard-wired to GND.** The direction of rotation can only be switched through the
  register `GCONF.shaft`. With the Kamoer motor, `shaft` = 1 turns the pump clockwise seen from
  the front, `shaft` = 0 counter-clockwise (checked 11/2026).
- **DIAG is not connected.** Stall detection (StallGuard) only by reading `SG_RESULT` /
  `DRV_STATUS` over UART while running.
- SPREAD, INDEX, CLK: open (internal clock, StealthChop by default).
- **Rsense** of the module: 0.11 Ω (marked `R110`, checked 11/2026) – needed for the current
  calculation.
- Driver VIO = 3.3 V, VM = 24 V.

**Motor (Kamoer KPHM100-ST):** 2-phase, 1.0 A rated current, 2.5 Ω, 2.5 mH, holding torque
0.18 Nm, step angle 1.8° = 200 full steps/rev (checked 11/2026). Flow ≥ 80 ml/min at 300 rpm,
0–180 ml/min according to the data sheet, characteristic roughly linear up to 600 rpm.
→ Starting values: run current approx. 0.6–0.7 A RMS, holding current clearly reduced or drivers
switched off after dosing (EN), 16 microsteps with interpolation, StealthChop.
**ml per revolution must be calibrated per pump** (tube BPT 3×5 mm, tolerances).

All 5 drivers share EN. If several pumps run at the same time, each needs its own step clock.
Please check how many independent hardware clocks (RMT/MCPWM/LEDC) the ESP32-S3 offers for
5 channels, or run the pumps one after another.

---

## 4. Peripherals

- **Ethernet:** W5500, SPI on GPIO 10–13, INT GPIO 9, reset by software only. Ethernet is the
  main connection, Wi-Fi optional as a fallback. The antenna sits at the edge of the enclosure.
- **RTC:** DS3231 on I²C, address 0x68 (EEPROM AT24C32 at 0x57). Synchronise the time via NTP,
  RTC as the fallback without network. Backup battery LIR2032, or CR2032 without charging diode.
  Board v1.0: the module sits on socket J10 (SCL, SDA, VCC, GND). Board v1.1: the module is
  connected by cable to J10, a JST-XH 4-pin with the same pin order as J16.
- **I²C expansion:** connector J16 (3.3 V, SDA, SCL, GND) for later extensions, e.g. a display.
- **J11–J15 (board v1.0 only):** 5× JST-XH 3-pin (3.3 V / signal / GND) on GPIO 7, 15–18, on
  the board for later extensions; fitting them is optional. Board v1.1 has no J11–J15, the pins
  are free. The firmware does not use the pins and leaves them unconfigured.
- **24 V sense (board v1.1 only):** GPIO 6 measures the 24 V supply through a 100 kΩ / 10 kΩ
  divider after the reverse-polarity protection (factor 11, ≈ 2.18 V at 24 V, full scale of the
  ADC at 12 dB attenuation ≈ 34 V). Purpose: the firmware can tell that the board has no 24 V
  (e.g. only USB power, where the modules are back-fed through the I/O pins) and skip the
  peripherals instead of boot-looping. Board v1.0 has no divider, GPIO 6 floats there; the
  firmware must only use the input when it knows the board is v1.1 (`provision.py --board-rev
  1.1`, see `docs/technical.md`).
- **RGB light:** common anode on 5 V, the channels are switched to GND through NPN transistors:
  GPIO HIGH = colour on. PWM for mixed colours and brightness.
- **Button (GPIO 0):** hold 3 s = setup mode (access point), hold 10 s = factory reset. Pressed at
  power-on = ESP download mode (hardware, not firmware).

---

## 5. Repository

- Two Git submodules: `brand/` ([lgal-brand](https://github.com/ssiergl/lgal-brand), logo and
  shared web design) and `components/lgal_core/` ([lgal-core](https://github.com/ssiergl/lgal-core),
  the firmware base shared with the other LG Aquatic Life devices). Clone with
  `git clone --recursive`, or run `git submodule update --init` in an existing checkout.
- `components/lgal_core/` is a checkout of its own repository: commit a core change there (and push
  it first), then commit the new submodule pointer in this repository. Nothing doser-specific goes
  into the core; the doser hands it in through Kconfig values and hooks.

---

## 6. Working rules

Commits, translations, pushing, CI and content follow the rules of all LG Aquatic Life
repositories, which hold for every session: @CONTRIBUTING.md
