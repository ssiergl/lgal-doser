<!-- SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life -->
<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# LGAL Doser – build guide

*English · [Deutsch](de/nachbau.md)*

This guide describes how to build the dosing pump yourself: parts, electrical safety, flashing
the firmware, start-up and test. It is meant for makers who can solder, measure with a
multimeter and start a Python script on the command line.

> **Status:** circuit boards v1.0 (11/2026) and v1.1 (12/2026) are built, the firmware is complete
> and runs on both. KiCad project, bill of materials, Gerber files
> and enclosure (OpenSCAD source and STL files) of both boards are in
> [`hardware/`](../hardware/).

> **Dosing errors can kill animals.** Test a self-built device extensively without animals first
> (section [Test run](#8-test-run-without-animals)). Building and operating it is at your own
> risk, see [Safety and liability](../README.md#safety-and-liability).

## Contents

1. [Parts list](#1-parts-list)
2. [Tools](#2-tools)
3. [Electrical safety](#3-electrical-safety)
4. [Building and checking the board](#4-building-and-checking-the-board)
5. [Flashing and provisioning the firmware](#5-flashing-and-provisioning-the-firmware)
6. [Assembly](#6-assembly)
7. [Start-up and test](#7-start-up-and-test)
8. [Test run without animals](#8-test-run-without-animals)

## 1. Parts list

Quantities for one device with five pumps. The example part numbers show the type; equivalent
parts from other makers fit as well.

### Circuit board

There are two versions, both run the same firmware. v1.1 is the newer one: it is smaller, needs
no rework (v1.0 needs two extra wires, see [below](#tmc2209-drivers)) and measures its 24 V
supply, so that the device can report a missing or too low one. Each version has its own
enclosure. All parts (resistors, capacitors, diodes, transistors, regulators, fuse, connectors
and socket strips) are through-hole; the bill of materials lists them with references, values,
footprints and example part numbers:

| Version | Parts | Bill of materials | Gerber and drill files | Enclosure |
|---|---|---|---|---|
| v1.1 (12/2026) | 70 | [`bom.csv`](../hardware/d5v1/pcb/v1.1/bom.csv) | [`gerber/`](../hardware/d5v1/pcb/v1.1/gerber/) | [`enclosure/v1.1/`](../hardware/d5v1/enclosure/v1.1/) |
| v1.0 (11/2026) | 72 | [`bom.csv`](../hardware/d5v1/pcb/v1.0/bom.csv) | [`gerber/`](../hardware/d5v1/pcb/v1.0/gerber/) | [`enclosure/v1.0/`](../hardware/d5v1/enclosure/v1.0/) |

On the board, among others: the 24 V input with barrel jack (5.5 × 2.1 mm, centre positive),
fuse 3.15 A slow-blow, reverse-polarity protection and overvoltage protection, the regulators
RECOM R-78E5.0 (5 V) and R-78E3.3 (3.3 V), the button Multimec 3FTH9 and the socket strips for
the plug-in modules. The 3-pin headers J11–J15 (GPIO 7, 15–18) of board v1.0 are optional: they
are there for later extensions, the firmware does not use them.

### Modules and device parts

| Item | Qty | Part | Type / example | Note |
|---|---|---|---|---|
| 1 | 1 | Circuit board LGAL Doser v1.1 or v1.0 | with the parts from its bill of materials | see [above](#circuit-board) |
| 2 | 1 | ESP32-S3 board (U1) | Waveshare ESP32-S3-DEV-KIT-N16R8 | 16 MB flash, 8 MB PSRAM; flash before plugging in, the USB socket is not reachable in the enclosure. For N8R8 and N32R8 see the [technical docs](technical.md#module-variants) |
| 3 | 5 | Stepper driver TMC2209 StepStick (U4–U8) | e.g. Ulegqin TMC2209 V2.0, with heat sink | orientation: EN on the square pad (marked "EN"); check the sense resistor (see [below](#tmc2209-drivers)) |
| 4 | 1 | Ethernet module W5500 | USR-ES1 (e.g. Joy-IT SBC-USR-ES1) | check the row spacing of 20.32 mm |
| 5 | 1 | Clock module DS3231 with AT24C32 EEPROM | any DS3231 module; for the enclosure of board v1.1 the ZS-042 type (about 38 × 22 mm) | board v1.1: stands in a pocket of the enclosure; board v1.0: plugged in flat |
| 6 | 1 | Connection of the clock module | board v1.1: cable, JST-XH 4-pin plug to 2.54 mm sockets; board v1.0: straight pin header 1 × 4, 2.54 mm | v1.1: **wire it by the labels**, J10 has 3.3 V, SDA, SCL, GND in this order, the module another one; v1.0: solder the header to the 4-pin row of the module |
| 7 | 1 | Backup battery for the clock module | LIR2032 (3.6 V, rechargeable) | a CR2032 **only after removing the charging diode** on the module, see [safety](#3-electrical-safety) |
| 8 | 1 | RGB light, common anode, with plug | Mentor 2660.8302 | check the pin assignment of the plug before connecting; in the enclosure for board v1.1 its cable is too short, add a 2 × 2 extension (2.54 mm, socket to pins, about 10 cm) |
| 9 | 5 | Peristaltic pump with stepper motor | Kamoer KPHM100-ST | 24 V, 1.0 A, 200 full steps/rev, no gearbox; cable with JST-XH 4-pin plug |
| 10 | 1 | Power supply 24 V DC, safety extra-low voltage (SELV) | Mean Well GST60A24-P1J (24 V / 2.5 A / 60 W) | barrel plug 5.5 × 2.1 mm, centre positive |
| 11 | 1 | Mains cable C13 | – | for the power supply |
| 12 | 1 | Enclosure | STL files in [`hardware/d5v1/enclosure/`](../hardware/d5v1/enclosure/), one per board version | screws, heat-set inserts and other small parts: see the [enclosure README](../hardware/d5v1/enclosure/README.md) |
| 13 | – | Spare pump tube BPT 3 × 5 mm, dosing tubes, check valves, holders at the tank | – | check valve or tube end above the water level |
| 14 | 1 | Sticker for the rating plate | – | device password and setup Wi-Fi name |

Pin assignment and circuit are fixed, see [CLAUDE.md](../CLAUDE.md).

## 2. Tools

- Soldering station, solder, desoldering braid
- Multimeter (voltage, continuity)
- USB cable for the ESP board and a computer with Python 3 (for `esptool` and the scripts); to
  build the firmware yourself, ESP-IDF v6.1.1 (see [technical docs](technical.md#toolchain))
- Measuring cup or syringe with 0.1 ml graduation for calibration
- 3D printer for the enclosure (or your own enclosure)

## 3. Electrical safety

The dosing pump itself only works with **24 V DC**. The danger lies in the combination of power
supply, water and salt:

- **Power supply:** use only a finished, certified power supply with CE marking and safety
  extra-low voltage (SELV), short-circuit and overload proof, 24 V with at least 2.5 A (60 W),
  e.g. the one in the parts list. Never build or open the mains side (230 V) yourself.
- **Fusing:** in addition to the protection in the power supply, the board has a fuse in the
  24 V input (F1, 3.15 A slow-blow, TR5), so that a fault on the board (e.g. a defective driver)
  cannot start a fire. Replace it only with the same value, never bridge it. Reverse-polarity
  protection and a TVS diode against overvoltage sit behind it.
- **Residual current device:** plug the power supply into a socket protected by an RCD (30 mA) –
  required at an aquarium for all devices anyway.
- **Water:** place device and power supply above the water level and out of splash water, lay
  cables with a drip loop, mind salt creep. Do not route tubes over the device.
- **Never plug or unplug motors under power.** A TMC2209 can be destroyed instantly. Unplug the
  power supply first.
- **StepSticks the right way round** (mind the GND/VM and EN labels); the wrong way round
  destroys them and can damage the board.
- **Backup battery:** many DS3231 modules charge the battery through a diode and are meant for a
  rechargeable LIR2032. A non-rechargeable **CR2032 may only be used without this charging
  diode**, otherwise it can leak or burst.
- **Measure first, then fit:** see the next section.

## 4. Building and checking the board

1. Assemble the board according to the bill of materials of its version (see
   [above](#circuit-board)); the references are printed on the board. Mind the polarity of the
   electrolytic capacitors and the cathode of the diodes. Do **not** plug in the ESP board,
   StepSticks, Ethernet and RTC module yet.
2. **Visual check:** solder bridges, cold joints, polarity of the parts.
3. **Measure without power:** no short between 24 V and GND, 5 V and GND, 3.3 V and GND.
4. **First power without modules:** apply 24 V (ideally from a lab supply with current limit) and
   measure 5 V and 3.3 V at the socket headers.
5. Disconnect the power again.

### TMC2209 drivers

- **UART rework (board v1.0):** add one wire per driver bus from GPIO 4 (bus A) and GPIO 5
  (bus B) to the PDN_UART line of the drivers, see
  [circuit board](../hardware/d5v1/pcb/README.md#rework-rx-lines-of-the-driver-uart). Without
  these wires the firmware gets no replies from the drivers.
- The drivers are configured only over UART. No potentiometer or VREF needs to be set, and there
  are no jumpers for microsteps: the addresses 0–3 (bus A) and 0 (bus B) are hard-wired on the
  board.
- **Check the sense resistor:** the firmware computes the motor currents with 0.11 Ω (usual for
  these modules, usually marked `R110`). If another value is printed there, the currents are
  wrong – then open an issue before the first motor run.
- Stick on the heat sinks.

## 5. Flashing and provisioning the firmware

Inside the finished device the ESP board cannot be reached via USB. The first firmware is
therefore flashed **before the board is plugged in**; after that all updates run over the
network.

Every device needs its own secret, from which it derives the device password and the engineering
key. There are two ways:

**A – with your own manufacturer master (recommended if you build several devices):**

1. Once, create a file `factory.secret` with a long random line in the project folder and keep
   it safe:

   ```bash
   (umask 077; python3 -c "import secrets; print(secrets.token_hex(32))" > factory.secret)
   ```

   `umask 077` keeps it readable for yourself only.

2. Flash the firmware – from a release the complete file matching the board and module
   (`d5v1` = LGAL Doser 5, circuit boards v1.0 and v1.1):

   ```bash
   python -m esptool --chip esp32s3 write-flash 0x0 lgal_doser-0.1.0-d5v1-N16R8-full.bin
   ```

   or built yourself with `idf.py -p /dev/cu.usbmodem* flash`.

3. Provision (writes the device secret and shows the values for the rating plate):

   ```bash
   python3 tools/provision.py -p /dev/cu.usbmodem*
   ```

   **For circuit board v1.1 add `--board-rev 1.1`;** without it the firmware treats the board as
   v1.0 and does not measure the 24 V supply. With fewer pumps built in, add e.g.
   `--pumps 1,2,3`: the device then comes up with exactly these pumps, also after a factory
   reset.

   The values can be computed again from the MAC address at any time
   (`tools/ap_password.py <MAC> --engineering`).

**B – without a master (single device):** at first start the device creates a random secret
itself and shows **device password and engineering key exactly once** on the serial console. So
that this output is not lost, do not start right after flashing, but open the monitor first:

```bash
python -m esptool --chip esp32s3 --after no-reset write-flash 0x0 lgal_doser-0.1.0-d5v1-N16R8-full.bin
```

```bash
idf.py -p /dev/cu.usbmodem* monitor
```

The monitor restarts the board, the values appear at the first start. Write both down at once:
nobody can compute them again. Provisioning by way A replaces them later.

Afterwards: write the device password and setup Wi-Fi name (`LG-Aquatic-Life-Setup-XXXX`) on the
**rating plate** and stick it into the enclosure. Keep the engineering key separately; it does
not belong on the rating plate.

Details and background: [technical docs, first start-up](technical.md#first-start-up-once-over-usb-before-installation).

## 6. Assembly

1. Power off. Plug in ESP board, StepSticks (the right way round, with heat sink), Ethernet and
   RTC module (with battery). On board v1.1 the RTC module connects to J10 with its cable.
2. Fit board, pumps, button and LED into the enclosure. The one for board v1.1 has a fixed
   order: pumps onto the front plate first, the board last, see
   [print and parts](../hardware/d5v1/enclosure/README.md#print-and-parts).
3. **Connect the pumps:** seen from the front, pump 1 is the left one; plug each pump into the
   plug with its number on the board (the v1.0 enclosure also shows the numbers under the heads).
4. Stick in the rating plate, plug in the LAN cable, the power supply last.

## 7. Start-up and test

1. **Start:** the LED fades in white and then pulses white slowly (setup Wi-Fi on).
2. **Set up** as described in the [user guide](user-guide.md#3-initial-setup).
3. **Open the engineering menu:** in the web UI click the firmware version in the footer 7×
   quickly and enter the engineering key.
4. **Fitting** (area A): if fewer than five pumps are built in and provisioning had no `--pumps`,
   deselect the missing ones. The device restarts afterwards.
5. **Check the drivers** (area D): all fitted drivers must answer, without fault flags (short
   circuit, over-temperature, open coil).
6. **Run the pumps one by one** (area D, raw test): a few revolutions forward. If a pump runs the
   wrong way round, switch the **direction of rotation** in the pro view under pump → settings
   and check it with "Hold to fill" in the calibration wizard.
7. **Clock:** settings → time shows the source "time server" and the clock module without a
   warning.
8. **24 V supply (board v1.1):** maintenance shows "Supply" with about 24 V. Without this line the
   board was provisioned without `--board-rev 1.1`.
9. **Calibrate all pumps**, see the [user guide](user-guide.md#64-calibrating).

## 8. Test run without animals

Before the device goes to a tank with animals:

1. Containers with water, tube ends in measuring cups.
2. Set a schedule and a daily limit for every pump and let it run for at least 24 hours.
3. Measure the delivered amounts and compare them with the history; deviations above a few
   percent → calibrate again, check the tube.
4. Simulate a power cut (unplug the power supply, plug it in again after a few minutes) and check
   that the device behaves as configured (skip or catch up missed doses) and that the time is
   right.
5. Only then start with the real solutions and initially reduced amounts, and test the water
   more often in the first days.

Please report problems with the build or the firmware as an issue; security vulnerabilities not
publicly, but as described in [SECURITY.md](../SECURITY.md).
