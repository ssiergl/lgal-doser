<!-- SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life -->
<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# Changelog

All notable changes to the LGAL Doser firmware. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/), versions follow
[Semantic Versioning](https://semver.org/). The current version is in `version.txt`.

## 1.0.0 – 2027-01-02

**Before an update from 0.1.7 or earlier:** bring the Home Assistant integration LG Aquatic Life to 0.7.3 or
later first. The notes on [0.1.8](https://github.com/ssiergl/lgal-doser/releases/tag/v0.1.8) say why.

Version 1.0.0 stands for the state the firmware has reached in daily use: the long-term tests on the device
ran without a fault. Apart from the two corrections below it is the firmware of 0.1.10. Settings, schedules
and the connection to Home Assistant stay as they are.

### Fixed

- Web UI: in the engineering area the values of the system telemetry stay inside their card. They ran out of
  it on the right once the counters had grown, in German after about a day, in the languages with longer words
  right after the start, and with a narrow window in nearly every language.
- Firmware: the system tasks `ipc0` and `ipc1` get 256 bytes more stack each. The telemetry showed them in
  orange all the time, although nothing was wrong with them.

## 0.1.10 – 2027-01-01

**Before an update from 0.1.7 or earlier:** bring the Home Assistant integration LG Aquatic Life to 0.7.3 or
later first. The notes on [0.1.8](https://github.com/ssiergl/lgal-doser/releases/tag/v0.1.8) say why.

### Changed

- Firmware: the parts that the doser shares with the other LG Aquatic Life devices come from
  [LGAL Core 3.5.0](https://github.com/ssiergl/lgal-core/blob/v3.5.0/CHANGELOG.md) now.
- API: `GET /api/v1/system/led` also tells the name that the state of the LED has while a pump runs
  (`active_name`).

### Fixed

- Web UI: the green and red messages in the cards have enough contrast in the light theme, too (WCAG AA,
  4.5:1).
- Setup: a language that is picked while the page still loads counts. On a slow connection the wizard went
  back to the first step, and the language had to be picked again.

## 0.1.9 – 2026-12-30

**Before an update from 0.1.7 or earlier:** bring the Home Assistant integration LG Aquatic Life to 0.7.3 or
later first. The notes on [0.1.8](https://github.com/ssiergl/lgal-doser/releases/tag/v0.1.8) say why.

### Changed

- Firmware: the parts that the doser shares with the other LG Aquatic Life devices come from
  [LGAL Core 3.3.0](https://github.com/ssiergl/lgal-core/blob/v3.3.0/CHANGELOG.md) now.

### Fixed

- Maintenance page (`/recovery`): the field for the firmware file has a name, so a screen reader says what
  it is for.

## 0.1.8 – 2026-12-30

**Before the update:** bring the Home Assistant integration LG Aquatic Life to 0.7.3 or later. With an
older one Home Assistant can lose the device for half a minute again and again, as long as the router
still names the IPv6 address the device had with 0.1.7.

### Added

- Motor not connected: with a loose motor plug or a broken wire a pump counted its doses as pumped.
  Now the run stops and says so on the pump page, in the history and in the API (`last.fault`), the
  LED blinks red, and what was not pumped is not counted. The driver takes a few revolutions to tell,
  up to about 2 ml; smaller doses count together. A blocked tube is still not noticed.
- Alarm for doses that did not run: until now only the counter of skipped doses told. When a dose fails
  for a technical reason, or the driver of a pump does not answer for 30 seconds, the LED blinks red;
  for a dose that was missed (device off, waited too long, amount too small) it blinks yellow. The pump
  page names the reason, the API (`dose_alarm`) and MQTT have it as well. The alarm stays until a dose
  of the pump runs again.
- Watchdog for the dosing: if motor control, dosing or schedule hang for 10 seconds, the pumps stop,
  and the device restarts and goes on. Until now it would have gone on without dosing. After an update
  the device also checks that they run; if not, it goes back to the previous version by itself.
- Emergency mode: after three crashes in a row, each within 10 minutes after the start, the device starts
  without the network and goes on dosing by its schedules; the LED blinks red. After an hour it tries the
  network again, at once when the button is held for 3 seconds or after a power cut. Until now it would
  have restarted again and again, and the pumps would hardly have dosed. A device that is not set up yet
  always starts with the network.
- Web UI, pro view: a pump that has a schedule but no daily limit says so on its page. A button suggests
  a limit, twice the planned amount of a day; it can be changed before it is saved.
- The clock module is checked every minute while the device runs. When it stops working, e.g. because it
  came loose, the LED blinks red within a few minutes, and the settings of the time, the history and
  MQTT (`rtc_fault`) say so. Until now that showed at the next start, when the time was already gone.
- Web UI: the browser runs only the scripts that come with the firmware (Content Security Policy). Text
  from outside, such as the name of a Wi-Fi network, could not bring one along even if a page showed it
  unescaped. The pages can still be shown in a frame, e.g. in Home Assistant. Links to other sites no
  longer tell them the address of the device.
- An API key has one of three steps of access, chosen when it is created. "Read only" sees all values and
  changes nothing. "Control", the default, also doses, changes schedules and pump settings, restarts the
  device and installs its updates; that is enough for Home Assistant. "Everything" also changes network
  and MQTT, uploads firmware files, reads the crash report and, with the engineering key, opens the
  engineering area. Existing keys keep everything: to limit one, create a new key and delete the old one.
  What a key may not do gets 403 `key_not_allowed`.
- The long-term test (`tools/endurance.py`, with the engineering key) names the tasks of the firmware with
  the least stack left and warns below 300 bytes. A task that runs out of stack restarts the device.

### Changed

- Mode "off" also stops the dose, filling or calibration that runs at that moment, on the pump page, over
  the API and from Home Assistant. Before, the pump went on to its end.
- A due dose waits up to 30 seconds for a driver that does not answer. Before, it was skipped at once.
- Engineering area: the raw stepper test turns a pump at most 300 times per start (a minute at 300 rpm,
  about 80 ml). Before, one wrong number could pump more than 1.5 litres, past the container and the
  daily limit.
- `tools/ota_upload.py` and `tools/ap_password.py` ask for the admin password, the API key or the device
  secret without showing it. On the command line, as the documentation suggested until now, such a value
  stays in the history of the shell; that still works.
- When a new firmware does not become reachable and the device goes back to the previous one, it lets a
  running dose end first (10 minutes at most) and starts no other. A dose that is due in that time runs
  after the restart. Until now the restart came at once and cut the dose off.
- Web UI: the borders of input fields and switches stand out more, in the dark and the light theme. An
  empty field was hard to see until now, above all on a phone in bright light.
- Firmware: the parts that the doser shares with the other LG Aquatic Life devices come from
  [LGAL Core 3.2.0](https://github.com/ssiergl/lgal-core/blob/v3.2.0/CHANGELOG.md) now. What this
  changes for the doser is in this list.

### Fixed

- A boost no longer costs scheduled doses: with a daily limit its extra amounts could use the limit up
  early in the day, and the doses after that were skipped. Now the scheduled doses go first and the
  boost gets what the limit leaves; the pump page says beforehand about how much of it fits.
- When a fault (driver, 24 V supply) cut a dose short, its share of a running boost was lost. Now the
  following doses of the boost make it up. After a stop by hand the share stays away as before.
- A boost started while a dose of the pump waited, e.g. for a lock time, passed this dose by. If it was
  the only one of the period, nothing of the boost was dosed.
- Crash while a pump runs: the pumps stop at once now. The device writes its crash report before it
  restarts, and until then the pump went on turning.
- Direction of rotation: the device now checks that the driver of a pump took a change of direction
  before the pump starts. If that message got lost, e.g. through interference, the pump would have
  turned the wrong way and drawn water back out of the aquarium, counted as dosed.
- Schedule: a dose that was due and waited, e.g. for a lock time, was dropped without a trace when the
  schedule of its pump was saved or a backup restored. Now it stays if the new schedule has it as well;
  otherwise the history says that it did not run.
- Power cut during a dose: its amount was counted in full, as before, but nothing said so. The history
  now has an entry for it, the pump page shows it as the last run, and its lock time counts for the
  other pumps after the restart.
- Dose by hand that waits for the end of a lock time: when it could not start then either (daily limit,
  empty container, supply …), it was dropped without a trace. The history now names it and the reason.
- Pump page: when a run had ended because the 24 V supply failed (board v1.1), the line "Last run"
  showed an internal name instead of the reason.
- Web UI: the settings of a pump kept the values from the moment its page was opened, and saving sent
  them all. A changed name could therefore put back what had been changed in the meantime in another
  browser or by Home Assistant, e.g. the mode or the daily limit. Now the open page takes such
  changes over within seconds, and saving only sends what was changed in it.
- Memory chip (EEPROM) of the clock module: if it did not answer once at a start, the device went on
  with an old state from the flash, or with none, and container levels, the amounts of the day and the
  progress of the schedules were wrong. Now it tries several times, keeps a copy in the flash that
  follows within about 10 minutes, and always takes the newest state. While the chip does not answer,
  the device warns: yellow LED, overview, history and MQTT (`eeprom_fault`).
- Time zone changed to one further west: doses that had already run that day came a second time. Now the
  schedule goes on after the last of them.
- Home Assistant: the dose amount of a pump went back to 1 ml with every restart of the device, and the
  button "Dose" dosed that. Now the device keeps it.
- Engineering area: speeds and microsteps that need more than 100,000 steps per second together were
  saved, but the pump then turned slower than set (with 64 microsteps at most 468 rpm, with 256 at
  most 117), and lock times counted on too short a run. Such a combination is refused now, with the
  highest speed that is possible. One that is saved already goes on dosing at that speed.
- Home Assistant: switching a schedule on or off could undo a setting of that pump which was changed at
  the same moment elsewhere, e.g. in the web UI. Now the switch only changes the mode.
- When the network or the web server did not start, the device restarted again and again and did not
  dose. Now it goes on dosing without them, and the LED blinks yellow.
- Web UI: where the number is one, the texts say so: "1 dose skipped today" instead of "1 doses".
- Pump page, pro view: "Dose now" kept the speed from the moment the page was opened, also when the speed
  of the pump was changed after that. Now it takes the speed of the pump, unless another one is picked;
  a click on the word "Speed" no longer picks "Slow".
- Pump settings: a name with umlauts or other special characters could be too long for the device
  although the field took it; saving then failed without saying why. Now the field turns red and names
  the limit.
- Home Assistant and MQTT: when the clock of the device was set back while it ran, no events were sent
  until the time was reached again.
- Calibration: when the measured amount was taken over while a dose ran and that dose was stopped, the
  container level forgot the amount in the measuring cup. Now it is only taken over while the pump
  stands still; what was typed in stays in the field.
- A minimum dose above the doses of a saved schedule was accepted, and those doses were skipped from then
  on. Now the engineering area refuses it and names the pump.
- When a setting of a pump, a calibration, a container size or an engineering value could not be saved,
  the device said so but worked with the new value until the next restart. Now the old one stays in
  effect.
- When the engineering area raised the alarm threshold of the containers above the warning threshold
  that a pump has of its own, none of the settings of that pump could be saved any more, and Home
  Assistant could not switch its schedule. The two are now only compared when one of them is changed.
- A factory reset now erases the last crash report too. It is a copy of the memory, so the Wi-Fi password
  or a sign-in could be in it, and whoever got the device next could have downloaded it.
- Sign-in: when the browser sent many cookies of other services on the same host name along, e.g. behind
  a proxy, the device did not find its own among them, and the right password led back to the sign-in
  page.
- An update right after another one says why it has to wait: "The last update is still being checked.
  Please try again in a minute." (409 `ota_unconfirmed`). It ended in "Flash write error", as if the
  memory of the device was broken.
- Web UI: a device that does not answer no longer leaves a page waiting for minutes. A question ends
  after 20 seconds with "No connection to the device", a change after 60. The questions a page asks
  regularly no longer pile up in the browser in the meantime, where they held up the next click.
- The test of another Wi-Fi network works over Wi-Fi too. The device leaves its network for it, so the
  page lost the connection and never showed the result. Now it says so beforehand, waits until the
  device is back and shows the result.
- Saving the MQTT settings no longer holds up the web server. When the broker did not answer, ending the
  old connection took 10 seconds and more, and the device answered nobody in that time, neither the web
  UI nor Home Assistant; the pumps went on dosing. The connection changes in the background now.
- A ping sensor in Home Assistant that uses the `.local` name could show the device as offline most
  of the time although it was running. Since 0.1.7 the device also had an internal IPv6 address
  (`fe80::…`), and Home Assistant may pick that one. Such an address is only valid together with the
  network interface to send to; that part gets lost in Home Assistant, so the ping did not arrive. Now
  the device has IPv4 only again and says so when a program asks for IPv6, so the web UI still opens by
  its name without a wait. A router that answers for the name as well, e.g. a Fritz!Box, may go on naming
  an address the device no longer has, such as its old one on Wi-Fi. The ping then still fails at times,
  until the old entry of the device is deleted in the router.

## 0.1.7 – 2026-12-28

### Changed

- Firmware: the clock module, the 24 V detection and the time zones now run on the code of
  [LGAL Core 3.1.0](https://github.com/ssiergl/lgal-core/blob/v3.1.0/CHANGELOG.md), which took them
  over from the doser. The doser behaves as before; the first start takes over what the trimming of
  the clock has measured.
- Web UI: header, menu, languages, settings, maintenance and the access to the engineering area now
  come from the core as well, so that every LG Aquatic Life device offers them alike. The pages look
  and work as before.

### Fixed

- Opening the web UI by its `.local` name took 5 seconds in some browsers, e.g. Chrome on a Mac,
  while the IP address opened at once; the upload tool waited as well. They also ask for an IPv6
  address, and the device left that question open. LAN and Wi-Fi now have a link-local IPv6 address
  next to the IPv4 one. It is valid in the own network only, there is still no global one.
- mDNS 1.16.1: when a network connection goes down, e.g. on the way from LAN to Wi-Fi, the device
  leaves the multicast groups of its `.local` name there.
- Clock module: a time more than 24 days behind counted as right when the time server answered. The
  warning about a flat backup battery therefore went away seconds after the start, because a module
  that lost all power starts again in the year 2000. And a module that was that far behind for
  another reason, e.g. a wrong date set by hand, was never corrected: the device went back to that
  date after a restart or after two hours without the time server.

## 0.1.6 – 2026-12-24

### Changed

- Lock times: a dose now waits until the lock time to the other pump is over, however long it takes.
  Until now the lock time used up the longest delay of a dose (120 minutes): a dose by hand waiting
  for its end was dropped after that without a word, and a scheduled dose was skipped when anything
  else held it up for a moment right after a longer lock time, e.g. an update or another dose of
  the other pump. Now only what else holds a dose up counts, e.g. an update or filling the tube, and
  a long dose of the pump itself does not count either. A lock time that is shortened or deleted
  counts for a waiting dose at once.
- The longest delay of a dose is 30 minutes from the factory instead of 120, as lock times no longer
  count and everything else (an update, filling, a calibration) takes a few minutes. A device on
  which this value or the schedule grid was saved in the engineering area, or a backup was restored,
  keeps its 120 minutes until 30 is entered there ("Max. delay of a scheduled dose").

### Fixed

- Time zones: Vancouver, Edmonton and Winnipeg have stayed on summer time for good since 2026, but
  the device still gave them the rules of Los Angeles, Denver and Chicago, so since 1 November its
  clock was one hour behind and every dose came an hour late. They have their own rules now, in the
  settings and in the setup wizard. **A device set up there before keeps the old rule: choose the
  time zone again in the settings (card "Time").**
- API: a malformed optional parameter was ignored and the request answered as if all were well:
  `daily_limit_ml=1,5` left the old limit, `days=7x` returned the whole history, and a few values
  too large for their field were cut to another one (`run_ma=65836` set 300 mA). Each is now refused
  with 400 `invalid_param`, `message` says what is allowed, and nothing is changed. The web UI and
  the Home Assistant integration have always sent valid values.
- Web UI: a pump's name could not be taken away again. With the field emptied the page said
  "Settings saved", but the old name stayed; now the pump is called "Pump 1" again.
- Engineering area: two fields named limits the device does not have. Full steps per revolution
  above 1,000 were refused only after saving, and the hint for the counter of a pump tube ended at
  65,535 hours although the device takes up to 100,000.
- Schedules that do not fit: a new time grid that a saved schedule does not match was refused with
  "Times must be on the {g}-minute grid", without saying which grid and which pump. The answer now
  names both (`grid_min`, `pump`). The same goes for a schedule or lock time that cannot be saved
  because of another pump, e.g. one whose daily limit is below its schedule: "Pump 3: The planned
  amount exceeds the daily limit".
- Restoring a backup: the device now checks the state after the restore as a whole before it changes
  anything: time grid, pump speeds, schedules, lock times and daily limits together, for parts that
  are not chosen with the current values. Until now a backup with another time grid was refused
  because of the schedules on the device, which it replaces anyway, and a refused restore had
  already changed some of the values. Now nothing is changed when the schedules would not fit, and
  the message says which pump and why. A dose that comes due during a restore starts right after it.
- With the anti-drip retraction on: after a power cut while a pump was being filled, emptied or
  calibrated, its next dose was too large by the retraction (0.25 revolutions, about 0.1 ml), because
  the device still made up for it.
- When the clock had run days ahead (a wrong date set by hand) and was set right, a pump with a lock
  time or a daily limit could stay blocked until that date: the lock time did not end, and the amount
  dosed meanwhile counted towards the limit of every day. Such a dose now counts as given at the
  moment the clock is right again.
- History: doses that came due while another one of the pump waited, e.g. for a lock time, were
  listed as "missed (device off)" although the device was running. They now have the reason of the
  wait: lock time, pump busy or locked (update). The note at a waiting dose names the lock time only
  when it waits for one.
- API and Home Assistant: as long as the device has no valid time, the last run of a pump has no time
  (`at` 0, unknown in Home Assistant) instead of a date in 1970.
- Web UI: showing the device log after the session has ended leads to the sign-in and back, as every
  other action does, instead of showing an error.
- Web UI: a tab tapped within a few milliseconds after the page has appeared opens its page. Until
  now only the address changed, and tapping the same tab again did nothing.
- Web UI: the meaning of the LED colours in the settings now also names the 24 V supply (red: none,
  yellow: too low), as the user guide does.
- Web UI: filling the tube is called the same everywhere, "Filling", not "Priming" in some places.
  Two texts named a "service menu" or "service area" that does not exist: the lock message now says
  engineering area, and the hint on a pump's container thresholds just "Empty = standard".
- An address of the engineering area typed into a signed-in browser, e.g. `/api/v1/hw/status`,
  reloaded endlessly between the sign-in page and that address while the area was locked. It now
  answers that the engineering area is locked. Signed out, nothing changes: the sign-in comes first
  and leads back to the page that was open.
- Maintenance page: left open until the session had ended, it kept showing old values and its
  buttons did nothing. It now leads to the sign-in and back to itself, like the web UI, and a log
  that could not be loaded or a restart that was refused is shown next to the buttons.
- MQTT: a client that could not be started (out of memory) showed "connecting" for ever; the
  status now names the error.
- A time set by hand over the API may not lie after the year 2099 any more; no clock can show it.
- These come with [LGAL Core
  3.0.0](https://github.com/ssiergl/lgal-core/blob/v3.0.0/CHANGELOG.md).

## 0.1.5 – 2026-12-20

### Fixed

- Board v1.1: the 24 V supply read about 4 V too low (19.6 V instead of 23.8 V) while Wi-Fi was
  off, so in LAN operation the device reported "24 V supply low" all the time and started no
  dose; with Wi-Fi only the first half minute after a start was affected. The random number
  source the device uses with the radio off disturbed the measurement; [LGAL Core
  2.1.0](https://github.com/ssiergl/lgal-core/blob/v2.1.0/CHANGELOG.md) now pauses it for the
  few milliseconds of each reading.

## 0.1.4 – 2026-12-17

### Fixed

- MQTT: [LGAL Core 2.0.1](https://github.com/ssiergl/lgal-core/blob/v2.0.1/CHANGELOG.md) brings
  the MQTT library 1.2.0, which fixes an out-of-bounds read when parsing the broker's answer to
  the connect, a double free of that answer's data, and a connection that stayed locked in
  reconnecting when MQTT was switched off.
- mDNS 1.16.0: answers to many queries at once wait in a queue of limited length instead of
  using up memory, and a service's goodbye names its instance correctly.

## 0.1.3 – 2026-12-11

### Changed

- Web UI: every page names its addresses relative to the start page, and the device's redirects
  are relative too. The web UI now also works behind a proxy path: the Home Assistant integration
  (from 0.7.0) can show it in the sidebar, at home and through Nabu Casa. The sign-in's way back
  (`login?next=…`) is now relative to the start page (`next=setup`, `next=#/pump/3`) and still
  leads only to pages of this device. Nothing changes when the device is opened directly.

- Firmware: the shared base (network, sign-in, updates, MQTT, maintenance and setup pages) now
  lives in its own repository [lgal-core](https://github.com/ssiergl/lgal-core), included as Git
  submodule `components/lgal_core`, so the coming LG Aquatic Life devices use the same core.
  0.1.3 contains [LGAL Core 2.0.0](https://github.com/ssiergl/lgal-core/blob/v2.0.0/CHANGELOG.md).
  The doser behaves as before. Clone with `git clone --recursive` (or run
  `git submodule update --init` in an existing checkout).

- Web UI and Home Assistant: the last run of a pump (result, amount and time) now survives a
  restart and a firmware update, and in Home Assistant so do "Last dose" and the reason and time
  of the last skipped dose (attributes of "Skipped today"): the device takes them from the history
  at the start. Until now they were unknown until the pump ran or skipped again, for a pump that
  doses once a day up to a day long.

- Home Assistant: "Last dose" counts every dose that delivered something, also one by hand, over
  the API or MQTT, and shows when it ended. Until now it showed only when the last planned dose or
  boost started, and a dose by hand did not count. In the API it is `last_run` in
  `GET /api/v1/schedule/status`.

### Fixed

- Web UI: "Daily limit" and "Anti-drip retraction" in the fine-tuning of a pump show their value
  with the decimal separator of the language after loading ("12,5" in German), like every other
  field; they showed a point.
- SBOM: lists the core with its own version (2.0.0) instead of the firmware version.
- Build: without the Git submodules (e.g. a ZIP download from GitHub) the build stops right away
  with a hint to `git submodule update --init`, instead of an unclear error after rewriting
  `dependencies.lock`.

## 0.1.2 – 2026-12-08

### Breaking

- API: filling, emptying and calibrating always run at the speed set for the pump, as in the web UI.
  `POST /api/v1/pumps/prime`, `/drain` and `/calibrate` and the WebSocket messages `prime` and
  `drain` refuse a `tier` with 400 `invalid_param` (it used to set their speed; a calibration at
  another speed than the pump doses at gave a wrong amount per revolution). Only a manual dose
  (`POST /api/v1/pumps/dose`) still takes `tier`.
- API: a stop takes one pump, as the web UI stops one pump at a time. `POST /api/v1/pumps/stop`
  and `POST /api/v1/hw/pump/stop` refuse `pump=0` ("all") and a missing pump with 400
  `invalid_param`; stop the pumps one by one instead.
- MQTT: the Home Assistant button "Stop all" (`<base>/stop/set`) is replaced by a "Stop" button
  per pump (`<base>/pump/<n>/stop/set`, only with control), which also discards a dose waiting
  for a lock time, as the stop button in the web UI. The old button is removed in Home Assistant;
  automations that pressed it have to press the buttons of the pumps.
- API: `POST /api/v1/hw/time` (engineering) is gone; set the time with `PUT /api/v1/system/time`,
  as the web UI does.
- API: the raw run `POST /api/v1/hw/pump/run` (engineering) always uses the ramp of the driver
  configuration, as the test run in the web UI; `accel` and `vstart` are refused with 400
  `invalid_param` (set the ramp with `POST /api/v1/hw/pump/config`).

### Changed

- Range: less than a day while the container still has some shows "< 1 day" again, and the
  warning says "Lasts less than 1 more day". "0 days" now stands for an empty container only.
- Schedule: the 24 h bar shows each dose as a line instead of a dot, inside the ends of the bar,
  so doses around 0:00 and 24:00 no longer stick out; doses already past today are dimmed.
- Web UI: numbers show at most two decimals and no zeros at the end ("68 ml" instead of
  "68.00 ml", "2.5 ml" instead of "2.50 ml"), also in input fields. The calibration value shows
  up to four decimals as the device sends it, the anti-drip retraction up to three (0.125 rev).

### Fixed

- API: a manual dose with an invalid `tier` (e.g. `tier=3`) ran at the pump's speed without a word;
  now it is refused with 400 `invalid_param`.

## 0.1.1 – 2026-12-05

### Breaking

- History: the new alarm code `container_empty` sits next to `container_low` in the code table,
  so the codes after it moved by one. Entries recorded before 0.1.1 show wrong texts for
  alarms, refills, boosts, system events and settings changes. **To do after the update:**
  delete the history once (Engineering → "Delete history", or `DELETE /api/v1/history`).

### Added

- Alarm "container empty" (`container_empty`) when a tracked container is at 0 ml: red LED,
  history entry, MQTT/Home Assistant (`critical` with `pumpN_container_empty`). It holds
  together with "almost empty", and both end when the container is refilled; the web UI shows
  only the more urgent of the two. By default the pump keeps dosing, as the content is calculated.
- Amount since empty: what a pump doses from a container at 0 ml is counted until it is
  refilled, shown as "Empty · x ml dosed since" on the overview and with the number of doses on
  the pump page (counted up to 255, more show as "255+"), and sent to Home Assistant (new sensor
  "Since empty"). In the history such doses are marked "container empty", and the refill entry
  names the amount.
- Make up after refilling: when a container is refilled after an amount since empty, the web UI
  offers to make it up as a boost over the scheduled doses, or to adjust it in the boost card
  first. For a plan that runs every day it takes as many days that each gets at most the planned
  daily amount on top, for any other plan as many doses that each gets at most a normal dose on top.
- Pump setting "When the container is empty": keep dosing (default) or pause. A paused pump
  refuses every dose (`container_empty`) until the container is refilled; its scheduled doses are
  skipped with this reason and count as since empty. Status "Paused".
- Empty the tube (pro view): "Hold to empty" in the consumption card runs the pump backwards and
  pumps the tube back into the container, like filling only while the button is held. "Hold to
  fill" sits next to it. History kind `drain`, API `POST /api/v1/pumps/drain` and WebSocket
  `drain`, activity `draining` (also in Home Assistant).
- API: `GET /api/v1/pumps/boost?pump=…&days=…` (or `doses=…`) previews a boost before it starts:
  the scheduled doses of its period and its end. The schedule status names the plan (`plan`:
  `every_day`, and `day_ml` and `day_doses` of a day it runs).

### Changed

- Boost card: the period follows the plan, days for a plan that runs every day and doses for any
  other (over days a boost on weekdays or every N days landed on the few dose days in between);
  the pro view can still switch. The preview names the scheduled doses of the period and what
  each gets on top instead of an amount per day, and warns when one dose would get it all; a
  period without doses cannot be started. The daily limit warning counts the heaviest day.
- "Pump tube" for the worn tube in the pump head, whose hours the device counts: consumption card,
  "Pump tube replaced", warnings, history, LED legend, maintenance and the Home Assistant sensor
  "Pump tube hours" (its entity ID stays). "Tube" alone now means the line from the container to
  the aquarium.
- Web UI: the warning and error outline of the container graphic runs around the cap as well,
  not only around the body (overview and pump page).
- Container amounts with 2 decimals everywhere: overview, pump page, history and the edit
  form, which used to round to whole ml (0.5 ml left showed as 1 ml, and saving the form
  unchanged wrote 1 ml back). The Home Assistant sensor reports 2 decimals as well.
- Range in whole days, rounded down: less than a day and an empty container show "0 days"
  instead of "< 1 day"; the overview card says "Empty" below it instead of "0.00 ml left".
- The container graphic shows no waves at "0%" (a few drops left showed wave crests above the
  bottom).

### Fixed

- littlefs 1.23.4: a failed close of a file no longer leaks memory or leaves the file looking
  open, a closed or invalid file handle is rejected instead of read past the table, and a failed
  directory read returns its error number.
- Clock module: an oscillator-stop flag that was set while the clock kept its time was never
  cleared, because the RTC is only rewritten from 0.5 s deviation. Every start then reported
  "time lost, check the backup battery" and waited for NTP. Now an NTP sync rewrites the RTC
  while the flag is set, and clears the battery warning when the time turns out to be right.
- Update: a restart from the web UI or the API, or a factory reset, in the first minute after an
  update rolled the new firmware back, as if it had failed. Now it is checked again after the
  restart. A crash or power cut in that time still rolls it back.
- Home Assistant (MQTT discovery): "Planned today" and "Since empty" are sent without the device
  class `volume`, which Home Assistant allows only for totals; it logged a warning for each of
  these sensors at every start.
- Total dosed and dosed today (web UI, API, MQTT/Home Assistant) counted a running dose in full
  from its start and dropped again when it was stopped. Home Assistant warned about the drop of a
  `total_increasing` sensor, and a drop of more than 10 % it took as a new meter and counted the
  amount twice in its statistics. Now a dose counts at its end, with what it delivered. The daily
  limit and the container still book the full amount at the start (a power cut: the safe side).
- A restart from the web UI or the API (maintenance page, changing the fitted pumps) cut a running
  dose like a power cut: it stayed booked in full and was missing from the history. Now running
  jobs stop first as with the stop button, the amount not pumped is credited, and the history
  records them as aborted; no new job starts until the restart.
- Filling and emptying the tube: the heartbeat and the stop of one also acted on the other (REST
  and WebSocket), and when emptying ended by itself (connection lost, maximum duration) the page
  said "Priming has already stopped". Now each acts on its own activity only; emptying has the
  error code `not_draining` ("Emptying has already stopped").

## 0.1.0 – 2026-11-27

First complete firmware (milestones M0–M6). Tested with host tests, fuzzers, the device mock
and on board v1.0.

### Device and hardware

- Safe start: the drivers stay off until the firmware enables them; strapping pins are not
  driven during boot.
- TMC2209 over UART (two buses, TX and RX), configured through registers only, StealthChop,
  driver status and StallGuard monitored while running.
- Step clocks for all five pumps at the same time (RMT and MCPWM/PCNT) with trapezoidal ramp.
- DS3231 clock with NTP sync, automatic drift correction and a warning for a flat backup
  battery; EEPROM for the run state.
- Fitting: fewer than five pumps possible, with a factory population set at provisioning
  (`provision.py --pumps`) that a factory reset restores.
- Board selected at build time: pins and pump count per circuit board, first board `d5v1`
  (LGAL Doser 5, board v1.0); the model is shown in the web UI and in Home Assistant.
- Board revision from provisioning (`provision.py --board-rev`); on board v1.1 the firmware
  measures the 24 V supply: without it the board peripherals stay off instead of the device
  boot-looping on USB power, below 20 V no new doses start, and the device restarts on its own
  when the supply is back.
- Firmware for the module variants N8R8, N16R8 and N32R8.
- Status LED in pure colours only: the colour says what it is about, the pattern how urgent it
  is; yellow and white mixed for the light of board d5v1.

### Dosing

- Calibration per pump with a wizard and reminder, retract against dripping, tube priming with
  a dead-man switch in the wizard (no card of its own, so nothing runs by accident).
- Container tracking with range in days, warning and alarm threshold per pump.
- Hard daily limit per pump (calendar day or rolling 24 h), tube operating hours.

### Schedule

- One plan per pump: daily amount spread over doses or single times; daily, weekdays or every
  N days; daylight saving time, behaviour after a power cut and after the clock is set back.
- All plans checked on save (overlap, daily limit, lock times between pumps); a lock time counts
  from the minute in which a dose ends, so doses exactly the lock time apart fit.
- A manual dose during a lock time is rejected, waits, or asks: cancel, wait or dose anyway
  (noted in the history).
- Boost over days or doses.

### Network, access and security

- LAN with Wi-Fi as fallback, setup Wi-Fi with captive portal and setup wizard, mDNS name
  derived from the device name.
- Own admin password, sessions in RAM or with "stay signed in" for 90 days across restarts,
  sign out everywhere, API keys, throttling of password guessing, origin check
  for changing requests; engineering access for the manufacturer only.
- Locked until the first setup is completed: the device password from the label only sets the
  own admin password, then the setup goes on after signing in once; no pump runs before.
- Device secret per device in the `fctry` partition; firmware images contain no secret.

### Web UI

- Embedded in the firmware (Preact + htm, no build step), dark and light theme, simple and pro
  view.
- Nine languages, chosen from a list with flags in the setup, on the sign-in and recovery pages
  and in the settings: English and German, plus machine-translated French, Spanish, Italian,
  Dutch, Polish, Turkish and Chinese (simplified). The web UI loads only the chosen language.
- Overview, pump detail, schedule editor with 24 h bar, history with charts and event list,
  settings, maintenance, engineering menu, coral reef in the background.
- Live values over WebSocket.
- Drop icon in the browser tab and on the home screen of phones.
- LG Aquatic Life logo: large on the sign-in and setup pages, dimmed in the background of the
  web UI.
- Shared design of the pages (colours, reef and bubbles, building blocks, flags) taken from the
  brand repository, so other LGAL devices look the same.
- `/recovery` as a plain maintenance page in the same look, without logo, reef, transparency or
  animation, for when the web UI does not load.

### Integration and maintenance

- MQTT with TLS (public or own CA), Home Assistant discovery, optional control (live commands
  only: a retained one would repeat after every reconnect), events replayed after a lost
  connection.
- History kept for 30 to 90 days (engineering area) with CSV export (7, 14 or 30 days, or any period with two date fields), changes name what was changed; when the storage runs out, the oldest days go first.
- Backup of the schedule per pump and of the whole device (engineering).
- Update channel stable or beta (release candidates, pro view, with a warning); the release
  workflow keeps the beta manifest in the pre-release `channel-beta`.
- Release text written from this changelog and the commits since the previous release.
- Updates by file, from a fixed update source (release manifest) or from a URL; rollback on a
  failed start (a crash, or the device not reachable for 5 minutes); update entity for Home
  Assistant. A device only accepts firmware for its own board and module variant.
- Acceptance test script for a device on the network (`tools/acceptance.py`): locked API,
  firmware, pumps, drivers and clock, a settings snapshot to compare after an update, an
  optional test dose and update; a long-term test (`tools/endurance.py`, 24 hours) that watches
  restarts, memory, clock, network and the live connection and checks every scheduled dose.
- License texts of the firmware and the third-party software on the device.
- Software bill of materials (SBOM, SPDX 2.2 JSON) for every board and module variant with
  each release. Built with ESP-IDF v6.1.1.
