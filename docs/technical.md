<!-- SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life -->
<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# LGAL Doser – technical documentation

*English · [Deutsch](de/technik.md)*

Firmware of the "LG Aquatic Life" dosing pump (first device: ESP32-S3-DEV-KIT-N16R8,
5× TMC2209, W5500): structure, building, first start-up, interfaces and behaviour in detail.
Project overview: [README](../README.md); fixed hardware (pin assignment, circuit):
[CLAUDE.md](../CLAUDE.md).

Framework: **ESP-IDF v6.1.1**, C++ (gnu++2b), FreeRTOS.

## Structure

```
components/lgal_core/   LG Aquatic Life core as Git submodule (lgal-core, shared by all devices): start with emergency mode, network, HTTP, OTA, clock, LED, button, supply voltage, settings, log, MQTT with Home Assistant, frame of the web UI
components/doser_hal/   pin assignment, safe start, TMC2209 UART, step clocks, pumps, EEPROM
components/doser_app/   device logic: hardware diagnostics, dosing engine, scheduler, engineering and their REST APIs
components/webui/       web UI (M5): www/ with the doser's pages (Preact + htm, no build), packed and served by the core together with its own
brand/                  brand repository as Git submodule: the logo (not GPL, see TRADEMARKS.md) and web/, the shared design of the pages (GPL)
main/                   app_main: the steps of the start, those of the core (lgal/start.h) and those of the doser between them
tools/                  provision.py, ap_password.py, ota_upload.py, release.sh, third_party_notices.py (they start those of the core, components/lgal_core/tools/),
                        acceptance.py, endurance.py, mock/ (the doser for the web UI without a device, on the mock of the core)
tests/host/             host tests (TMC protocol, current, ramp, dosing and schedule logic and their JSON, LED alarms, history, backup, MQTT/Home Assistant),
                        the clock trim taken over from older firmware, the run state while EEPROM or NVS fail,
                        the pump lock while a move starts and the EEPROM erased during a write (real threads),
                        simulation of dosing engine and scheduler, also after a power cut (`tests/host/run.sh`);
                        the core has its own tests in components/lgal_core/tests
tests/fuzz/             fuzzer for the doser's parsers of external input, on the engine of the core (`tests/fuzz/run.sh`)
tests/tools/, lint/     Python tools and cppcheck (see Checks)
tests/e2e/              end-to-end tests of the doser's pages in Chromium, WebKit and Firefox against the mock (with the Playwright of the core, see Checks)
partitions*.csv         final partition tables per flash size (can only be changed over USB!)
boards/                 board definitions (model name and pin header per board; pins in components/doser_hal/include/doser/boards/)
variants/               configuration per module variant (N8R8, N16R8, N32R8)
.github/workflows/      CI (tests, fuzzers, all variants) and release build per git tag
docs/                   documentation, German versions in docs/de/
hardware/               enclosure and circuit board files per version, e.g. d5v1/ (CC BY-NC-SA 4.0)
```

## Toolchain

```bash
git clone -b v6.1.1 --recursive https://github.com/espressif/esp-idf.git ~/esp/esp-idf-v6.1.1
```

This repository with its two submodules: `brand/` (the logo and the shared web design) and
`components/lgal_core/` ([lgal-core](https://github.com/ssiergl/lgal-core), the firmware base
shared by all LG Aquatic Life devices):

```bash
git clone --recursive https://github.com/ssiergl/lgal-doser.git
```

In an existing checkout: `git submodule update --init`. A newer logo or design:
`git submodule update --remote brand` and a commit; a newer core the same way with
`components/lgal_core`. Changes to the core are committed and pushed in the core repository
first, then the new submodule pointer here.

```bash
~/esp/esp-idf-v6.1.1/install.sh esp32s3 && brew install cmake ninja
```

In every new shell:

```bash
source ~/esp/esp-idf-v6.1.1/export.sh
```

Build:

```bash
idf.py build
```

Host tests (without ESP-IDF, run on the Mac):

```bash
tests/host/run.sh
```

The same tests under AddressSanitizer and UndefinedBehaviorSanitizer (finds memory errors,
overflows and undefined behaviour):

```bash
SAN=1 tests/host/run.sh
```

The core tests its own parts (JSON, sign-in, network and MQTT settings, DNS answers, names,
WebSocket, update manifest, calendar and time zones, clock module and its trim, supply voltage) in
its repository, with host tests, a fuzzer, cppcheck and a build check of a minimal device
(`components/lgal_core/tests`, see its README), also its tools: provisioning, passwords, updates
over the network, manifest, beta channel, release text and SBOM; its CI runs them.

A fuzzer for the doser's parsers of external input: API bodies (backup, schedule, locks) and
query values (times, dates, history kinds, backup parts). The core fuzzes its own (JSON, network,
MQTT, cookie/Authorization headers, WebSocket origin, time zones, update manifest, DNS packets in
the setup Wi-Fi) with the same engine, `components/lgal_core/tests/fuzz/fuzz.h`.
They mutate valid sample documents at random (byte and JSON value level) and always run under
both sanitizers. Arguments: rounds per target (default 200000) and seed; a crash can be
reproduced with the same seed.

```bash
tests/fuzz/run.sh 1000000 2
```

The ESP-IDF settings come from three files, what comes later wins: those of all LGAL devices
(`components/lgal_core/sdkconfig.defaults`), those of the doser (`sdkconfig.defaults`) and those of the
[module variant](#module-variants). `components/lgal_core/cmake/device.cmake` puts them together, the
`CMakeLists.txt` of the doser includes it. After changes to them, `sdkconfig` must be regenerated
(`rm sdkconfig && idf.py build`). The IRAM options of the step clocks are checked at build time.

Both test scripts take another compiler with `HOST_CXX=clang++` (the CI uses that).

#### Checks

The CI also runs these checks; locally from the repository root:

| Check | Command | Fails when |
|---|---|---|
| Translations | `python3 components/lgal_core/tools/check_translations.py` | a `lang/*.json` of the doser or of the core misses a key, has an unknown one or other placeholders (`{n}` …) than English; the code calls `t('…')` with a key English does not define |
| Python tools | `python3 -m pytest tests/tools` | the pumps stored at provisioning are wrong; the acceptance script (`tools/acceptance.py`) no longer finds against the mock what it should (locked API, a stored crash, a driver that does not answer, a changed setting, a test dose, an update to the other partition), or the long-term test (`tools/endurance.py`) matches the planned doses with the history wrongly or misses a restart or a driver that does not answer |
| Mock contract | `python3 -m pytest tests/tools/test_api_contract.py` (part of the Python tools) | the web pages call an API path or method the firmware does not register; the mock (`tools/mock/`) does not answer a firmware route, knows a path the firmware does not have, or answers a field or sends an error code that occurs nowhere in the firmware sources; over the WebSocket the status frame and the replies to ping, an unknown type and broken JSON have other fields or another shape than the firmware's; an API route does not ask for the sign-in; the mock wants another access of an API key for a route than the firmware (the end-to-end tests run against the mock only, so a mock that drifts from the firmware would let them pass while the device fails). These comparisons come from the core (`components/lgal_core/tests/tools/api_contract.py`). For the doser the file adds how its mock answers: priming and draining, parameters out of range, thresholds, minimum dose, speeds, the boost preview, no update while a pump runs |
| Image size | `python3 components/lgal_core/tools/check_image_size.py build-d5v1-N8R8` | the app image fills more than 85 % of its OTA slot (an image too large cannot be installed over the air, and the slot size cannot be changed by OTA) |
| ESLint | `npm ci --prefix components/lgal_core/tests/lint`, then `components/lgal_core/tests/lint/node_modules/.bin/eslint -c components/lgal_core/tests/lint/eslint.config.js components/webui/www brand/web` | the web UI or a script of the brand repository uses an undefined name, has an unused variable or another error ESLint recommends against (no build step would find it) |
| cppcheck | `tests/lint/cppcheck.sh` (needs cppcheck) | the firmware sources have a warning, performance or portability finding; findings checked and found false are listed with their reason in `tests/lint/cppcheck-suppressions.txt` |
| End-to-end (web UI) | `npm ci --prefix components/lgal_core/tests/e2e`, once `npx --prefix components/lgal_core/tests/e2e playwright install chromium webkit firefox`, then `npx --prefix components/lgal_core/tests/e2e playwright test -c tests/e2e` | in Chromium, WebKit (Safari, iPhone) or Firefox one of these does not work: overview, pump page (daily amount, dose and stopping it, hold to fill, pump tube replaced, emptying and filling the tube in pro, a boost above the daily limit), pump settings (container refilled or changed or not tracked, the amount since empty and making it up after refilling over days or, for a plan that does not run every day, over doses, pausing at an empty container, name, operation off or manual only, fine-tuning with its hint in the simple view), what the simple and the pro view show, the complete calibration (measure, apply, implausible value, discard) and its dialog (modal, focus, Escape), schedules (single times, weekdays, every N days, catch-up, invalid amount, spread doses turned into single times, a plan above the daily limit refused, export and import into another pump), boost over days and over doses (the preview counts the doses; a plan that does not run every day takes doses, over days one dose or none), lock time rules (invalid rules refused, a rule that collides with the schedules refused with the doses, a manual dose during a lock is refused with the time or waits), board v1.1 without or with too low 24 V supply (banner, every start refused), history (chart with the values of a day under the pointer, the text of every kind of event, event list with filters, paging and CSV export), backup and restore, the unlocked engineering area (values checked and saved, tubes, diagnosis, clock aging by hand, history retention, EEPROM test, danger zone, channel population with restart: the pump is gone everywhere), what the doser adds to the pages of the core (hint of the status LED, MQTT topics, no update while a pump runs), a lost live connection (priming stops), a device that does not answer (the engineering area asks one question at a time), the pages under a proxy path, or the phone layout (no sideways scrolling, no clipped button in any of the 9 languages); a page logs an error; axe-core finds a WCAG 2.1 AA problem (contrast, missing names of fields and buttons) on a page or in a dialog, in the light or the dark theme. The pages of the core (sign-in, setup, settings, network, maintenance and updates, emergency page) are tested there (`components/lgal_core/tests/e2e`) |

Set-up and helpers of the end-to-end tests come from the core
(`components/lgal_core/tests/e2e/config.js` and `fixtures.js`). Every test starts a
[mock](#mock-server-without-a-device) of its own on a free port, so the tests run side by side, need
to put nothing back, and a mock on 8767 keeps running. It is set up, in English, and the browser is
signed in; a test that needs another state names it, for example board v1.1 with 8 V:
`test.use({ state: { BOARD_REV: '1.1', SUPPLY: '8' } })`. `-c tests/e2e --project desktop` runs only
Chromium (projects: `desktop`, `phone`, `safari`, `iphone`, `firefox`). After a failure
`npx --prefix components/lgal_core/tests/e2e playwright show-trace tests/e2e/results/<test>/trace.zip`
replays the run step by step; in the CI the report is attached to the run. Playwright's Firefox does
not start on macOS 27 ("Could not find profile folder"); there the `firefox` project runs in the CI,
or in a Debian container with the repository mounted (its image:
`components/lgal_core/tests/e2e/firefox.Dockerfile`):

```bash
docker build -t lgal-e2e-firefox -f components/lgal_core/tests/e2e/firefox.Dockerfile components/lgal_core/tests/e2e
docker run --rm -v "$PWD":/repo -w /repo lgal-e2e-firefox \
  node components/lgal_core/tests/e2e/node_modules/@playwright/test/cli.js test -c tests/e2e --project firefox
```

### Boards

A board is one circuit board with its pin assignment and number of pumps. The firmware is built
for exactly one board; board and module variant (below) can be combined freely.

| Board | Model | Pumps | Circuit board |
|---|---|---|---|
| `d5v1` | LGAL Doser 5 | 5 | v1.0 (11/2026), v1.1 (12/2026) |

Without an option `idf.py build` builds `d5v1`; another board: `idf.py -DBOARD=<id> build`. The
ID reads d = doser, number of pumps, v = circuit board version.

Revisions of a circuit board keep the board ID, the pins and the firmware image. The device
learns its revision from the factory partition (`provision.py --board-rev`, missing = 1.0,
`lgal::device::board_rev()`); a newer revision only switches on inputs the older one does
not have. The serial banner, the start log, `/api/v1/hw/status` and `/api/v1/system/info`
(`board_rev`, in the web UI maintenance card, pro view) show it.

A board consists of two files:

- `boards/<id>.cmake` sets `LGAL_BOARD_MODEL` (model name in the web UI, system info and Home
  Assistant) and `LGAL_BOARD_HEADER`, the header of the second file (`doser/boards/<id>.h`).
- `components/doser_hal/include/doser/boards/<id>.h` defines the pins in `doser::pins`: number of
  pumps (1–5), STEP pin, TMC2209 bus and address per pump, 1 or 2 UART buses and EN. Ethernet,
  I²C, LED, button and supply sense come from the core (`lgal/base_pins.h`), they are the same on
  the boards of all LGAL devices. `doser/pins.h` lists the required names and checks them at
  compile time.

Every image carries its board ID (custom app descriptor, `lgal/ota_image.h`). A device takes only
updates for its own board: the update check picks the build of its board from the manifest, and
an uploaded image for another board is rejected before anything is written (`wrong_board`).

Records, backups, API and web UI are sized for five pumps (`doser::kMaxPumps`) on every board;
the pumps a board does not have are never fitted. The step clocks come from RMT for pumps 1–4
and MCPWM for pump 5. A board with fewer pumps uses only what it needs.

### Module variants

The firmware exists for three ESP32-S3 modules with the same pin assignment and 8 MB octal
PSRAM. They differ only in flash size and thus in the partition table:

| Variant | Flash | Modules (example) | Partition table | App slots | Storage (history, files) |
|---|---|---|---|---|---|
| `N8R8` | 8 MB quad | ESP32-S3-WROOM-1-N8R8 | `partitions_8mb.csv` | 2 × 3 MB | 1.75 MB |
| `N16R8` | 16 MB quad | ESP32-S3-WROOM-1-N16R8 (Waveshare DEV-KIT-N16R8) | `partitions.csv` | 2 × 5 MB | 5.75 MB |
| `N32R8` | 32 MB octal, 1.8 V | ESP32-S3-WROOM-2-N32R8V | `partitions_32mb.csv` | 2 × 5 MB | 21.75 MB |

Without an option `idf.py build` builds the N16R8 variant. Another variant builds into its own
directory with its own `sdkconfig`:

```bash
idf.py -B build-N8R8 -DVARIANT=N8R8 build
```

A device recognises its variant by the flash size of its image and takes the matching file from
the manifest when updating. It rejects an image for a different flash size on upload
(`wrong_variant`). N32R8 is only built, not tested on hardware (ESP-IDF supports flash above
16 MB only as octal flash, hence the WROOM-2 module).

### Memory

| Memory | Holds |
|---|---|
| Internal RAM (~340 KB usable, ~120 KB free in operation) | code that must run during flash writes (step clocks), task stacks, network stack (lwIP, Wi-Fi, W5500 buffers), HTTP and WebSocket connections, sign-in sessions |
| PSRAM (8 MB) | log buffer (32 KB, engineering menu), every allocation above 16 KB, all TLS connections (update check, OTA download, MQTT over TLS) |
| Flash `nvs` | settings, plans, calibration, network and MQTT access, admin password hash and API keys |
| Flash `fctry` | device secret, board revision, fitting (kept by a factory reset) |
| Flash `coredump`, `ota_0`/`ota_1` | the last crash (a copy of the memory, erased by a factory reset); the two firmware slots with the web UI inside |
| Flash `storage` (LittleFS) | history |
| EEPROM AT24C32 (RTC module) | run state per pump (two slots with CRC), with a copy in NVS |

TLS allocates in PSRAM (`CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC`): the update check alone took up to
~75 KB of internal RAM, a lasting MQTT TLS connection about 35 KB more. The network stack stays in
internal RAM: it is faster there, and the W5500 driver hands its buffers to SPI DMA.

### Release

`tools/release.sh` builds every board (`boards/`) in every variant (`variants/`) into `dist/`: per board and
variant the app image `lgal_doser-<version>-<B>-<V>.bin` (OTA, e.g. `lgal_doser-0.1.0-d5v1-N16R8.bin`) and
`lgal_doser-<version>-<B>-<V>-full.bin` (bootloader, partition table, OTA data and app for the first USB
flash at address 0x0; an update upload rejects it with `full_image`, since it starts with the
bootloader) and the SBOM `lgal_doser-<version>-<B>-<V>.spdx.json` (see below), plus
`manifest.json`, `LICENSE` and `THIRD-PARTY-NOTICES.txt`. `BOARDS="d5v1" VARIANTS="N16R8" tools/release.sh` builds only some.
This script and the tools named below are those of the core in `components/lgal_core/tools/`.
The CI builds the same combinations (matrix in `.github/workflows/ci.yml`: add a new board
there).

On GitHub `.github/workflows/release.yml` does this: raise the version in `version.txt`, commit,
push the tag `v<version>`. The workflow checks that tag and `version.txt` match, builds
everything and at the same time runs the whole CI (`ci.yml`) on the tagged commit. Only when both
passed does it publish the release; a failed test leaves neither a release nor a changed beta
channel behind (a release takes as long as the slowest CI job, about 30 minutes). When only publishing
fails, "Re-run failed jobs" on GitHub goes on where it stopped (`publish_release.py`). The images contain no secret (see
[First start-up](#first-start-up-once-over-usb-before-installation)), so the workflow needs no
repository secrets. Tags with a pre-release part (`v1.0.0-rc.1`) become pre-releases, which
`releases/latest` skips. The devices then use
`https://github.com/<owner>/<repo>/releases/latest/download/manifest.json` as update source.

The text of the release page comes from `release_notes.py`: the section of `CHANGELOG.md`
whose heading names the version (a release candidate `0.2.0-rc.1` uses the section of `0.2.0`,
e.g. `## Unreleased – 0.2.0`) as a summary in bullet points, then every commit since the
previous version tag (a release skips its release candidates and compares with the previous
release), folded away under "All changes", and a link to the full comparison. So
keep the changelog section up to date before tagging.

#### SBOM

Every release carries a software bill of materials per board and variant,
`lgal_doser-<version>-<B>-<V>.spdx.json` (SPDX 2.2 JSON): every package linked into the image with
version, supplier, license and, where known, CPE and package URL – ESP-IDF and its parts, the
managed components, Preact and htm, and the own components. `sbom.py` writes it with
Espressif's [esp-idf-sbom](https://github.com/espressif/esp-idf-sbom) from the build's
`project_description.json`:

```bash
pip install esp-idf-sbom==1.5.0
python components/lgal_core/tools/sbom.py build-d5v1-N16R8 lgal_doser-0.1.0-d5v1-N16R8.spdx.json
```

The `sbom.yml` files describe what esp-idf-sbom cannot know: the project root and every own
component (supplier, GPL-3.0-or-later); the core has those of Preact and htm beside its copies of
them (`www/ui/vendor/`). The own components get the firmware version; the shared core
`components/lgal_core` keeps its own version from its `idf_component.yml` (changes in its
`CHANGELOG.md`), and its package URL names its commit. The CI creates the SBOM of every build, so
an invalid `sbom.yml` fails before a release.

Known vulnerabilities of the packages (NVD, by CPE) are listed by:

```bash
esp-idf-sbom check lgal_doser-0.1.0-d5v1-N16R8.spdx.json
```

For the [beta channel](#ota-update) every release also updates the pre-release `channel-beta`
(created on the first release): it holds only a `manifest.json` that names the newest version,
release candidate or release, with absolute addresses into the release of that version
(`channel_manifest.py`). An older release, e.g. a hotfix while a newer release candidate
is out, leaves it as it is. Devices on the beta channel read
`https://github.com/<owner>/<repo>/releases/download/channel-beta/manifest.json`.

`.github/workflows/ci.yml` runs the host tests under both sanitizers, a short fuzz run, the
checks, the end-to-end tests of the web UI and the build of all three variants on every push to
`main`, every pull request and every release. Every job runs in a Debian container (GitHub only
offers Ubuntu runners). The steps of both workflows are building blocks that the core has for all
LGAL devices (`components/lgal_core/.github/actions/`, described in its README); one of them installs
ESP-IDF 6.1.1.

## First start-up (once over USB, before installation)

Bootloader, rollback setting and partition table are written **only** by the USB flash. After
that all updates run over OTA.

Every device has its own secret in the `fctry` partition. From it the firmware derives the
device password (rating plate, setup Wi-Fi, first sign-in, password recovery) and the
engineering key. The firmware image itself contains no secret, so releases can be public.
Factory reset and OTA updates leave `fctry` untouched.

1. **Create the manufacturer master** (once, for all devices): a file `factory.secret` in the
   project folder with a long random line (at least 16 characters) that nobody else on the
   computer can read, e.g.
   `(umask 077; python3 -c "import secrets; print(secrets.token_hex(32))" > factory.secret)`; for
   a file from before `chmod 600 factory.secret`. It is not in git and never gets into the
   firmware. **Keep it safe and back it up:** without it the rating plate password and engineering
   key can no longer be computed from the MAC; whoever has it can do so for every device.

2. **Flash over USB** (board not yet plugged in), variant matching the module (see
   [Module variants](#module-variants)):

   ```bash
   idf.py -p /dev/cu.usbmodem* flash
   ```

   or `idf.py -B build-N8R8 -DVARIANT=N8R8 -p /dev/cu.usbmodem* flash`. From a release the
   complete file works too:
   `python -m esptool --chip esp32s3 write-flash 0x0 lgal_doser-0.1.0-d5v1-N16R8-full.bin`
   (it also overwrites `fctry`, so always do step 3 afterwards).

3. **Provision:** reads the MAC, writes the device secret
   HMAC-SHA256(master, "LGAL-DEVICE" + MAC) to `fctry` and shows the values for the rating
   plate:

   ```bash
   python3 tools/provision.py -p /dev/cu.usbmodem*
   ```

   With fewer pumps built in than the board has, `--pumps 1,2,3` also stores the factory
   population: the pumps fitted on delivery and again after every factory reset (default: all
   pumps of the board). `--board-rev 1.1` stores the revision of the circuit board (default
   1.0, see [Boards](#boards)). Provisioning again (e.g. after a full flash) needs the same
   values.

   **Device password on the rating plate** (e.g. a sticker inside the enclosure), not the
   engineering key. Both can be recomputed from the MAC at any time:

   ```bash
   python3 tools/ap_password.py AA:BB:CC:DD:EE:FF --engineering
   ```

   Afterwards `idf.py -p /dev/cu.usbmodem* monitor` shows MAC, host name, setup Wi-Fi and
   password at start.

   **Without provisioning** (e.g. a build from a release) the device creates a random secret
   itself at first start and shows device password and engineering key once on the serial
   console. Write these values down at once: nobody can compute them again. Provisioning later
   replaces them.

4. Plug in the board, connect the LAN cable.

## Access

| Way | Address | Sign-in |
|---|---|---|
| LAN | `http://lgal-doser-xxxx.local/` or DHCP/static IP | `/login` |
| Wi-Fi (fallback or fixed, see [Network](#network-m4)) | `http://lgal-doser-xxxx.local/` or IP | `/login` |
| Setup Wi-Fi `LG-Aquatic-Life-Setup-XXXX` | `http://192.168.4.1/` | Wi-Fi: device password, web: `/login` |

Sign-in on `/login`, a pure sign-in page with the logo, the user "admin" (shown for password
managers, the device has only this one user) and the password. Signed-in browsers are sent on to
the target right away; password, API keys and engineering live in the web UI.
- **Device password** (rating plate): it never signs in. It only sets the first own admin
  password (8–64 characters) in step 2 of the [initial setup](#initial-setup-m4) and resets a
  forgotten one through the setup Wi-Fi. Without an admin password `/login` leads to the setup.
- **Sessions** (cookie `lgal_session`, max. 16, only the SHA-256 of the token is kept) live in
  RAM: 7 days without use or 30 days absolute, sign in again after a restart or OTA. With
  **Stay signed in** on the sign-in page the cookie outlives the browser and the session is
  stored in NVS (`auth`/`sess`, max. 8; the last use is written at most once a day): it lasts
  90 days after its last use, across restarts and updates. Normal sign-ins never push out a
  stored one. Changing the password signs out all other browsers; **Sign out everywhere**
  (settings → sign-in) ends every session, stored ones included. API keys stay valid.
- **API keys** (max. 4) for apps, Home Assistant and scripts, header `X-API-Key: lgal_…` or
  `Authorization: Bearer lgal_…`. The key is shown only once; only its SHA-256 is stored. Keys
  survive restarts and password changes. What a key may do is chosen when it is created:

  | Access | Allows |
  |---|---|
  | `read` (Read only) | see all values, also live over the WebSocket; changes nothing |
  | `control` (Control, the default) | additionally operate the device: dose, prime and drain, schedules, lock times, pump settings, time, name, LED, restart and the updates of the update source. Enough for Home Assistant |
  | `full` (Everything) | additionally network, MQTT, update channel and daily check, upload firmware files, read or delete the crash report and, with the engineering key, the engineering area |

  Anything else gets 403 `key_not_allowed`. The access of a key stays as it is; for another one
  create a new key and delete the old one. Keys from before firmware 0.1.8 keep everything, and a
  firmware before 0.1.8 does not know the steps: after going back to one every key may do
  everything.
- **Failed attempts:** 5 free, then a wait per IP from 1 s, doubling up to 300 s. An IP is only
  forgotten after 1 h of quiet; if all 8 slots are taken, further IPs share one common wait
  (many addresses slow each other down).
- **Forgotten password:** hold the button for 3 s → setup Wi-Fi. Connected through it, `/login`
  can set a new admin password with the device password. Settings, schedules and calibration
  are kept.
- **Engineering** (manufacturer only): tap the firmware version in the web UI footer 7 times, key
  per device derived from the device secret (`tools/ap_password.py --engineering`). It applies to
  the signed-in session and locks 15 min after the last engineering request. With an API key that
  may do everything, the header `X-Engineering-Key` opens it for that request. On start the web UI
  locks an unlock that does not come from the same browser tab – a closed tab therefore stays
  locked.

Browser pages without sign-in redirect to the sign-in (`login?next=…`); API calls answer 401
`unauthorized`, 403 `key_not_allowed` or 403 `engineering_locked`.

The pages name every address relative to the start page (`api/v1/…`, `ui/…`, `login`), and the
device's redirects are relative too. So the web UI also works behind a proxy path, as Home Assistant
shows it in its sidebar when the user turns that on (`/api/lg_aquatic_life/ui/<id>/`). `next` is a
page of this device relative to the start page (`setup`, `#/pump/3`); the sign-in only follows it to
pages under its own start page.

The device accepts changing requests (everything except GET) from a browser only from its own
pages (Origin = Host, otherwise 403 `forbidden_origin`), including sign-in, sign-out, password
change, API keys and engineering unlock. In addition to the `SameSite=Lax` cookie (sent from
another site only when a page is opened, so a link or the typed address works; `Strict` made
Safari leave it out then and the page fell back to the sign-in page), this protects against
other devices under the same home domain. Clients without an Origin header
(Home Assistant, apps, scripts) are not affected.

All pages have a Content Security Policy: the browser runs only the script files of the device and
the scripts written in the pages, which it knows by their hash (`tools/csp.py` of the core works them
out when building). Text from outside, e.g. the name of a Wi-Fi network, cannot bring a script along,
even if a page showed it unescaped. Attributes with code (`onclick="…"`) do not work in the web UI
for that reason. Other sites may show the pages in a frame, as Home Assistant does.

In factory state (`setup_completed = false`) the setup Wi-Fi is always on and `/` leads to
the [initial setup](#initial-setup-m4). Until it is completed a signed-in browser reaches only the
setup itself: the wizard, sign-in, network, time, language, system information, the maintenance
page and firmware updates. Everything else – pumps, schedules, history, backup,
MQTT, engineering, the web UI and its WebSocket, new API keys – answers 409 `setup_required`
(pages: redirect to `/setup`). So nobody gets to the pumps before an own password is set and the
setup is finished; for a test run before shipping, set the device up and reset it afterwards.

## Initial setup (M4)

1. Connect to the setup Wi-Fi `LG-Aquatic-Life-Setup-XXXX` (password from the rating plate).
   The **captive portal** usually opens the setup on phones and laptops by itself; otherwise
   open `http://192.168.4.1/`.
2. The page **`/setup`** guides through five steps. The first two need no sign-in: language →
   own admin password, set with the device password from the rating plate (`auth/claim`, also
   stores the language). Then the browser goes to `/login` and signs in once with the new
   password (user "admin" – the password manager can save it here); after that the wizard goes on
   with network (LAN status, scan Wi-Fi, test, save) → time zone, NTP server, optionally time from
   the browser → finish. An interrupted setup goes on after signing in at the network step.
3. **Finishing** is only possible with an admin password and a connected LAN or Wi-Fi. The page
   shows the new addresses (`http://lgal-doser-xxxx.local/` and IP); 20 s later the setup Wi-Fi
   switches off.

| Topic | Behaviour |
|---|---|
| Captive portal | DNS server on the setup Wi-Fi answers every name (A) with `192.168.4.1`, other types empty. Unknown pages redirect setup Wi-Fi clients to `http://192.168.4.1/`. LAN/Wi-Fi clients get a normal 404. |
| Repeat | `/setup` stays reachable after finishing (link on the maintenance page), but then does not switch the setup Wi-Fi on again. |
| Factory reset | Button 10 s, maintenance page (enter the admin password again) or engineering menu erases everything (see [Button and LED](#button-and-led)) → initial setup starts over. |

## Network (M4)

In the web UI under **Settings → Network** (status for everyone, settings, Wi-Fi scan and connection test in the pro view).

| Topic | Behaviour |
|---|---|
| Interface | `auto` (default): LAN has priority. If the LAN has no address for 30 s (cable out, no DHCP), the Wi-Fi client starts; as soon as the LAN has an address again, the Wi-Fi radio goes off. `lan`: LAN only, Wi-Fi stays off. `wlan`: Wi-Fi only, Ethernet is switched off. |
| Addresses | LAN and Wi-Fi separately: DHCP or static (IP, mask /8–/30, gateway, DNS 1/2). The DNS servers follow the active interface. |
| IPv6 | Not used, the device has IPv4 addresses only. Many programs also ask for the IPv6 address of the `.local` name; the device answers at once that there is none, otherwise some browsers would wait 5 s. An internal address (`fe80::…`) would not do: it is only valid together with the network interface to send to. Home Assistant may pick it, loses that part and does not reach the device. Espressif's mDNS component cannot give this answer yet, so the core adds it when building, until Espressif has released it (`components/lgal_core/patches/mdns.cmake`). |
| Wi-Fi | WPA2 or newer (password 8–63 characters) or open. Reconnect with a wait of 2 s, doubling up to 60 s. No power saving (the device runs on mains): the radio stays awake, so answers do not wait up to a beacon interval (~100 ms). |
| Applying | Saved at once (NVS `net`), applied 1 s after the response – otherwise the response would not reach the browser at a new IP. |
| Connection test | Checks SSID/password/addresses without saving (max. 25 s); afterwards the saved settings apply again. |
| Locked out? | Button 3 s → setup Wi-Fi, open `http://192.168.4.1/` there, sign in and change it under Settings → Network (pro view). The setup Wi-Fi runs in parallel to the Wi-Fi client. |

Settings (`PUT /api/v1/net/settings`; missing fields stay, empty address = none):

```json
{"mode": "auto",
 "lan":  {"dhcp": false, "ip": "192.168.1.50", "netmask": "255.255.255.0",
          "gateway": "192.168.1.1", "dns1": "192.168.1.1", "dns2": ""},
 "wlan": {"ssid": "Reef", "password": "…", "dhcp": true}}
```

The Wi-Fi password is never returned (`"password_set": true`); without `password` the stored one
stays. Errors: 400 `invalid_param` with `field` (e.g. `lan.gateway`), 400 `wlan_not_configured`
for `wlan` without SSID.

## WebSocket (M4)

**`/api/v1/ws`** for live values, priming and draining. Sign-in as for the REST API (session cookie
or API key header). An API key that only reads gets the live values and may ping; every other
message is answered with `key_not_allowed`. Messages are JSON text frames.

| Topic | Behaviour |
|---|---|
| Status push | `{"type":"status","seq","utc","time_valid","pumps":[…]}` right after connecting, on every change (checked every 250 ms) and at least every 10 s. Per pump only the live values: activity, phase, progress (`done_ml`, `target_ml`, `rpm`, `prime_s`), container, daily amount, last run. Everything else comes from `GET /api/v1/pumps`. A client that stops taking data (phone locked, VPN gone) is disconnected as soon as a push waits 2 s for room in its send buffer; the pushes run in the web server, so a longer wait would hold up every request. The connection is reset (`SO_LINGER` 0) rather than closed gracefully, so its unsent frames do not hold RAM while the device would retransmit them to a sleeping client for minutes. |
| Requests | `{"type":"…","id"?:n,…}` → answer with the same `type`/`id`, `"ok"` and on error `"error"` (code). `{"type":"ping"}` for testing. When its sockets (20) run out, the device closes the connection with the oldest traffic; a delivered status push counts, so live connections stay open and idle browser connections go first. The web UI still pings about every 30 s. |
| Priming, draining | `{"type":"prime","pump":1,"action":"start\|beat\|stop"}` fills the tube, `{"type":"drain",…}` empties it backwards, the same fields, both at the pump's speed (a `tier` is refused with `invalid_param`). While holding, `beat` every 150 ms; `beat` and `stop` act on their own activity only (`not_priming` or `not_draining` otherwise). If the connection drops, the pump stops at once (additionally after `prime_heartbeat_ms` without heartbeat). |
| Security | Browsers only from the device's own pages (Origin = Host, otherwise 403 `forbidden_origin`). Max. 4 connections (503 `too_many_clients`). Sign-out, password change or a deleted API key end the connection (checked every 5 s and on every message). |

The web UI uses the WebSocket for live values, priming and draining and falls back to polling
and REST without it.

## Web UI (M5)

`http://lgal-doser-xxxx.local/` opens the UI (sign-in as under [Access](#access)). It has two
parts:

- The **frame**, the same on every LG Aquatic Life device, comes from the
  [core](https://github.com/ssiergl/lgal-core#web-ui) (`components/lgal_core/www/ui/`): header,
  menu and languages, the pages for settings and maintenance, and the access to the engineering
  area with its firmware update.
- The **pages of the doser** are in `components/webui/www/`: overview, pumps with their schedules,
  history, the lock times in the settings, and the other sections of the engineering area with the
  backup. `app.js` hands them to the frame, `lib/data.js` adds the pumps to the data it loads, and
  `lib/texts.js` replaces the texts of the core that say more on the doser, e.g. that an update
  locks the pumps.

Both are embedded in the firmware: the core gzip-compresses them at build time
(`CONFIG_LGAL_WEB_UI_DIR` names the doser's folder), together with the logo and the shared design
from `brand/` (≈ 370 KB with all languages and the license texts). They are updated with the
firmware over OTA – UI and API thus always match, and the rollback covers the UI as well. Preact
and htm sit unchanged in `components/lgal_core/www/ui/vendor/` (versions and checksums in the
README there); there is no Node build, `idf.py build` is enough.

The look every LG Aquatic Life device shares comes from the brand repository (`brand/web/`, GPL):
`lgal.css` (colour tokens of both themes, cards, buttons, forms, switches, dialogs, top bar,
background; served as `/ui/lgal.css`), `reef.js` (background reef, `/ui/lib/reef.js`) and
`flags.js` (flags and language picker, `/flags.js`). The styles of the frame and its pages follow
in `/ui/core/style.css`, and last `www/style.css` with what is the doser's own (pump colours,
overview, pump pages, …); the sign-in and setup pages need `lgal.css` only. Shared styles are
changed in the brand repository or the core, never overridden here.

| Topic | Behaviour |
|---|---|
| Pages | Overview, pump (detail with schedule), history, settings, maintenance (`/#/maintenance`, from the settings). Addresses as hash routes, e.g. `/#/pump/3` or `/#/history/3` (events pre-filtered to pump 3); old links `/#/schedule/3` open the pump. |
| Overview | Two layouts: from 940 px width (desktop, tablet landscape) two columns, the fifth card equally wide at the bottom left; below that one column (mobile, tabs as a bar at the bottom), on very narrow phones long values wrap. Per pump: container graphic with level (border yellow if it lasts fewer days than the warning threshold, default 7, red below the alarm threshold, default 4; both thresholds configurable per pump, dashed without container tracking), dosed / planned today (turquoise with boost, incl. the boost share of today's doses), range in whole days, rounded down (from the schedule; "< 1 day" with less than a day left, "0 days" at 0 ml), container amounts with 2 decimals, below them the content left, or "Empty" with the amount dosed (or skipped while paused) since then, next dose (highlighted with boost), running dose. Next to the status only small icon badges with counts for errors and warnings plus a boost icon (text as tooltip), so that all cards stay the same height; the texts (driver fault in the last run, container almost empty or empty – only one of the two, calibration missing or too old, daily limit, tube, lock time, skipped doses) are in the pump view. |
| Pump | Container card as summary, the same size for all pumps, below it one card each for alarms (red) and warnings (yellow) with the texts of the overview badges, only if there are any: large container graphic, dosed / planned today, range, next dose (with boost share; below it "incl. boost (+x ml per dose)" in turquoise), plus "Refilled" and "Change" (size 0 = no tracking); while the container is empty "Empty · … ml dosed since" with amount and doses as on the overview (from 255 doses on "255+", as the device counts no further), and after a refill with an amount since empty the question whether to make it up as a boost (in the unit of the boost card: for a plan that runs every day over as many days that each gets at most the plan's daily amount on top, at least up to the next dose, otherwise over as many doses that each gets at most a normal dose on top; "Adjust…" fills the boost card, a running boost is replaced and its rest included); dose now with progress and stop (lock time: message with end or "starts afterwards"), calibration wizard (start dialog asks whether the tube is primed and primes it there by holding – WebSocket with dead-man, otherwise REST; the only place to prime in simple, so that nothing runs by accident → measuring cup → apply or discard the measured amount), usage (daily limit, last run, total, pump tube hours; only in pro "Hold to fill", "Hold to empty" (backwards into the container) and "Pump tube replaced" – after a new pump tube "New pump tube – calibrate again" shows as a warning at the pump until it is calibrated). "Pump tube" is the worn tube in the pump head; plain "tube" is the whole line (filling, emptying, calibrating) and settings. Name, mode (automatic / manual only / off), calibration reminder (off, 3, 6, 9 or 12 months, default 3) and, with container tracking, what happens at an empty container (keep dosing, default, or pause) for everyone; speed when dosing, target amount of the calibration and fine-tuning only in pro. The settings form follows changes made elsewhere (another browser, Home Assistant) in the fields not edited, and saving sends only the edited ones. Simple shows active pro values as a hint. |
| Schedule | Card in the pump detail: today's doses on a 24 h bar with the current time, below it the plan – exactly one per pump. **Simple:** daily amount in N doses between two times, daily, with a preview of the times; a plan created in pro is only summarised and stays active (edit it in pro or replace it with a simple plan). **Pro:** plan kind "spread" (daily amount in N doses) or "single times" (up to 24 times with their own amount), daily / weekdays / every N days, and the behaviour after a power cut. Whether the plan runs is decided by the pump's mode (automatic / manual only). The bar shows unsaved changes at once; grid, daily limit and lock time conflicts are reported with the time or pumps and times. In pro: a hint while a pump with a plan has no daily limit; "Suggest a limit" fills twice the planned amount of a day into the settings of the pump, to be changed or saved there. Also in pro: export the pump's schedule as a JSON file and import it (also on another pump); the device checks the imported plan like an edited one. |
| History | For everyone: dosed amount per day as a small chart per pump (7, 14 or 30 days, or any period with two date fields, back as far as the history is kept), as bars (default) or line (remembered in the browser), with labelled axes (ml; weekdays or date, "today" always labelled); pointing or tapping names day, amount, number of doses and skipped doses (dot below the axis), plus a table view. Pro only: event list (doses, skipped doses, priming, emptying, calibration, container, tube, alarms) with filter by pump, kind and period (the same choice), "Load more" and CSV export. The pump detail links to the pump's history under "Usage". |
| Boost | Card in the pump detail (simple and pro): extra amount over 1–30 days or over the next 1–100 scheduled doses (ends with the last of them). The unit follows the plan: days for a plan that runs every day (daily, all seven weekdays, every 1 day), otherwise doses, as over days a boost lands on the few dose days in between; pro can switch. Before the start the device counts the doses of the period (`GET /api/v1/pumps/boost`), and the preview names them with the share of each and the end ("36 doses until Mon 14:05 · ≈ 0.17 ml extra per dose", over doses "≈ 0.50 ml extra per dose · until …"); with only one dose in the period it warns that this one gets it all, a period without doses cannot be started. Hint when there is no schedule or when the heaviest day (a dose day of the plan plus the share of its doses) would exceed the daily limit, with about how much of the boost fits; a running boost that the limit cuts says so. If the mode is not automatic, the card only says so in one line ("The pump is off – no boost possible."), a running boost is then paused but can still be ended. A running boost shows the rest, progress, end (day and time) and the remaining doses with their share, and can be ended; overview and header show it as well. |
| Lock times | Pro only, in the settings: pump pairs with a minimum gap in minutes (up to 10 rules) and whether a manual dose during the lock time is rejected or waits. On save the device checks all schedules against the rules and reports collisions. |
| Time | In the settings: device time and source (time server, clock module, by hand), warning for more than 2 min difference to the browser, a silent clock module or a lost time (backup battery), "Take the time from this browser". Time zone (list as in the setup wizard or POSIX string, suggestion from the browser) for everyone; time server (NTP) and last sync only in pro; date and time by hand (pro) only without time server – with a time server the device sets the clock itself. |
| Status LED | In the settings for everyone: what the LED shows right now, the meaning of the colours and the night mode (time window, ready light at night off / 10 / 25 / 50 %). |
| Network | In the settings: status (active interface, LAN and Wi-Fi address, signal, setup Wi-Fi, countdown to the Wi-Fi fallback) for everyone. Pro only: interface (automatic / LAN only / Wi-Fi only), DHCP or static addresses per interface (prefilled with the current ones), Wi-Fi scan, password, connection test and save; if the static LAN address changes, the page names the new one. A device on Wi-Fi leaves its network for the test: the page says so first, then waits until the device is back and shows the result. |
| MQTT | In the settings: connection status with the last error (host name, unreachable, TLS, sign-in) for everyone. Pro only: broker and port, encryption (none / TLS with public certificate / TLS with own CA certificate incl. upload, replace, remove), user and password, base topic, Home Assistant discovery with prefix, "Allow control via MQTT" with a warning and the list of topics. See [MQTT / Home Assistant](#mqtt--home-assistant-m6). |
| Sign-in | In the settings: change the password (or set it for the first time) and sign out for everyone; API keys (list, create with a choice of what the key may do, one-time display and copy, delete) only in pro. `/login` stays for sign-in and the forgotten password. |
| Maintenance | Firmware version, build date, address, uptime and a hint after a rollback for everyone; only with an [update source](#ota-update) the card "Updates": installed and available version (badge "Up to date" / "New: x.y.z"), time of the last check, link "What's new", "Check for updates", "Install x.y.z" with confirmation and progress, switch "Check daily", pro only: update channel stable/beta (beta with a warning, then a "Beta" badge and notice in every view); firmware update by `.bin` upload with progress (locked while a pump runs), afterwards the page waits for the restart and reloads; restart with confirmation; factory reset with the admin password entered again; licenses (GPLv3 and third-party software). Pro only: warning while http is allowed for updates, storage and OTA state, MAC, last reset reason, memory, log and crash report (download, delete). |
| View | **Simple** / **Pro**, stored per browser. Only in pro: detailed schedules, pump fine-tuning (speed, retract, daily limit), rules between pumps (lock times, queueing, power cut) plus network and MQTT settings, time server and API keys. What is set in pro stays active in simple. |
| Live values | Over WebSocket; without a connection the page polls every second. When the device does not answer, a question ends after 20 s with "No connection to the device", a change after 60 s, and the page only asks again when the last answer is there or its time is over. |
| Device | In the settings: device name (up to 32 bytes, e.g. "Reef tank") for header, Home Assistant and mDNS service. The host name follows from it (lower case, umlauts as ae/oe/ue/ss, otherwise "-", e.g. `reef-tank.local`); pro only: own host name (a–z, 0–9, "-", up to 32 characters). Without a name it stays `lgal-doser-xxxx`. mDNS takes the name at once, the router at the next address assignment. MQTT topics and Home Assistant IDs stay until "Move topics to the device name" is pressed in the MQTT card. |
| Appearance | Dark, light or as the system; language as on all device pages; time format 24 hours (default) or 12 hours with AM/PM for all shown times (remembered in the browser; time input fields follow the browser). In the background a coral reef in three depths, drawn by `reef.js` from the brand repository at load from a fixed seed (the same picture every time, ≈ 3 KB instead of ≈ 130 KB of SVG); seaweed sways, bubbles rise – off with "reduce motion". |
| Service | Click the firmware version in the footer 7× quickly → dialog for the engineering key, then straight to the [engineering menu](#engineering-menu-m6) (at once if it is already unlocked). The [backup](#backup-m6) and "Lock now" are there too. |
| Emergency | `/recovery` stays as a plain maintenance page without the web UI scripts (device info, firmware upload, restart, log, links to the web UI and setup; the shared design without logo, reef or animation) in case the UI does not load. It is deliberately not linked anywhere: type the address by hand, e.g. `http://lgal-doser-xxxx.local/recovery` (the user guide mentions it). |
| Files | `/ui/…` without sign-in (program code only, no device data), ETag and `no-cache`. |

### Mock server (without a device)

`tools/mock/` simulates the doser for the web UI – Python standard library only, `localhost`
only:

```bash
python3 tools/mock/doser.py
```

Then open `http://localhost:8767/` (optional: another port as argument). The pages come straight from
`components/webui/www/` and `components/lgal_core/www/`, with the security headers of the firmware;
after a change a reload is enough. REST API and WebSocket run with state in memory. The mock of the
core (`components/lgal_core/tools/mock/`) plays network, sign-in, time, MQTT and updates, plus setup
wizard (`/setup`), sign-in page and emergency page (`/recovery`). The doser adds its part to it: pumps
with dosing, priming and draining (dead-man) and calibration, schedules, history, backup and
engineering menu. Test values: admin password `test-admin-pw`, engineering key `test-eng-key`. It
starts signed in; after signing out it locks like the device: pages redirect to the sign-in, API calls
answer 401; after five wrong passwords the sign-in waits 1, 2, 4 … s (429). An address it does not
know answers 404 with the header `X-Mock-No-Route`, so the contract test (see Checks) finds firmware
routes the mock lacks. The state is lost on exit.

The environment sets the state in which it starts, `components/lgal_core/tools/mock/server.py` lists
all settings. `MOCK_FACTORY=1` starts in factory state; `MOCK_BOARD_REV=1.1` simulates board v1.1 with
24 V sense, `MOCK_SUPPLY=<volts>` its supply (default 24.1; below 20 V doses answer `supply_low`, below
12 V `supply_missing`). `MOCK_STRICT_AUTH=1` signs in per client like the firmware (session cookie or
API key, also `X-Engineering-Key`) instead of one shared state and starts signed out; the end-to-end
tests and those of the acceptance script use it. `MOCK_PREFIX=/proxy/d1/` serves the pages only under
this path, as behind a proxy (Home Assistant); every other address answers 404. `MOCK_DEMO=1` is a
clean device for the screenshots of the guides (`tests/e2e/screenshots.config.js`): five pumps set up
and calibrated, no fault. While it runs, `curl -X POST 'http://localhost:8767/mock/motor?open=3'` takes
the motor off pump 3, so that its doses end with a fault; `open=0` connects all motors again.

## OTA update

In the web UI under maintenance, via the emergency page (`/recovery`) by file upload, or by
script:

```bash
python3 tools/ota_upload.py lgal-doser-xxxx.local          # asks for the admin password
python3 tools/ota_upload.py lgal-doser-xxxx.local --key    # asks for an API key
```

Sign-in: what is typed in does not show. For scripts the tool takes `LGAL_API_KEY` or
`LGAL_PASSWORD` from the environment; a value right after `--key` or `--password` works too, but
stays in the history of the shell. The API key has to be one that may do everything. A new device
needs its admin password from the setup first (steps 1 and 2); updates work from then on, also
before the rest of the setup is done. With a password the script signs in again by itself after the
restart.

Procedure and protection:
- The image is checked before writing (ESP32-S3, project name `lgal_doser`, flash size, board) and
  verified by hash after writing.
- The new image starts as `PENDING_VERIFY` and is marked valid after 60 s of stable running as
  soon as motor control, dosing engine and scheduler run and the web server is reachable (LAN,
  Wi-Fi or setup Wi-Fi). If it is not yet (router restarting, Wi-Fi still connecting), the device
  checks again every 10 s for up to 5 min. Whether the pump drivers answer does not count: that
  depends on the hardware and is an alarm of its own.
- Until then the other slot holds the firmware to go back to, so another update is refused (409
  `ota_unconfirmed`, "The last update is still being checked").
- Crash, watchdog or power cut before that, or the check still fails after these 5 min: automatic
  **rollback** to the previous firmware. A restart the user asks for in that time (web UI, API,
  factory reset) is no failure: the image is marked new again and checked once more after the
  restart. Restarts the firmware triggers on its own (24 V back) are not, so a firmware that keeps
  restarting still rolls back.
- From the moment an update is accepted no dose starts: a manual one gets 409 `locked`, a
  scheduled one waits (at most `max_delay_min`). The pump drivers are switched off for the
  duration of the update. The same holds for a rollback after a failed check: the pumps work then,
  so what runs may end first (10 min at most), before the device restarts.

**Update source:** a fixed address of the release manifest, e.g.
`https://github.com/<owner>/<repo>/releases/latest/download/manifest.json`. Factory value from
`CONFIG_LGAL_OTA_SOURCE` in `sdkconfig.defaults`: the releases of this repository (a build from a
fork sets its own address there, empty = no source); it can only be changed in the
[engineering menu](#engineering-menu-m6). "latest" skips pre-releases. The manifest names the version and, per board
(`d5v1`, …) and module variant (`N8R8`, `N16R8`, `N32R8`, by flash size of the build), file,
SHA-256 and optionally size:

```json
{"version":"0.2.0","notes":"https://github.com/<owner>/<repo>/releases/tag/v0.2.0",
 "builds":[{"board":"d5v1","variant":"N16R8","url":"lgal_doser-0.1.0-d5v1-N16R8.bin","sha256":"<64 hex characters>","size":1234567}]}
```

- `url` absolute or relative to the configured manifest address (not to the target of a
  redirect); `notes` is only taken as an http(s) address. Manifest at most 4 KB.
- Versions follow Semantic Versioning; a pre-release (`1.0.0-rc.1`) is older than `1.0.0`. Only
  a version newer than the running one is offered.
- **Automatic check** (on by default): about 10 min after start, then daily, hourly after an
  error. It only reports – nothing is ever installed without an order.
- Installing loads the manifest once more, then the file of the device's own board and variant; if SHA-256
  or size do not match, the image is discarded before it becomes active. Otherwise as with an
  upload (locked while a pump runs; rollback protection).
- Source and file follow the https and http rules of the update from a URL.
- **Channel:** while the source is the factory one, the admin chooses in the pro view under
  Maintenance → Updates between **Stable** (factory setting) and **Beta**: the manifest of the
  beta channel (`CONFIG_LGAL_OTA_SOURCE_BETA`, see [Release](#release)) also offers release
  candidates. Switching to beta needs a confirmation with a warning; while beta is on, the card
  shows a "Beta" badge and a warning in every view. Back to stable never installs an older
  version: the device keeps the release candidate until a newer release is out (or the
  release file is uploaded). An own source from the engineering menu has no channel; setting
  one switches the channel back to stable.

**Update from a URL:** the device downloads the `.bin` itself, e.g. from a release page – in the
[engineering menu](#engineering-menu-m6) or over REST with engineering unlock:

```bash
curl -H "Authorization: Bearer lgal_..." -H "X-Engineering-Key: ..." -d '{"url":"https://example.com/lgal_doser.bin"}' \
     http://lgal-doser-xxxx.local/api/v1/ota/url
```

- By default only **https**; the server certificate is checked against the list of public
  certificate authorities included in the firmware. Up to 5 redirects.
- **http** can be allowed in the engineering menu (with confirmation). While that is active, the
  maintenance page (pro) shows a warning, and every http address is confirmed once more before
  the start: over http the firmware can be swapped unnoticed on the way. Without this permission
  a redirect from https to http is rejected as well.
- Progress and result also go to `<base>/ota/state` (MQTT).
- Rejected while a pump runs (`pump_running`), an update is already running (`ota_in_progress`) or
  the last one is not confirmed yet (`ota_unconfirmed`); the download runs in the background, check,
  restart and rollback as with the upload.

## Acceptance test on the device

`tools/acceptance.py` checks a device on the network, after every release candidate and at the
hardware test. It only reads unless asked to dose or update:

```bash
python3 tools/acceptance.py lgal-doser-xxxx.local --snapshot before.json    # asks for the admin password
python3 tools/acceptance.py lgal-doser-xxxx.local \
    --ota build-d5v1-N16R8/lgal_doser.bin --expect-version 0.1.0-rc.9
python3 tools/acceptance.py lgal-doser-xxxx.local --dose 1:2                # asks again before dosing
```

- **Access:** every GET route of the firmware sources answers 401 without a sign-in (only
  `auth/status` and `system/language` are open), the WebSocket as well; a wrong password is
  refused; a change or a WebSocket from a foreign page gets 403; the engineering area is locked.
- **Firmware:** version (`--expect-version`), update confirmed (`VALID`; `PENDING_VERIFY` is a
  warning), no rollback, last start not a crash (panic, watchdog, brownout), no stored core dump,
  free memory.
- **Device:** clock and clock module, network, 24 V supply (board v1.1), no update running;
  per pump mode, last result, calibration and skipped doses (warnings).
- **Hardware** (with `LGAL_ENG_KEY`): every fitted driver answers on UART and has its registers
  set, no fault, drivers off at rest, error rate of both UART buses, clock module, EEPROM (if it is missing: the I²C bus scan of the
  last start from the log), history storage.
- **Live connection:** the WebSocket sends the status at once and answers a ping.
- **Settings:** `--snapshot` writes them (pumps, schedules, locks, network, MQTT, LED, time,
  updates, API key names – only with the password, the device lists its keys to a session only; with `LGAL_ENG_KEY` also the engineering values and drivers) to a file,
  `--compare` lists every difference. `--ota` uploads the image, waits for the restart, checks the
  other partition and runs all checks again, then compares the settings with the state before.
- **Test dose** (`--dose PUMP:ML`, up to 50 ml, repeatable): asks for a measuring cup first
  (`--yes` without asking); the result and the dosed amount are checked, the amount in the cup is
  for you to read.

The script asks for the admin password, or takes `LGAL_API_KEY` or `LGAL_PASSWORD` from the
environment, and the engineering key only from there (`LGAL_ENG_KEY`). An API key that only reads is
enough for the checks; `--dose` needs one for control, `--ota` and the engineering key one that may
do everything. So that a secret does not stay in the shell history, read it into the environment
instead of typing it into the command:

```bash
read -rs LGAL_ENG_KEY && export LGAL_ENG_KEY    # type the key (it does not show), then Enter
```

Exit code 0: passed (warnings allowed), 1: a check failed, 2: not reachable or sign-in refused. A
session's engineering access is locked again at the end.

## Long-term test on the device

`tools/endurance.py` watches a device for 24 hours (`--hours`) without changing anything: the
pumps dose by their own schedules, so their tubes must end in a container. Every minute
(`--interval`) it reads the device, every 5 minutes the plans of the day and the hardware, and
every 15 minutes (`--report`) it prints a status line; restarts, outages, network changes and
driver problems show at once. `--log run.csv` keeps every sample (memory, response time,
network, supply, WebSocket frames, chip temperature). Ctrl-C ends the run early and checks what
was recorded. Keep the computer awake for the whole run, e.g. on a Mac:

```bash
caffeinate -i python3 tools/endurance.py lgal-doser-xxxx.local --log run.csv
```

At the end it checks:

- **Run:** every sample answered (an outage of 3 minutes or more fails), response times, no
  restart (uptime went back: fails, with the reset reason), no new core dump, the firmware did not
  change.
- **Memory:** lowest free memory, a leak (free memory in the last hour more than 16 KiB below the
  first hour, from 3 hours on), largest free block.
- **Clock and network:** valid time all along, at most 10 s from this computer's clock, an NTP
  sync (from 4 hours on, when a time server is set), the same network interface all along, the
  24 V supply (board v1.1).
- **Live connection:** a WebSocket stays open the whole run and pings every 30 s; drops or more
  than 30 s without a status frame are warnings.
- **Doses:** per pump in automatic mode, every slot the schedule planned in the run (except the
  last 15 minutes) has its entry in the history: done (with the amount; less than the target is
  a warning), skipped with its reason (warning), failed or missing (fails). Doses without a
  slot are warnings, alarms of the run warnings or, for driver, clock and supply faults, failures.
  A dose may start up to the longest lock time of its pump plus the longest delay of the scheduler
  (engineering value, 30 minutes when the script has no engineering key) after its slot.
- **Hardware** (with `LGAL_ENG_KEY`): every fitted driver answers without a fault the whole run,
  error rate of both UART buses during the run, chip temperature, the stack every task of the
  firmware had left at its tightest moment (less than 300 bytes is a warning), no history events
  dropped.

Sign-in and exit codes as in the acceptance test.

## API

All endpoints need a session or an API key (see [Access](#access)): a key that only reads for GET,
one for control when a request changes something, one that may do everything where the table says
"full access" and for all endpoints that need the engineering unlock. Reachable without sign-in:
`/login`, `/setup`, `/api/v1/auth/status`, `/api/v1/auth/login`, `/api/v1/auth/claim`,
`/api/v1/auth/recover` and `GET /api/v1/system/language`. Before the initial setup is completed only
the setup is open (409 `setup_required`, see [Access](#access)). The `engineering` endpoints and all
`/api/v1/hw/…` endpoints additionally need the engineering unlock.

**Parameters:** a query parameter that is not given keeps its value (settings) or takes its
default. A number that is malformed, empty or out of range, a text that is too long and an unknown
word are refused with 400 `invalid_param`: `message` says what is allowed, and nothing is changed.

**Languages:** firmware, logs and API are English. Errors always come as
`{"error":{"code":"pump_busy","message":"Pump is busy"}}`; the `code` is fixed and is translated
by the pages (English default; German, French, Spanish, Italian, Dutch, Polish, Turkish,
Chinese – all but German machine-translated). The English texts of the web UI sit next to the code
(`add()` in each view); every other language is one file `lang/<code>.json` with all keys in each
of its two parts (`components/webui/www/` and `components/lgal_core/www/ui/`), loaded only when
that language is used – a missing key shows in English. The device pages (sign-in, setup,
`/recovery`) carry their dictionaries inline, because `/recovery` must work without the web UI.
New language: in the core the entry in `settings::kLanguages` and in `languages` of `lib/i18n.js`,
the file in `lang/` and the dictionaries in the device pages, in the doser its file in `lang/` and
its texts for the device pages (`components/webui/core_i18n.js`). The UI language is a device
setting, chosen with a picker that shows the flag of each language (`/flags.js`) on the sign-in,
setup and `/recovery` pages and in the settings of the web UI.

| Method | Path | Function |
|---|---|---|
| GET | `/` | web UI (M5); in factory state redirect to `/setup` |
| GET | `/recovery` | maintenance page (emergency, in the firmware image) |
| GET | `/ui/…` | files of the web UI (without sign-in) |
| GET | `/favicon.ico` | redirect to `/ui/icon.svg` (browsers ask for it on their own) |
| GET | `/apple-touch-icon.png`, `/apple-touch-icon-precomposed.png` | home screen icon (as `/ui/apple-touch-icon.png`, which every page names; Safari asks for these paths on its own) |
| GET | `/login` | sign-in, forgotten password (setup Wi-Fi), first own password |
| GET | `/api/v1/net/status` | active interface, LAN, Wi-Fi (state, RSSI, failure reason), setup Wi-Fi, `fallback_in_s` |
| GET / PUT | `/api/v1/net/settings` | settings (JSON, see [Network](#network-m4)); PUT (full access) takes partial documents |
| POST / GET | `/api/v1/net/scan` | start Wi-Fi scan / result (`idle\|running\|done\|failed`, strongest first) |
| POST / GET | `/api/v1/net/wlan/test` | full access: connection test `{"ssid","password"?,"dhcp",…}`, starts 1 s after the answer (over Wi-Fi the device cannot be reached meanwhile) / every key: result (`ok` with `ip`, `failed` with `reason`) |
| GET | `/api/v1/auth/status` | signed in?, password set?, this browser stays signed in (`remember`), how many do (`remembered`), engineering time left, recovery possible?; with an API key what it may do (`access`) |
| POST | `/api/v1/auth/login` | `{"password","remember"?}` → session cookie (`remember`: stay signed in for 90 days after the last use, also across restarts); without an admin password 409 `password_not_set` |
| POST | `/api/v1/auth/claim` | `{"device_password","new","language"?}` first admin password, only while none is set; no session |
| POST | `/api/v1/auth/logout` | end session |
| POST | `/api/v1/auth/logout_all` | end every session, stored ones included (session); API keys stay valid |
| POST | `/api/v1/auth/password` | `{"current","new"}` |
| POST | `/api/v1/auth/recover` | `{"device_password","new"}`, only from the setup Wi-Fi |
| GET / POST / DELETE | `/api/v1/auth/keys[?slot=1]` | list API keys / create `{"name","access"?}` (`read`, `control` = default, or `full`; after the initial setup) / delete (session) |
| POST / DELETE | `/api/v1/auth/engineering` | `{"key"}` unlock / lock |
| GET | `/api/v1/system/info` | model and board, version, partition, OTA status, network, memory, time, language, links; `board_rev` (`"1.1"`), `eeprom_ok` (`false` = the EEPROM does not answer) and on a board with 24 V sense `supply` (`{"state":"ok"\|"low"\|"missing","volts"}`) |
| GET / POST | `/api/v1/system/language?lang=en\|de\|fr\|es\|it\|nl\|pl\|tr\|zh` | UI language |
| GET / PUT | `/api/v1/system/led` | shown state (`shown`), its name while a pump runs (`active_name`: `"dosing"`) and night mode / `{"night":{"enabled","start":"22:00","end":"07:00","brightness":0..100}}` (missing fields stay, 400 `invalid_param` with `field`) |
| GET / PUT | `/api/v1/system/time` | time, source, time zone, NTP server / `{"timezone"?,"ntp_server"?,"utc"?}` or instead of `utc` `"local":"2026-11-10T18:30"` (local time of the device; everything checked before anything is applied; 400 `invalid_param` with `field`) |
| GET | `/setup` | initial setup (page without sign-in) |
| GET / PUT | `/api/v1/system/device` | `name`, `hostname` (in use), `own_hostname` (`""` = from the name), `default_hostname` / `{"name","own_hostname"}` partially; 400 `invalid_param` with `field` |
| GET | `/api/v1/setup` | `completed`, `password_set`, `connected`, `hostname`, `urls` |
| POST | `/api/v1/setup/complete` | finish the setup (409 `password_not_set` / `not_connected`), setup Wi-Fi off after 20 s |
| GET | `/i18n.js` | shared translation base of the pages (without sign-in) |
| GET | `/flags.js` | flag icons of the languages and the styles of the language picker, for the pages and the web UI (without sign-in) |
| GET | `/api/v1/system/log` | RAM log of the last ~32 KB |
| POST | `/api/v1/system/reboot` | restart: running jobs stop first as with the stop button (the amount not pumped is credited, history `aborted`), new ones wait (`locked`, a scheduled dose runs after the restart); after 2 s at most it restarts anyway |
| GET / DELETE | `/api/v1/system/coredump` | full access: last crash dump (ELF) / delete |
| POST | `/api/v1/system/factory_reset` | `{"password":"…"}` – factory reset with restart; only with a browser session (no API key) and the admin password, failed attempts count as for sign-in (403 `wrong_password`, 429 `too_many_attempts`) |
| POST | `/api/v1/ota/firmware` | full access: firmware upload (raw `.bin`); 409 `pump_running` / `ota_in_progress` / `ota_unconfirmed` (the last update is still being checked, see [OTA update](#ota-update)) |
| GET | `/api/v1/ota/release` | last check of the update source: `{"source","channel"(null = no choice),"board","variant","current","auto_check","checking","checked_at"(null = not yet / clock unknown),"latest"(null = unknown),"available","notes"?,"error"?,"detail"?}` |
| POST | `/api/v1/ota/release/check` | check the source now → 202 `started` (result at `GET /api/v1/ota/release`); 400 `no_source` |
| POST | `/api/v1/ota/release/install` | install a newer version of the source → 202 `started`, progress at `GET /api/v1/ota/status`; errors there e.g. `no_update`, `sha256_mismatch`, `manifest_invalid`, `no_build`; 409 as for the upload |
| POST | `/api/v1/ota/url` | engineering. `{"url":"https://…"}` → 202 `started`, the device downloads itself; 400 `invalid_url` / `http_not_allowed`, 409 as for the upload |
| GET | `/api/v1/ota/status` | `{"state":"idle\|running\|failed\|rebooting","source":"api\|mqtt","http","received","total","error"?,"detail"?}` |
| GET / PUT | `/api/v1/ota/settings` | `{"source","channel","auto_check","allow_http"}`; `auto_check` `true` by default, `allow_http` `false` by default. `channel` `"stable"` (factory setting) or `"beta"`, `null` while there is no choice; 409 `no_channel` then. PUT needs full access; `source` and `allow_http` only change with engineering (`source` or `channel` changed → immediate check) |
| GET | `/api/v1/pumps` | status, calibration, retract, limit, container, tube of all pumps; `fitted` = fitted; `last` = the last run, with the `result` `fault` its cause in `fault` (as in the [history](#history-m6)) |
| POST | `/api/v1/pumps/dose?pump=1&ml=1.5` | dose (optional `tier=0..2`, another value: 400 `invalid_param`). During a lock time: 409 `collision_lock` with `retry_at`/`retry_local`, `pump` (holding the lock) and `ask`, or 202 `queued` (lock rule "queue"). With the rule "ask" the caller repeats it with `lock=queue` (wait) or `lock=override` (dose anyway); `lock=` is refused (400) with any other rule |
| POST | `/api/v1/pumps/stop?pump=1..5` | soft stop, the retract still runs; discards a queued dose. One pump at a time, as in the web UI (`pump=0` is refused) |
| POST | `/api/v1/pumps/prime?pump=1&action=start\|beat\|stop` | priming at the pump's speed (a `tier` is refused) with dead-man heartbeat (better over WebSocket); `beat` and `stop` act on priming only, a dose, calibration or draining that runs keeps running (nothing to stop: 200 all the same, a `beat` without priming: 409 `not_priming`) |
| POST | `/api/v1/pumps/drain?pump=1&action=start\|beat\|stop` | empty the tube: runs backwards into the container while held, like priming (pump's speed, no `tier`, dead-man; `beat` and `stop` act on draining only, a `beat` without draining: 409 `not_draining`) |
| GET | `/api/v1/ws` | WebSocket: status push, priming and draining (see [WebSocket](#websocket-m4)) |
| POST | `/api/v1/pumps/calibrate?pump=1&action=start[&ml=10]` | calibration run at the pump's speed, the one it doses at (the amount per revolution depends a little on it; a `tier` is refused); then `action=apply&measured_ml=…` (409 `pump_busy` while the pump runs) or `cancel` |
| POST | `/api/v1/pumps/settings?pump=1&…` | `name`, `mode=auto\|manual_only\|disabled`, `tier`, `daily_limit_ml`, `retract_rev` (revolutions, `off` = 0 = off, `global` = service value; off by default), `direction=cw\|ccw` (direction seen from the front of the pump, set via `GCONF.shaft`, `cw` by default; only while no job of the pump runs, also not between its moves, otherwise 409 `pump_busy`; applied and saved before the other parameters, which stay unchanged if that fails), `warn_days`/`low_days` (own container thresholds in days of range, 0 = service default; alarm at most equal to warning, checked when one of the two changes), `remind_months` (calibration reminder 0–24 months, 0 = off), `on_empty=continue\|pause` (at a tracked container at 0 ml: keep dosing, default, or refuse every dose with 409 `container_empty` until it is refilled) |
| POST | `/api/v1/pumps/container?pump=1&…` | `capacity_ml`, `remaining_ml` (capacity only = new, full container; each at most 100 l, the remaining amount at most the capacity); a new amount starts the count since empty again |
| POST | `/api/v1/pumps/tube?pump=1&hours=0` | set/reset the tube counter; `hours=0` = new tube: `calibration.tube_changed` stays `true` until the next calibration |
| GET | `/api/v1/history?…` | events, newest first: `pump=1..5`, `kind=dose,skip,…`, `days=1..90`, or `from_date`/`to_date` (`YYYY-MM-DD`, local days, both inclusive, at most 90 days), or `from`/`to` in UTC seconds, `limit=1..500` (100), `offset` → `{"events":[…],"more"}` (see [History](#history-m6)) |
| GET | `/api/v1/history.csv?…` | the same filters as a CSV download, without limit |
| GET | `/api/v1/history/daily?days=14` | dosed amount, number of doses and skipped doses per local day and pump (1–90 days up to today, or `from_date`/`to_date` as above; oldest first; empty without a valid time) |
| GET / POST | `/api/v1/history/settings?keep_days=30` | retention `keep_days` (30–90, 90 by default; a shorter time from an older firmware or backup is raised to 30); changing only with engineering unlock |
| DELETE | `/api/v1/history` | delete the history and reset today's amounts and skipped doses (engineering) |
| GET | `/api/v1/backup?secrets=0\|1` | backup of the whole configuration (engineering, see [Backup](#backup-m6)) |
| POST | `/api/v1/backup?parts=system,network,pumps,engineering,mqtt,auth` | restore a backup (engineering); everything checked first, then the chosen parts applied; 409 `pump_busy` while a pump runs, 409 with the reason when the schedules would not fit afterwards (see [Backup](#backup-m6)) |
| GET / PUT | `/api/v1/mqtt` | MQTT settings (without password, `password_set`), base topic and port in use, `name_topic` (base topic with the current host name), connection status `disabled\|connecting\|connected` with the last error, CA info; PUT (full access) partial, leave out the password = keep, `""` = delete; the answer comes at once, the connection changes in the background |
| PUT / DELETE | `/api/v1/mqtt/ca` | full access: CA certificate(s) as PEM text in the body (max. 8 KB, checked) or remove (409 `ca_in_use` while TLS "own CA certificate" is active); only a connection that uses it is interrupted |
| GET / POST | `/api/v1/engineering/dosing?…` | engineering: `retract_rev`, `calib_ml`, `tier1_rpm`…`tier3_rpm`, `prime_max_s`, `prime_heartbeat_ms`, `min_dose_ml`, `tube_life_h`, `limit_mode=calendar_day\|rolling_24h`, `warn_days` (warning when the container lasts fewer days, default 7), `low_days` (alarm "almost empty", default 4; 0 = off each, alarm at most equal to warning); 409 `dose_too_small` with the pump (see below) for a `min_dose_ml` above a dose of a saved schedule, and 409 `speed_too_high` for a speed that a pump cannot reach with its microsteps (`pump`, and `max_rpm` = the highest speed it can, see [step clocks](#hardware-m1)); nothing is changed then |
| GET / PUT | `/api/v1/pumps/schedule?pump=1` | schedule of a pump (JSON, see below) + time grid `grid_min` + today's doses |
| GET | `/api/v1/pumps/boost?pump=1&days=3` | preview of a boost started now over `days=1..30` or `doses=1..100`: `doses` = scheduled doses of the period (0 = none, the start answers `no_slots`), `end_utc`/`end_local` = its end (days: now + days × 24 h, doses: the last of them) |
| POST | `/api/v1/pumps/boost?pump=1&ml=30&days=3` | start a boost, spread over `days=1..30` days or the next `doses=1..100` doses; `action=stop` ends it |
| GET | `/api/v1/schedule/status` | next dose (`ml` incl. the expected boost share, that as `boost_ml`), delay, queue, doses skipped today and the last skipped one (`last_skip`: reason and time), the alarm of a dose that failed or was missed (`dose_alarm`: `level` `critical` or `warning`, and `reason`; null without one, see [Schedule](#schedule-m3)), the last dose (`last_run`: its end, see the dosing engine), the plan (`plan`: `every_day`, and `day_ml` and `day_doses` of a day it runs; null without one), boost (rest, `days` or `doses`, `doses_left`, `per_dose_ml`, `today_ml` = boost share of today's doses, `limited` = the daily limit had no room for a part so far, start and end; with a dose window the end is its last dose), range of all pumps |
| GET / PUT | `/api/v1/schedule/locks` | lock times between pumps + rule for manual doses (JSON) |
| GET / POST | `/api/v1/engineering/scheduler?…` | engineering: `grid_min` (divisor of 1440, ≤ 60), `max_delay_min`; 409 with the reason (see below) when the saved schedules do not fit the new grid, nothing is changed then |
| GET | `/api/v1/engineering/telemetry` | engineering: uptime, reset reason, chip temperature, heap (free, minimum, largest block, fragmentation), PSRAM, NVS entries, LittleFS and history, stack reserve per task (least stack ever left in bytes, tightest first) |
| POST | `/api/v1/engineering/reset?what=network` | engineering: reset the network settings (applies after 1 s); the factory reset is only on the maintenance page with the admin password |
| GET | `/api/v1/hw/status` | board (`id`, `rev`, `model`, `pumps`), drivers and pumps of the board, RTC, EEPROM, UART statistics; fitting `fitted` (now), `fitted_next` (after the next restart) and `fitted_factory` (factory population, `provision.py --pumps`) |
| POST | `/api/v1/hw/channels?pumps=1,2,3,4` | save the fitting (at least one pump), applies after a restart |
| POST | `/api/v1/hw/pump/run?pump=1&steps=±N&sps=N` | raw run of at most 300 revolutions (`max_steps` in `/hw/status`, about 80 ml) with the ramp of the driver configuration (optional `force=1`; `accel`/`vstart` are refused with 400 `invalid_param`, the ramp is set with `config`) |
| POST | `/api/v1/hw/pump/stop?pump=1..5&mode=soft\|hard` | stop of one pump |
| POST | `/api/v1/hw/pump/config?pump=1&run_ma=…` | `run_ma`, `hold_ma`, `microsteps`, `full_steps`, `invert`, `accel`, `vstart`; only while no job of the pump runs (409 `pump_busy`). Saved also when the driver does not answer (502 `driver_config_failed`, it gets the values when it is configured again); if they cannot be saved, the old values stay (500 `storage_error`). 409 `speed_too_high` as above, when the speeds in use are too high for the new microsteps |
| GET | `/api/v1/hw/tmc?pump=1` | TMC2209 raw registers |
| POST | `/api/v1/hw/rtc/aging?offset=…` | DS3231 aging offset by hand (−128…127), only without time server (otherwise 409 `ntp_active`: automatic trimming) |
| POST | `/api/v1/hw/eeprom/test` | EEPROM write/read test |

Analysing a core dump:

```bash
idf.py coredump-info -c coredump.elf
```

## Hardware (M1)

| Assembly | Implementation |
|---|---|
| TMC2209 | UART on GPIO38/GPIO4 (TX/RX, pumps 1–4) and GPIO39/GPIO5 (pump 5), 115200 Bd; TX through 1 kΩ, RX directly on the bus. The echo of every request is checked and discarded; reply delay SENDDELAY = 24 bits (several drivers on one bus). Configuration: StealthChop, interpolation, current by register (Rsense 0.11 Ω), freewheeling at holding current 0. Checked via IFCNT, reconfiguration after a driver reset (GSTAT). A change of direction (`GCONF.shaft`) is read back before the pump starts; if the driver does not take it, the pump does not start and the driver is configured again. |
| Step clocks | Pumps 1–4: RMT (exact step count by encoder). Pump 5: MCPWM + PCNT (counter stops at the target value). Trapezoidal ramp in integer arithmetic, all 5 in parallel, IRAM-safe. At most 100,000 steps/s: 600 rpm with up to 32 microsteps, 468 rpm with 64, 234 with 128, 117 with 256. |
| EN | shared: on as soon as a pump runs; off 0.5 s after the last run (unless holding current > 0). A crash switches it off first of all, before the crash report is written: the step clocks run in hardware and would go on until the restart. |
| Monitoring | every 100 ms while running: SG_RESULT, PWM_SCALE, DRV_STATUS (short circuit/over-temperature → stop). In turn every second: driver present, GSTAT. A driver that does not answer, or does not take its configuration, for 30 s is an alarm (`driver_unavailable`). |
| Watchdog | Motor control, dosing engine and scheduler are under the task watchdog, like the idle tasks of both cores: if one of them hangs for 10 s, the pumps stop, the device writes a crash report and restarts (reason `watchdog` in the [history](#history-m6)). |
| Memory check | A function that writes past the end of a buffer on its stack ends in a crash report and a restart, pumps off first, instead of going on with damaged data (`CONFIG_COMPILER_STACK_CHECK_MODE_NORM`). |
| Emergency mode | A device that crashes again and again hardly doses. After three crashes in a row (or watchdog restarts, each less than 10 min after the start) it starts without the network and all that belongs to it (LAN, Wi-Fi, web server, MQTT, updates) and goes on dosing by its schedules; the LED blinks red, the history has the entry `emergency`. After an hour, when no pump has anything to do, it restarts with the network. One more crash leads back at once, 10 min without one end the count. If it crashes three times without the network as well, that is not the cause, and it starts with it again. A power cut or the button held for 3 s ends the emergency mode at once. A device that is not set up yet never goes into it: it has no schedule to go on with, and the setup needs the network. The count is in the RTC memory, which a restart leaves as it is (`lgal/emergency.h` and `lgal/start.h` of the core, host-tested). |
| Motor not connected | A run stops with the fault `motor_open` when a motor is not plugged in or one of its wires is broken. The open load flag of the driver alone does not say so, it may also be set with a motor that turns; the current control must have gone up to its limit as well (PWM_SCALE_SUM = 255, a connected motor needs about 150 at 600 rpm and 1 A), five samples in a row. By the data sheet that takes up to about 2 ml; smaller doses count together, so then one of the next stops. What the steps did since the flag was set is not counted as dosed. A forced move of the [engineering menu](#engineering-menu-m6) runs without a motor. A blocked tube or a motor that is stuck is not noticed. |
| Clock | The DS3231 stores UTC. Start: time from the RTC. NTP sets the RTC, phase-exact to the start of the second and only from 0.5 s deviation or while its oscillator-stop flag is set (the write clears the flag; while it is set, a start does not trust the RTC time). In between, the firmware measures the deviation at the second edge on every NTP sync; after at least one day this gives the drift in ppm, which corrects the aging offset (about 0.1 ppm per step). Without a time server there is no reference: then the aging offset is set by hand in engineering; with a time server the firmware rejects a manual value (409 `ntp_active`). If the clock module had lost the time at start (oscillator stopped although the firmware had set the clock before), `rtc_lost` in `/api/v1/system/time` reports it: check the backup battery. If the first NTP sync then finds the RTC time less than 0.5 s off, the RTC kept running and only its flag was set: `rtc_lost` is cleared again. While the device runs, it asks the module every minute: after three failures in a row `rtc_ok` turns false and the alarm `rtc_fault` starts, the first good answer ends it. All this is in the core (`lgal/rtc.h`, `lgal/rtc_trim.h`), its state in NVS (`lgal`/`rtctrim`); the state of firmware up to 0.1.6 (`hw`/`rtctrim`) is taken over at the first start (`doser/rtc_trim_adopt.h`) and stays for a rollback. Without NTP hourly sync from the RTC. POSIX time zone (`CET-1CEST,M3.5.0,M10.5.0/3`) and NTP server (default `pool.ntp.org`, empty = off) configurable via `/api/v1/system/time`, stored in NVS. |
| EEPROM | AT24C32 at 0x57 (address pins A0–A2 open) with page writes + ACK polling. Holds the run state and the schedule progress of each pump (see below). An access makes several tries, and every write is read back. While the chip does not work, the device warns (`eeprom_fault`, LED yellow) and tests it again every minute. At boot the log lists every I²C address that answers. |
| 24 V sense | Board v1.1 only (`provision.py --board-rev 1.1`; on v1.0 GPIO 6 floats and is never touched): GPIO 6 (ADC1, 12 dB, calibrated, mean of 16 samples) × 11. See [24 V supply](#24-v-supply-board-v11). |

### 24 V supply (board v1.1)

The ESP is powered from 24 V through the R-78E5.0, the board 3.3 V rail (drivers, W5500, clock
module) through the R-78E3.3. On USB power alone the rail is only back-fed through the I/O pins:
the modules then misbehave and the I²C bus times out. With the sense input the firmware checks
the supply before it touches them (`lgal/supply.h` of the core; thresholds and the board revision
from which on it measures in the board header `doser/boards/d5v1.h`):

| Supply | State | Behaviour |
|---|---|---|
| below 12 V | `missing` | at start: TMC2209, W5500 and DS3231/EEPROM are not initialised, EN is released (input) so it does not back-feed the rail; Wi-Fi, web UI and OTA run, the setup Wi-Fi opens for 30 min (also with a finished setup), the run state lives in NVS. Critical alarm `supply_missing`, every dose start → 409 `supply_missing`, scheduled doses are skipped with that reason. While running: pumps stop at once (lock), EN released, the job ends with `supply_missing`. |
| 12–20 V | `low` | normal start, warning `supply_low`; running doses finish, new ones → 409 `supply_low` (scheduled: skipped) |
| from 20 V | `ok` | normal operation |

Hysteresis 0.5 V on both thresholds; at runtime a change needs 3 readings in a row (every
0.5 s). When the supply comes back after it was missing (at start or later), the device restarts
on its own (not during an update), so the peripherals start cleanly. Without the board revision
(`board_rev` missing = v1.0) none of this runs and the device behaves as before.

The web UI shows the supply in the maintenance card ("Supply 24.1 V") and a banner while it is
missing or low; `/api/v1/system/info` has it as `supply`, MQTT as `supply_v` in `<base>/state`
with a diagnostic sensor "Supply voltage" in Home Assistant (board v1.1 only).

Defaults per pump (changeable in the engineering menu, stored in NVS): 600 mA run current,
0 mA holding current, 16 microsteps, 200 full steps/rev (step angle 1.8°), ramp 600 rpm per s,
start 20 rpm, max. 600 rpm.

Area D of the [engineering menu](#engineering-menu-m6) shows driver status, raw registers,
StallGuard and EEPROM self-test and moves single pumps by X steps. "Clock even without driver
answer" produces STEP pulses even without a responding TMC2209 (test with oscilloscope/logic
analyser).

## Dosing (M2)

| Topic | Implementation |
|---|---|
| Amount → steps | Calibration in µl per motor revolution (independent of the microsteps). Without calibration the nominal value 0.27 ml/rev (≈ 81 ml/min at 300 rpm; measured with water on board v1.0: 0.256 ml/rev, the nominal value lies a little above it so that an uncalibrated pump rather doses too little). |
| Sequence | Compensate retract → main run → anti-drip retract. The executed retract is stored safe against power loss. The retract is **off by default** per pump and can be set to "default" (global value) or an own value; when switched off, an open retract is still compensated on the next dose. |
| Booking | At start the full amount is booked to daily limit, container and total counter and saved; an abort credits the amount not delivered. The content shown never goes below 0 ml (forgotten refill); the dose still runs, and what it takes below 0 ml counts as dosed since empty (`container.since_empty_ml`, `since_empty_doses`, which stops at 255; in the run state the content goes negative, up to 100 l) until the container is refilled or set. With `on_empty=pause` no dose starts at 0 ml (`container_empty`); a scheduled one is skipped with this reason and its amount counts as since empty too. Priming and calibration still run. Power cut or crash during the run → the amount stays booked (safe side, nobody knows how much came out): the running dose is saved with the state, so the next start gives it an entry in the history (result `interrupted`, the amount booked, its end estimated from the start and the run time) and lets its lock time count; a requested restart stops the run first (`POST /api/v1/system/reboot`). The dosed amounts shown and sent (`daily.used_ml` and `total_ml` of `GET /api/v1/pumps`, `used_today_ml` of the live state, `total_ml` over MQTT) leave a running dose out and count it at its end, with what it delivered: they never drop when a dose is stopped (Home Assistant `total_increasing` would read a drop as a new meter). The daily limit counts the running dose in full. |
| Daily limit | hard per pump; window calendar day or rolling 24 h (engineering). Booked in hour buckets over 26 h that start at the full hours of local time, so that the calendar day starts at midnight also with a time zone offset of hh:30 or hh:45. Rolling 24 h counts the hours started within the last 24 h: a dose drops out 23 to 24 h later, so that a plan whose daily amount equals the limit runs every day. Exception: on the day the clocks go forward, a dose comes 23 h after the one at the same time the day before; at the limit it is skipped. Without a valid time, pumps with a limit are locked. |
| Calibration | Run with a target amount (default 10 ml), then enter the measured amount. Plausible: 0.25 to 4 times the nominal value; the settings and a backup take no other value, and the device drops another stored one at the start (the pump is then uncalibrated). The measured amount is only taken over while the pump stands still, a dose running at that moment comes first. The collected amount is subtracted from the container, down to 0 ml (it goes into the measuring cup, not the aquarium, so it never counts as since empty). Reminder per pump (`remind_months`, 0 = off, up to 24, default 3): if the last calibration is older, the pump reports `calibration.due` (only with a valid time). |
| Priming | runs as long as the button is held (heartbeat every 150 ms, stop after 500 ms without heartbeat or at once when the WebSocket connection drops, max. 60 s). Does not count for the container or the limit, but for the pump tube runtime. |
| Draining | like priming, but backwards: the liquid goes back into the container (the tube end at the aquarium must be out of the water, otherwise it draws aquarium water). No retraction before or after it. Does not count for the container (the amount is uncertain, part of it is air) or the limit, but for the pump tube runtime. |
| Locks | mode `disabled` (switching to it also stops what the pump does right now, softly like `/api/v1/pumps/stop`), OTA update, driver fault. |
| Last run | Result, amounts and time of the last finished job of each pump (dose, priming, draining, calibration run), on the pump page and in Home Assistant. The device keeps it in RAM and at the start takes it from the [history](#history-m6) again (the newest such entry of each pump), so it survives a restart and an update. A run without an entry (filling, emptying or a calibration run stopped by a power cut, or any run without a valid time) does not count: the one before it is shown. Without any entry (history deleted, or the run older than the retention) the last run stays unknown until the pump runs. |
| Last dose | End of the last dose of each pump that delivered something, whatever started it (plan, boost, by hand, API, MQTT). Priming, draining and calibration runs do not count, nor a dose that ended with 0 ml (e.g. a driver fault right at the start). In Home Assistant "Last dose", in the API `last_run` of the schedule status. Like the last run it is kept in RAM and at the start taken from the history again (the newest such dose of the pump), with the same limits. |
| Storage | Settings in NVS (`dose`). A change that cannot be saved (500 `storage_error`) does not take effect either, so what runs is always what the next start finds; the same goes for the schedules. Run state per pump in the EEPROM as A/B records (sequence number + CRC32, from 0x000), with a copy in NVS (`s0`–`s4`): right after a change, but at most every 10 min and not while a pump runs, and before an update or a requested restart. If the EEPROM does not answer at a start, the device goes on with this copy (after a power cut the bookings of the last 10 min or so may be missing in it) and keeps the run state in NVS until it answers again. What was saved last always wins. |

Engineering defaults (global; retract additionally per pump): retract "default"
¼ rev (≈ 0.07 ml), calibration target 10 ml, tiers 100/200/300 rpm (≈ 27/54/81 ml/min),
priming max. 60 s / heartbeat 500 ms, smallest dose 0.02 ml, tube life 1000 h, daily limit per
calendar day. Changes need the engineering unlock (see [Access](#access)).

The web UI operates this per pump; the engineering parameters are in the
[engineering menu](#engineering-menu-m6).

## Schedule (M3)

| Topic | Implementation |
|---|---|
| Plan | exactly one per pump: "spread" ("X ml in N doses between A and B", laid evenly onto the grid, rounding remainder on the first doses, at most 96 doses per day) or "single times" (up to 24 times, each with its own amount). Days and power-cut behaviour apply to the whole plan; whether it runs is decided by the pump's mode. |
| Days | daily, weekdays or "every N days" (1–30) from a start date. |
| Grid | Times on the schedule grid (default 5 min, engineering). Local time of the device time zone. |
| Daylight saving | Time zone as POSIX rule. A time in the spring gap is moved later; a double hour in autumn is dosed once (at its first occurrence). |
| Time zone changed | The plan goes on in the new local time. Further west the clock shows hours again that it has already shown that day: a dose that had its turn in them, given or skipped, does not come a second time. The run state keeps the local time of the last one for that, also over a restart and a changed plan, until the plan is deleted. Further east the clock leaves hours out: the doses in them do not run, unless the plan still catches them up. |
| Check on save | all pumps together: the runtime of each dose (amount, calibration, speed, ramp, retract + 2 s) must not reach the next dose of the same pump; lock times between pumps also across midnight and for interval days, counted from the full minute in which a dose ends (a dose of a few seconds at 08:00 and one at 08:30 fit a lock time of 30 min, a longer dose counts from its end); daily limit. Violations → 409 with a list of the colliding doses, nothing is saved. |
| Runtime protection | Every dose (also manual and boost) checks the lock times against the actual end of the last dose of the other pump, from the full minute of that end. A scheduled dose waits until the lock time is over, however long it takes; a rule that is changed or deleted meanwhile counts for it at once. It also waits for the end of a dose of its own pump. If anything else holds it up (an update, a restore, filling or calibrating the pump), it waits at most `max_delay_min` (default 30 min) and is skipped then, and for a driver that does not answer at most 30 s. If a schedule is saved or a backup restored meanwhile, the dose goes on waiting when the new plan has it at the same time of that day too, with the amount the new plan gives; otherwise it does not run, and the history names it with the reason `plan_changed` (not counted as skipped). Priming and calibration go into a glass or the measuring cup: they neither wait for a lock time nor start one, and the other pump may dose while they run. |
| Manual dose in a lock time | Rule `reject` (default): 409 with the time from which it is possible. Rule `queue`: queued (one per pump), starts after the lock time ends and waits by the same rules as a scheduled dose; if it cannot start then either, the history gets a `skip` with the reason and with who wanted it as `source`; a scheduled dose of the pump that comes due meanwhile waits behind it. Rule `ask`: the web UI asks per dose – cancel, wait (queued as with `queue`) or dose anyway; a dose over a lock time names that pump in the history (`lock_overridden`, CSV column `value`). Home Assistant, MQTT and API calls without `lock=` are rejected as with `reject`. |
| Power cut | Up to 2 min late a dose counts as on time. After that it is skipped (default) or caught up within a configurable window. The same goes for further doses of a pump that come due while one of its doses waits. Skipped doses are counted per day and shown with a reason; after long outages everything older is skipped in one step. |
| Dose alarm | Red when a dose failed for a technical reason (driver fault, no 24 V or too little, no valid time …) or the driver of the pump has not answered for 30 s. Yellow when a dose was missed: the device was off, the dose waited too long or its amount is not possible; also when a power cut ended it. Each pump keeps one reason with its run state: red goes before yellow, among equals the newest counts. It stays until a dose of the pump succeeds, whatever started it, or until no schedule runs any more that could (other mode, schedule deleted). A pump without a running schedule only has the alarm of its driver, as long as it does not answer. The daily limit and an empty container have alarms of their own; a dose that was stopped by hand is none. |
| Clock set back | By up to a day (e.g. NTP corrects a clock module that ran ahead): doses already given are not repeated. By more than a day, while running or found at start: the schedule starts again from now, and a dose waiting to start is dropped. For the lock times and the daily limit a dose given while the clock ran ahead counts as given now. |
| Boost | Extra amount over 1–30 days from the start (days × 24 h) or over the next 1–100 scheduled doses, spread evenly over the scheduled doses in this period: each dose gets rest ÷ doses still due. The scheduled doses go first: with a daily limit a dose takes only as much of the boost as the limit leaves beside it and the doses planned after it (until midnight, with `rolling_24h` those of the next 24 h), so a boost never costs a scheduled dose; one dose with its share is at most 1 l. What a dose does not get, the share of a skipped one, and what a fault (driver, 24 V supply) keeps from being pumped, goes to the following ones; a rest after the last dose of the period is dropped, and the event `finished` in the history names what was dosed. The share is taken when the dose starts: stopping it by hand or a power cut does not bring it back, and with the last dose of the period it counts as dosed. A changed schedule counts the doses again. Ends by itself. The preview before the start counts the doses of a period the same way. |
| Range | Container rest divided by the plan's average per day over one period of its days (a week for daily and weekdays, N days for "every N days"), so it does not change from day to day. The rest of a running boost comes off the container first; if the container runs dry before the boost ends, it lasts rest ÷ (plan per day + boost rest per remaining boost day). |
| Without a valid time | Nothing is scheduled; manual doses stay possible (except for pumps with a daily limit). |
| Storage | Plans, lock times, parameters in NVS (`sched`). Progress per pump (last processed dose, boost, counters) in the EEPROM as A/B records from 0x640, with a copy in NVS (`r0`–`r4`) like the run state [above](#dosing-m2). A start with this copy only does not catch up the doses due before it, they may have run. Written only when a dose was processed. The reason and time of the last skipped dose stay in RAM; at the start they come from the [history](#history-m6) again (the newest skip of the pump on the day its counter belongs to). |

Schedule as JSON (`PUT /api/v1/pumps/schedule?pump=1`; unknown fields are ignored, so a GET
result can be edited and sent back):

```json
{"kind": "spread", "start": "08:00", "end": "20:00", "count": 12, "ml": 24,
 "days": {"mode": "daily"}, "power_loss": "skip_missed", "catch_up_min": 60}

{"kind": "times", "times": [{"time": "09:00", "ml": 5}, {"time": "21:30", "ml": 2.5}],
 "days": {"mode": "interval", "every": 2, "anchor": "2026-11-06"}}

{"kind": "none"}
```

Lock times (`PUT /api/v1/schedule/locks`):

```json
{"manual": "reject", "rules": [{"pumps": [1, 2], "gap_min": 5}]}
```

`"end"` is only needed for more than one dose; single times are sorted on save. Errors name the
place (`"entry": 2, "field": "ml"` for the second time in sorted order) or, with 409 `conflict`,
the colliding doses (`"conflicts": [{"code": "collision_lock", "first": {…}, "second": {…}, "gap_min": 5}]`).
As every save checks all schedules together, the reason may lie in the schedule of another pump:
`"pump"` names it, `"grid_min"` the grid the times were checked against.
Points in time come as UTC seconds plus the local time of the device (`"at"` + `"local"`),
because the browser may be in another time zone.

The web UI edits schedules, lock times and boost (pump detail, settings), the scheduler
parameters the [engineering menu](#engineering-menu-m6).

## History (M6)

The device records events as 24-byte entries on the LittleFS partition `storage` (one file per
UTC day under `/storage/hist`, checksum per entry). Days older than the retention (engineering
menu, 30–90 days, 90 by default, part of the backup) are deleted hourly, after shortening within
a minute, and so are days after tomorrow, written while the clock was ahead. Writing goes through a queue in its own task – dosing and schedule never wait for the
flash. Without a valid time nothing is recorded. At around 240 doses a day that is about 6 KB
per day, 90 days ≈ 520 KB (storage 1.75 MB on N8R8, 5.75 MB on N16R8). The day files may take
three quarters of the partition at most; when a new entry would exceed that, or the flash is full,
the oldest days are deleted first – never the day of the new entry. A factory reset deletes
the history too; the engineering menu deletes it on its own and starts the amounts of today
(and with them the daily limit) and the count of skipped doses of today again.

| `kind` | Content |
|---|---|
| `dose`, `prime`, `drain`, `calib_run` | target and actual amount, result (`success`, `aborted`, `interrupted` – a dose that a power cut or a crash ended, counted in full, `fault`, `locked`, `supply_missing`, `heartbeat_lost`, `max_duration`), trigger (`schedule`, `manual`, `api`, `boost`, `mqtt`); a dose that (in part) came from a container empty by calculation has `from_empty`; with the result `fault`, `fault` is its cause (`motor_open`, `driver_lost`, `driver_reset`, `driver_error`, `short_circuit`, `overtemperature`, `driver_unavailable`; missing in entries of firmware before 0.1.8) |
| `skip` | skipped dose of the schedule (`source` `schedule`), or a dose by hand that waited for a lock time and was dropped (its `source`, not counted as skipped), with reason (`missed` – the device was off, `collision_lock`, `pump_busy` or `locked` – due while another dose of the pump waited for that, `daily_limit`, `delay_timeout`, `supply_missing`, `supply_low`, `container_empty` – paused at an empty container, `plan_changed` – it waited and the schedule saved then does without it, …); after a power cut or a wait one entry with `count` |
| `container` | container set or refilled (`remaining_ml`, `capacity_ml`; `since_empty_ml` when an amount had been dosed or skipped since it was empty) |
| `calibration` | applied calibration (`ul_per_rev`, `measured_ml`, `target_ml`) |
| `tube` | tube counter set (`hours`) |
| `alarm` | start of an alarm: `container_low`, `container_empty` (at 0 ml together with `container_low`, both end on refill), `tube_worn`, `driver_unavailable` (the driver of a pump does not answer), `rtc_fault` (the clock module does not answer or has no valid time), `eeprom_fault`, `supply_missing`, `supply_low` (pump 0 = device); driver faults, the daily limit and doses that failed or were missed are already in as result or skipped dose |
| `alarm_end` | end of an alarm, same codes |
| `boost` | `started` (`total_ml`, `days` or `doses`), `cancelled` (by hand, `done_ml` so far), `finished` (by itself: all doses given or period over, `done_ml`) |
| `mode` | mode changed (`mode`: `auto`, `manual_only`, `disabled`) |
| `schedule` | schedule changed (`set` with `daily_ml` and `doses` per day) or deleted (`cleared`); the same plan saved again is neither written to the flash nor recorded |
| `settings` | other pump settings changed; `changed` names the groups (`name`, `speed`, `retract`, `daily_limit`, `container`, `thresholds`, `calibration`, `reminder`, `direction`, `on_empty`), with a changed direction also `direction` (`cw`/`ccw`, the new one) |
| `locks` | lock rules changed (pump 0, `rules`) |
| `system` | device (pump 0): `boot` (`reason`: `power_on`, `restart`, `crash`, `watchdog`, `brownout`, …), `updated` (`version`, `from`), `restored` (backup), `time_set`, `cleared` (history deleted – the first entry after it), `settings` (`area`: `language`, `time` – time zone or time server, `led`, `name`), `network`, `mqtt`, `channels` (`pumps`), `engineering`, `password`, `key_added`, `key_removed`, `emergency` (started without the network, see [hardware](#hardware-m1)) |

`source` says who it was: `manual` = web UI (signed-in browser), `api` = API key, `mqtt` = Home
Assistant/MQTT, `schedule` = schedule (also the end of a boost), `boost` = dose with boost share;
without `source` the device noticed it itself (alarms, start). A dose triggered by hand in the
web UI is therefore `manual`. What a backup changes on restore is only in the history as
`system`/`restored`. Start and firmware change are added as soon as the time is valid (RTC at
once, otherwise after the first time sync), with the time of the start.

The CSV has the columns `utc,local,kind,pump,source,code,target_ml,done_ml,value`; `done_ml` of
a container entry is the amount since empty; `value` is the pump whose lock time was passed over
and `from_empty` (dose), the cause of a fault (all runs), the content (container), µl per revolution (calibration), hours (tube), the count (skipped),
days or negative number of doses (boost), the mode (mode), doses per day (schedule), the number
of rules (lock rules), the changed groups joined with `+`, the direction as `direction(ccw)`
(settings), reset reason, version or the area of the settings (system). Entries written before
the groups and areas were recorded have none.

## MQTT / Home Assistant (M6)

Off by default. Enter a broker in the settings (pro); the device connects, registers a last
will and reconnects every 10 s after errors. Encryption:

| Setting | Use |
|---|---|
| none | port 1883, only in your own network |
| TLS, public certificate | port 8883, server certificate checked against the list of public certificate authorities included in the firmware (e.g. cloud brokers) |
| TLS, own CA certificate | port 8883, against an uploaded CA certificate (PEM, e.g. from your own Mosquitto with a self-signed certificate) |

Topics below the base topic (default: `lg-aquatic-life/<device-type>/<factory-hostname>`, e.g.
`lg-aquatic-life/doser/lgal-doser-e4f5`), states `retained`, events not. If the device gets a
name, the topic stays for now; "Move topics to the device name" (MQTT card, visible while the
topic differs from the name) sets it to `lg-aquatic-life/<device-type>/<hostname>`. After every
change of the base topic the device deletes the stored (`retained`) messages under the old one at
the broker. Client ID and Home Assistant IDs depend on the MAC and never change:

| Topic | Content |
|---|---|
| `<base>/status` | `online` / `offline` (last will) |
| `<base>/state` | `{"critical","warning","conditions":["pump1_container_low","pump1_container_empty","rtc_fault","supply_missing",…]}` (an empty container sets both `container_low` and `container_empty`, and `critical`; a [dose alarm](#schedule-m3) is one of `pump<n>_driver_unavailable` and `pump<n>_dose_failed`, both `critical`, and `pump<n>_dose_missed`), on board v1.1 also `"supply_v"` (24 V supply in V, sent again from a change of 0.2 V) |
| `<base>/pump/<n>/state` | `{"activity","total_ml","planned_ml","remaining_ml","since_empty_ml","days","next","schedule","amount_ml","tube_h","last"}` – on change, otherwise every 5 min; `total_ml` counts a dose at its end, with what it delivered |
| `<base>/event` | every history event on its own (QoS 1), fields as `GET /api/v1/history` plus `"replay"`; see below |
| `<base>/pump/<n>/dose/set` | `PRESS` = configured amount, or amount in ml (`2.5`) – only with control |
| `<base>/pump/<n>/amount/set` | amount for `PRESS` in ml (1 ml until it is set, kept over a restart) – only with control |
| `<base>/pump/<n>/schedule/set` | `ON` / `OFF` – mode automatic / manual only (a pump switched off stays off) – only with control |
| `<base>/pump/<n>/stop/set` | anything – stop the pump, as its stop button (also discards a dose waiting for a lock time) – only with control |
| `<base>/update` | `{"installed_version","latest_version","release_url"?,"in_progress","update_percentage"}` for the update entity; `latest_version` = installed as long as no newer one is known |
| `<base>/update/set` | `install` – install a newer version of the [update source](#ota-update) (never a free URL) – only with control |
| `<base>/ota/state` | progress as `GET /api/v1/ota/status` (at start, every 5 s, at the end) |

Commands (`…/set`) count only when they arrive while the device is connected. A stored
(`retained`) command comes again after every connect and would repeat a dose, a stop or an update
each time; the device ignores it and logs a warning (delete it at the broker, e.g.
`mosquitto_pub -r -n -t <topic>`). Home Assistant sends its commands without retain.

**Home Assistant discovery** (on by default): a device "LGAL Doser XXXX" by device discovery
(`homeassistant/device/lgal_doser_xxxx/config`) with per pump status, total dosed
(`total_increasing`, Home Assistant builds the daily values), planned today, stock, amount since
the container was empty, range in days, next dose and tube operating hours (diagnostic); plus alarm and warning of the device, on board v1.1 the
supply voltage (diagnostic) and – with an update source – the update
entity "Firmware" (installed and newer version, link to the release, progress). Names follow the
device language and the pump names. With **control**, a schedule switch, dose amount, "Dose" and
"Stop" per pump and "Install" on the update entity are added (the latter also locked while a
pump runs); without control the device removes these entities again and ignores commands. When
Home Assistant restarts (`homeassistant/status` = `online`), the device sends discovery and
states again. Doses over MQTT run like manual doses (daily limit, lock times, container)
and appear with source `mqtt` in the history. Planned today and the amount since empty are plain
measurements in mL without device class: Home Assistant allows `volume` only for totals, and the
amount since empty drops when an aborted dose is credited.

**Events** (`<base>/event`, function descriptions 1 and 9): all entries of the
[history](#history-m6) – doses, skipped doses, priming, calibration, container, tube, boost,
mode, schedule, settings, alarms and device events – go out in the order of the history, e.g.
`{"utc":1794330000,"local":"2026-11-10 18:20:00","kind":"dose","pump":2,"source":"schedule","code":"success","target_ml":1.5,"done_ml":1.5,"replay":false}`.
The device remembers how far it has sent (NVS, written at most once per minute). After an outage
of network or broker or a restart, the events buffered in the history (up to the retention)
follow with `"replay":true`, about 80 per second; the schedule keeps running unaffected. Delivery
at least once: after a restart the events of the last minute can come twice (`utc`, `pump`,
`kind` identify them), and when the clock is set back, those of the time it ran ahead. On the very
first start the stream begins at the current time.

## Backup (M6)

**Schedule per pump** (everyone): export and import as a JSON file in the pump detail, also onto
another pump (`{"format":"lgal-doser-schedule","version":1,…,"schedule":{…}}`).

**Whole device** (engineering only, area F of the engineering menu): one file with device name
and own host name, language, time zone, time server, LED night mode, network, all pump settings
incl. calibration, schedules, lock times, service values, hardware parameters (currents,
microsteps, fitting – which applies after a restart), the history retention and
the MQTT settings including the CA certificate. Container content, counters and history are not
part of it. Selectable on export:

| Variant | Content |
|---|---|
| without passwords | no Wi-Fi and MQTT password, no credentials; on restore the stored Wi-Fi password stays if the network (SSID) is the same, and the MQTT password for the same broker and user |
| with passwords | additionally Wi-Fi and MQTT password (clear text) plus admin password and API keys with their access (only as PBKDF2 or SHA-256 hash, as stored in the device) |

On restore the page shows device, firmware and date of the backup and lets you choose the parts;
network and credentials are deselected beforehand. The firmware checks the whole document
(format, version, every value like the individual endpoints) before applying anything, and
rejects it while a pump runs. It checks the state after the restore as well, as on every save of
a schedule: time grid, run times (speed, calibration, drivers), schedules, lock times and daily
limits together, for parts that are not chosen with the current values. If they do not fit,
nothing is changed and the answer is a 409 with the reason (`pump`, `entry`, `conflicts`,
`grid_min` as in [Schedule](#schedule-m3)); speeds that the microsteps of the backup do not
allow are refused as in the engineering menu (`speed_too_high`). A dose that comes due during a
restore starts right after it, and one that waits already goes on waiting, if the restored
schedule has it as well. Credentials sign everyone out; a new network applies 2 s after the
response. The engineering key (manufacturer) is never part of the backup.

## Engineering menu (M6)

Hidden expert menu for the manufacturer (`#/engineering`, function description 11): reachable
through the engineering dialog (click the firmware version in the footer 7×); every request
needs the engineering unlock. The page polls live values only while someone uses mouse or
keyboard – so the device locks 15 min after the last real input.

| Area | Content |
|---|---|
| A · Mechanics | Dosing physics for all pumps: retract "default", calibration target, three speed tiers (rpm with ml/min and steps/s). Drivers per pump: run and holding current, microsteps, full steps/rev, acceleration, start speed, direction; optionally for all fitted pumps. Fitting: which pumps are built in (at least one; on delivery and after a factory reset the factory population from `provision.py --pumps`, otherwise all pumps of the board); a pump not fitted is never addressed (no driver polling, no schedule, no alarm, dosing → 409 `pump_not_fitted`) and is hidden in the web UI and in Home Assistant; its settings are kept. Applies after a restart (saving restarts the device). |
| B · Limits | Filling and emptying the tube: max. duration and dead-man timeout; smallest single dose, daily limit window, schedule grid, max. delay of a scheduled dose. |
| C · Maintenance | Pump tube life, set/reset operating hours per pump. DS3231 temperature, aging offset: with a time server automatic trimming (measuring since, deviation now, last correction), without a time server input by hand, hint for a flat backup battery. History: recorded days and size, lost events, retention (30–90 days). |
| D · Diagnostics | Raw stepper test (steps forward/back, at most 300 revolutions, frequency, stop/immediate stop, live position and StallGuard; bypassing container, schedule and history). Driver diagnostics: status flags (short circuit, over-temperature, open coil, standstill, StealthChop, current scale) and TMC2209 raw registers. System telemetry incl. UART statistics, stack reserve per task and EEPROM self-test. Danger zone: delete history, reset network (the factory reset is on the maintenance page). |
| E · Firmware update | Update source (address of the release manifest, empty = none; saving checks at once) with module variant, allow unencrypted http (with warning); update from a URL with progress. |
| F · Backup | Back up and restore the whole device (see [Backup](#backup-m6)). |

The factory reset (maintenance page or button 10 s) stops all pumps, erases the EEPROM (run
state of dosing and schedule: counters, container, pump tube hours), NVS, the data partition and
the last crash report, and restarts in setup mode.

## Button and LED

| Button (GPIO0) | Action on release | LED while holding |
|---|---|---|
| ≥ 3 s | setup Wi-Fi for 30 min (also to reset the admin password); without a web server (emergency mode) a restart with the network instead | white |
| ≥ 10 s | factory reset (stop pumps, erase EEPROM, NVS, data partition and crash report) | red |

Pressed at power-on = ESP download mode (hardware). A button held down permanently triggers
nothing as long as it has not been released once.

LED states, highest priority first:

| Colour | Meaning |
|---|---|
| red, fast blinking | alarm: container empty (tracked, 0 ml left), a scheduled dose skipped today because of the daily limit, last run with driver fault, a dose that failed or a driver that does not answer ([dose alarm](#schedule-m3)), clock module not answering, no 24 V supply (board v1.1), emergency mode (three crashes in a row, the device doses without the network) |
| white, fast blinking | firmware update running |
| magenta pulsing | calibration, priming or draining |
| blue pulsing | pump running |
| white, slowly pulsing | setup Wi-Fi on |
| yellow, slow blinking | warning: container almost empty (lasts fewer days than the alarm threshold, default 4), a dose that was missed, pump tube life reached, no network or no web server (the pumps go on dosing), no valid time, EEPROM not answering, 24 V supply below 20 V (board v1.1) |
| green | ready, connected via LAN or Wi-Fi |
| white fading in | start |

The LED uses only pure colours, so that every state stays clear also when the LED channels
differ: the colour says what it is about (red fault, yellow warning, green ready, blue pump
running, magenta work on a pump, white the device itself), the pattern how urgent it is. A pulse
starts bright and a blink starts on when the state appears, so a dose of 2 s shows as well. The
green chip of the light is far brighter than the red one (series resistors red 1 kΩ, green/blue
470 Ω), so yellow and white are mixed with less green: yellow with 15 % green duty, white with
30 % green and blue duty (set by eye on board d5v1, `led.cpp`).

Pumps switched off (mode "off") trigger neither alarm nor warning. The rule is in
`doser/alarms.h` (host-tested); `main.cpp` evaluates it every 2 s.

**Night mode** (settings → status LED or `PUT /api/v1/system/led`): dims the ready light
(green) in a time window of the local time, e.g. 22:00–07:00, or switches it off.
Alarms, warnings and running operations stay fully visible; without a valid time the light stays
bright. Off by default.

## Milestones

- [x] **M0** Skeleton: partitions, Ethernet, setup Wi-Fi, mDNS, OTA + rollback, maintenance page, LED, button
- [x] **M1** Hardware layer: TMC2209 UART, step clocks (RMT + MCPWM/PCNT), RTC, raw stepper test
- [x] **M2** Dosing engine: retract, calibration, priming, container, daily limit, tube runtime; languages (en/de)
- [x] **M3** Schedule, daylight saving, collision protection, boost, behaviour after a power cut (with host tests)
- [x] **M4** Wi-Fi client, captive portal, initial setup, auth, REST, WebSocket
- [x] **M5** Web UI (SPA, embedded in the firmware image)
- [x] **M6** MQTT + Home Assistant discovery, history, backup, engineering mode

All milestones are implemented and tested with host tests, fuzzers, the device mock and on boards
v1.0 and v1.1.

## License

- **Firmware and other software:** GNU General Public License version 3 or later
  (GPL-3.0-or-later), full text in [LICENSE](../LICENSE). Copyright © 2026 Lars Greiss / LG
  Aquatic Life. Additional permission under GPLv3 section 7: the firmware may be conveyed
  together with the Espressif libraries published only as binaries (Wi-Fi, PHY, coexistence,
  ROM) – otherwise a GPL image with ESP-IDF Wi-Fi would strictly speaking not be distributable.
  The wording is at the start of [THIRD-PARTY-NOTICES.txt](../THIRD-PARTY-NOTICES.txt).
- **Hardware** (enclosure/STL/STEP/3MF, schematic, PCB layout, Gerber, bill of materials):
  Creative Commons BY-NC-SA 4.0, see [LICENSE-hardware.md](../LICENSE-hardware.md).
  Non-commercial use and sharing under the same terms with attribution; commercial use only with
  written permission.
- **Third-party software:** ESP-IDF, Espressif components (mdns, mqtt, w5500), Mbed TLS and htm
  under Apache 2.0; FreeRTOS, Preact, esp_littlefs, HTTP parser under MIT; lwIP, littlefs,
  wpa_supplicant, TLSF, Picolibc under BSD. All are compatible with the GPLv3. List and full texts
  are in [THIRD-PARTY-NOTICES.txt](../THIRD-PARTY-NOTICES.txt); `tools/third_party_notices.py`
  regenerates the file from the license files of ESP-IDF and the components (run it after every
  ESP-IDF or component update and commit the result).
- **On the device:** the firmware contains both texts; the maintenance page links them
  (`/ui/licenses/gpl-3.0.txt`, `/ui/licenses/third-party.txt`). So the notices also come along
  when only the .bin file is passed on, as MIT, BSD and Apache require.
