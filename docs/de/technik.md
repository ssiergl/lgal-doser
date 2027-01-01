<!-- SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life -->
<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# LGAL Doser – Technische Dokumentation

*[English](../technical.md) · Deutsch*

Firmware der Dosierpumpe „LG Aquatic Life“ (erstes Gerät: ESP32-S3-DEV-KIT-N16R8, 5× TMC2209, W5500):
Aufbau, Bauen, Inbetriebnahme, Schnittstellen und Verhalten im Detail. Überblick über das Projekt:
[README](../../README.de.md); festgelegte Hardware (Pinbelegung, Schaltung): [CLAUDE.md](../../CLAUDE.md).

Framework: **ESP-IDF v6.1.1**, C++ (gnu++2b), FreeRTOS.

## Struktur

```
components/lgal_core/   LG Aquatic Life Core als Git-Submodul (lgal-core, gemeinsam für alle Geräte): Start mit Notbetrieb, Netz, HTTP, OTA, Uhr, LED, Taster, Versorgungsspannung, Einstellungen, Log, MQTT mit Home Assistant, Rahmen der Weboberfläche
components/doser_hal/   Pinbelegung, sicherer Start, TMC2209-UART, Schritt-Takte, Pumpen, EEPROM
components/doser_app/   Geräte-Logik: Hardware-Diagnose, Dosier-Engine, Zeitplan (Scheduler), Engineering und ihre REST-APIs
components/webui/       Weboberfläche (M5): www/ mit den Seiten des Dosers (Preact + htm, ohne Build), vom Core zusammen mit seinen eigenen eingebettet und ausgeliefert
brand/                  Marken-Repository als Git-Submodul: das Logo (nicht GPL, siehe TRADEMARKS.md) und web/, das gemeinsame Design der Seiten (GPL)
main/                   app_main: die Schritte des Starts, die des Core (lgal/start.h) und dazwischen die des Dosers
tools/                  provision.py, ap_password.py, ota_upload.py, release.sh, third_party_notices.py (sie starten die des Core, components/lgal_core/tools/),
                        acceptance.py, endurance.py, mock/ (der Doser für die Weboberfläche ohne Gerät, auf dem Mock des Core)
tests/host/             Host-Tests (TMC-Protokoll, Strom, Rampe, Dosier- und Zeitplan-Logik und ihr JSON, LED-Alarme, Historie, Datensicherung, MQTT/Home Assistant),
                        die Übernahme des Uhr-Feinabgleichs aus älterer Firmware, den Laufzustand bei Ausfall von EEPROM oder NVS,
                        die Pumpensperre beim Anlaufen einer Bewegung und das Löschen des EEPROMs während eines Schreibvorgangs (echte Threads),
                        Simulation von Dosier-Engine und Scheduler, auch nach einem Stromausfall (`tests/host/run.sh`);
                        der Core hat eigene Tests in components/lgal_core/tests
tests/fuzz/             Fuzzer für die Parser des Dosers mit Eingaben von außen, auf der Engine des Core (`tests/fuzz/run.sh`)
tests/tools/, lint/     Python-Werkzeuge und cppcheck (siehe Prüfungen)
tests/e2e/              End-to-End-Tests der Doser-Seiten in Chromium, WebKit und Firefox gegen den Mock (mit dem Playwright des Core, siehe Prüfungen)
partitions*.csv         endgültige Partitionstabellen je Flash-Größe (nur per USB änderbar!)
boards/                 Board-Definitionen (Modellname und Pin-Header je Board; Pins in components/doser_hal/include/doser/boards/)
variants/               Konfiguration je Modulvariante (N8R8, N16R8, N32R8)
.github/workflows/      CI (Tests, Fuzzer, alle Varianten) und Release-Build per Git-Tag
docs/                   Dokumentation (englisch), deutsche Fassungen in docs/de/
hardware/               Gehäuse- und Platinendaten pro Ausführung, z. B. d5v1/ (CC BY-NC-SA 4.0)
```

## Toolchain

```bash
git clone -b v6.1.1 --recursive https://github.com/espressif/esp-idf.git ~/esp/esp-idf-v6.1.1
```

Dieses Repository mit seinen zwei Submodulen: `brand/` (das Logo und das gemeinsame Web-Design)
und `components/lgal_core/` ([lgal-core](https://github.com/ssiergl/lgal-core), die
Firmware-Basis aller Geräte von LG Aquatic Life):

```bash
git clone --recursive https://github.com/ssiergl/lgal-doser.git
```

In einem vorhandenen Checkout: `git submodule update --init`. Ein neueres Logo oder Design:
`git submodule update --remote brand` und ein Commit; einen neueren Core genauso mit
`components/lgal_core`. Änderungen am Core werden zuerst im Core-Repository committet und
gepusht, danach hier der neue Submodul-Stand.

```bash
~/esp/esp-idf-v6.1.1/install.sh esp32s3 && brew install cmake ninja
```

In jeder neuen Shell:

```bash
source ~/esp/esp-idf-v6.1.1/export.sh
```

Bauen:

```bash
idf.py build
```

Host-Tests (ohne ESP-IDF, laufen auf dem Mac):

```bash
tests/host/run.sh
```

Dieselben Tests unter AddressSanitizer und UndefinedBehaviorSanitizer (findet
Speicherfehler, Überläufe und undefiniertes Verhalten):

```bash
SAN=1 tests/host/run.sh
```

Der Core testet seine eigenen Teile (JSON, Anmeldung, Netzwerk- und MQTT-Einstellungen,
DNS-Antworten, Namen, WebSocket, Update-Manifest, Kalender und Zeitzonen, Uhrenmodul und sein
Feinabgleich, Versorgungsspannung) in seinem Repository, mit Host-Tests, einem Fuzzer, cppcheck
und einer Build-Prüfung eines minimalen Geräts (`components/lgal_core/tests`, siehe seine README),
ebenso seine Werkzeuge: Provisionierung, Passwörter, Update über das Netz, Manifest, Beta-Kanal,
Release-Text und SBOM; sein CI führt sie aus.

Ein Fuzzer für die Parser des Dosers mit Eingaben von außen: API-Bodies (Datensicherung,
Zeitplan, Sperren) und Query-Werte (Uhrzeiten, Daten, Ereignisarten der Historie, Teile der
Datensicherung). Der Core fuzzt seine eigenen (JSON, Netz, MQTT, Cookie-/Authorization-Header,
WebSocket-Origin, Zeitzonen, Update-Manifest, DNS-Pakete im Setup-WLAN) mit derselben Engine,
`components/lgal_core/tests/fuzz/fuzz.h`. Der Fuzzer verändert gültige
Beispiel-Dokumente zufällig (Byte- und JSON-Wert-Ebene) und läuft immer unter beiden
Sanitizern. Argumente: Runden pro Ziel (Standard 200000) und Seed; ein Absturz ist mit
demselben Seed reproduzierbar.

```bash
tests/fuzz/run.sh 1000000 2
```

Die ESP-IDF-Einstellungen kommen aus drei Dateien, was später kommt, gilt: die aller LGAL-Geräte
(`components/lgal_core/sdkconfig.defaults`), die des Dosers (`sdkconfig.defaults`) und die der
[Modulvariante](#modulvarianten). `components/lgal_core/cmake/device.cmake` fügt sie zusammen, die
`CMakeLists.txt` des Dosers bindet sie ein. Nach Änderungen daran muss `sdkconfig` neu erzeugt werden
(`rm sdkconfig && idf.py build`). Die IRAM-Optionen der Schritt-Takte werden beim Bauen geprüft.

Beide Test-Skripte nehmen mit `HOST_CXX=clang++` einen anderen Compiler (die CI nutzt das).

#### Prüfungen

Die CI führt außerdem diese Prüfungen aus; lokal aus dem Repository-Wurzelverzeichnis:

| Prüfung | Befehl | Schlägt fehl, wenn |
|---|---|---|
| Übersetzungen | `python3 components/lgal_core/tools/check_translations.py` | einer `lang/*.json` des Dosers oder des Core ein Schlüssel fehlt, sie einen unbekannten hat oder andere Platzhalter (`{n}` …) als Englisch; der Code `t('…')` mit einem Schlüssel aufruft, den Englisch nicht definiert |
| Python-Werkzeuge | `python3 -m pytest tests/tools` | die beim Provisionieren gespeicherten Pumpen falsch sind; das Abnahmeskript (`tools/acceptance.py`) gegen den Mock nicht mehr findet, was es soll (gesperrte API, ein gespeicherter Absturz, ein Treiber, der nicht antwortet, eine geänderte Einstellung, eine Testdosis, ein Update auf die andere Partition) oder der Langzeittest (`tools/endurance.py`) geplante Dosen falsch dem Verlauf zuordnet oder einen Neustart bzw. einen nicht antwortenden Treiber übersieht |
| Mock-Vertrag | `python3 -m pytest tests/tools/test_api_contract.py` (Teil der Python-Werkzeuge) | die Webseiten einen API-Pfad oder eine Methode aufrufen, die die Firmware nicht registriert; der Mock (`tools/mock/`) eine Firmware-Route nicht beantwortet, einen Pfad kennt, den die Firmware nicht hat, oder ein Feld liefert oder einen Fehlercode sendet, der nirgends in den Firmware-Quellen vorkommt; über den WebSocket der Status-Frame und die Antworten auf Ping, einen unbekannten Typ und kaputtes JSON andere Felder oder eine andere Form haben als die der Firmware; eine API-Route nicht nach der Anmeldung fragt; der Mock für eine Route andere Rechte eines API-Schlüssels verlangt als die Firmware (die End-to-End-Tests laufen nur gegen den Mock; ein Mock, der von der Firmware abweicht, ließe sie bestehen, während das Gerät scheitert). Diese Vergleiche kommen aus dem Core (`components/lgal_core/tests/tools/api_contract.py`). Für den Doser ergänzt die Datei, wie sein Mock antwortet: Befüllen und Leeren, Parameter außerhalb ihres Bereichs, Schwellen, Mindestdosis, Drehzahlen, die Boost-Vorschau, kein Update, solange eine Pumpe läuft |
| Image-Größe | `python3 components/lgal_core/tools/check_image_size.py build-d5v1-N8R8` | das App-Image mehr als 85 % seines OTA-Slots belegt (ein zu großes Image lässt sich nicht per OTA einspielen, und die Slot-Größe lässt sich per OTA nicht ändern) |
| ESLint | `npm ci --prefix components/lgal_core/tests/lint`, dann `components/lgal_core/tests/lint/node_modules/.bin/eslint -c components/lgal_core/tests/lint/eslint.config.js components/webui/www brand/web` | die Weboberfläche oder ein Skript des Brand-Repositorys einen undefinierten Namen, eine unbenutzte Variable oder einen anderen Fehler enthält, vor dem ESLint warnt (ohne Build-Schritt fände ihn sonst niemand) |
| cppcheck | `tests/lint/cppcheck.sh` (braucht cppcheck) | die Firmware-Quellen einen Befund zu Warnungen, Performance oder Portabilität haben; geprüfte Fehlalarme stehen mit Begründung in `tests/lint/cppcheck-suppressions.txt` |
| End-to-End (Weboberfläche) | `npm ci --prefix components/lgal_core/tests/e2e`, einmalig `npx --prefix components/lgal_core/tests/e2e playwright install chromium webkit firefox`, dann `npx --prefix components/lgal_core/tests/e2e playwright test -c tests/e2e` | in Chromium, WebKit (Safari, iPhone) oder Firefox eines davon nicht funktioniert: Übersicht, Pumpenseite (Tagesmenge, Dosieren und Abbrechen, Halten zum Füllen, Pumpenschlauch getauscht, Schlauch leeren und füllen in Profi, Boost über dem Tageslimit), Pumpeneinstellungen (Behälter aufgefüllt, geändert oder ohne Verfolgung, die Menge seit leer und ihr Nachholen nach dem Auffüllen über Tage oder, bei einem Plan, der nicht jeden Tag läuft, über Dosen, Pause bei leerem Behälter, Name, Betrieb aus oder nur manuell, Feintuning mit seinem Hinweis in der einfachen Ansicht), was die einfache und die Profi-Ansicht zeigen, die komplette Kalibrierung (messen, übernehmen, unplausibler Wert, verwerfen) und ihr Dialog (modal, Fokus, Escape), Zeitpläne (Einzelzeiten, Wochentage, alle N Tage, Nachholen, ungültige Menge, verteilte Dosen als Einzelzeiten übernommen, ein Plan über dem Tageslimit abgelehnt, Export und Import in eine andere Pumpe), Boost über Tage und über Dosen (die Vorschau zählt die Dosen; ein Plan, der nicht jeden Tag läuft, nimmt Dosen, über Tage eine Dosis oder keine), Sperrzeit-Regeln (ungültige Regeln abgelehnt, eine Regel, die mit den Zeitplänen kollidiert, mit den Dosen abgelehnt, eine Handdosis während einer Sperrzeit wird mit der Uhrzeit abgelehnt oder wartet), Board v1.1 ohne oder mit zu niedriger 24-V-Versorgung (Hinweisleiste, jeder Start abgelehnt), Verlauf (Diagramm mit den Werten eines Tages unter dem Zeiger, der Text jeder Art von Ereignis, Ereignisliste mit Filtern, Nachladen und CSV-Export), Sicherung und Wiederherstellung, der entsperrte Engineering-Bereich (Werte geprüft und gespeichert, Schläuche, Diagnose, Uhr-Aging von Hand, Aufbewahrung der Historie, EEPROM-Test, Gefahrenzone, Bestückung mit Neustart: die Pumpe ist überall weg), was der Doser auf den Seiten des Core ergänzt (Hinweis der Status-LED, MQTT-Topics, kein Update, solange eine Pumpe läuft), eine abgerissene Live-Verbindung (Füllen stoppt), ein Gerät, das nicht antwortet (der Engineering-Bereich stellt immer nur eine Anfrage zugleich), die Seiten unter dem Pfad eines Proxys oder das Handy-Layout (kein seitliches Scrollen, kein abgeschnittener Knopf in keiner der 9 Sprachen); eine Seite protokolliert einen Fehler; axe-core findet auf einer Seite oder in einem Dialog ein WCAG-2.1-AA-Problem (Kontrast, fehlende Namen von Feldern und Knöpfen), im hellen oder dunklen Design. Die Seiten des Core (Anmeldung, Einrichtung, Einstellungen, Netzwerk, Wartung und Updates, Notfallseite) werden dort geprüft (`components/lgal_core/tests/e2e`) |

Aufbau und Hilfsfunktionen der End-to-End-Tests kommen aus dem Core
(`components/lgal_core/tests/e2e/config.js` und `fixtures.js`). Jeder Test startet einen eigenen
[Mock](#mock-server-ohne-gerät) auf einem freien Port; deshalb laufen die Tests nebeneinander und
müssen nichts zurückstellen, und ein Mock auf 8767 läuft weiter. Er ist eingerichtet und auf Englisch,
der Browser ist angemeldet; braucht ein Test einen anderen Zustand, nennt er ihn, zum Beispiel Board
v1.1 mit 8 V: `test.use({ state: { BOARD_REV: '1.1', SUPPLY: '8' } })`. `-c tests/e2e --project desktop`
führt nur Chromium aus (Projekte: `desktop`, `phone`, `safari`, `iphone`, `firefox`). Nach einem
Fehlschlag spielt
`npx --prefix components/lgal_core/tests/e2e playwright show-trace tests/e2e/results/<test>/trace.zip`
den Lauf Schritt für Schritt ab; in der CI hängt der Bericht am Lauf. Playwrights Firefox startet unter
macOS 27 nicht („Could not find profile folder“); dort läuft das Projekt `firefox` in der CI oder in
einem Debian-Container mit eingebundenem Repository (sein Image:
`components/lgal_core/tests/e2e/firefox.Dockerfile`):

```bash
docker build -t lgal-e2e-firefox -f components/lgal_core/tests/e2e/firefox.Dockerfile components/lgal_core/tests/e2e
docker run --rm -v "$PWD":/repo -w /repo lgal-e2e-firefox \
  node components/lgal_core/tests/e2e/node_modules/@playwright/test/cli.js test -c tests/e2e --project firefox
```

### Boards

Ein Board ist eine Platine mit ihrer Pinbelegung und Pumpenzahl. Die Firmware wird für
genau ein Board gebaut; Board und Modulvariante (unten) lassen sich frei kombinieren.

| Board | Modell | Pumpen | Platine |
|---|---|---|---|
| `d5v1` | LGAL Doser 5 | 5 | v1.0 (11/2026), v1.1 (12/2026) |

Ohne Angabe baut `idf.py build` das Board `d5v1`; ein anderes Board:
`idf.py -DBOARD=<id> build`. Die ID liest sich d = Doser, Pumpenzahl, v = Platinenversion.

Revisionen einer Platine behalten Board-ID, Pins und Firmware-Image. Das Gerät erfährt seine
Revision aus der Werkspartition (`provision.py --board-rev`, fehlt = 1.0,
`lgal::device::board_rev()`); eine neuere Revision schaltet nur Eingänge zu, die die ältere
nicht hat. Serielles Banner, Start-Log, `/api/v1/hw/status` und `/api/v1/system/info`
(`board_rev`, in der Weboberfläche auf der Wartungskarte, Profi-Ansicht) zeigen sie.

Ein Board besteht aus zwei Dateien:

- `boards/<id>.cmake` setzt `LGAL_BOARD_MODEL` (Modellname in Weboberfläche,
  Systeminfo und Home Assistant) und `LGAL_BOARD_HEADER`, den Header der zweiten Datei
  (`doser/boards/<id>.h`).
- `components/doser_hal/include/doser/boards/<id>.h` legt die Pins in `doser::pins` fest:
  Pumpenzahl (1–5), STEP-Pin, TMC2209-Bus und -Adresse je Pumpe, 1 oder 2 UART-Busse und EN.
  Ethernet, I²C, LED, Taster und Spannungsmessung kommen aus dem Core (`lgal/base_pins.h`), sie
  sind auf den Platinen aller LGAL-Geräte gleich. `doser/pins.h` nennt die nötigen Namen und
  prüft sie beim Übersetzen.

Jedes Image trägt seine Board-ID (eigener App-Deskriptor, `lgal/ota_image.h`). Ein Gerät nimmt
nur Updates für sein eigenes Board: Die Update-Prüfung wählt aus dem Manifest den Build seines
Boards, und ein hochgeladenes Image für ein anderes Board wird abgelehnt, bevor etwas
geschrieben wird (`wrong_board`).

Datensätze, Datensicherung, API und Weboberfläche sind auf jedem Board für fünf Pumpen
ausgelegt (`doser::kMaxPumps`); Pumpen, die ein Board nicht hat, sind nie bestückt. Die
Schritt-Takte kommen für Pumpe 1–4 aus dem RMT und für Pumpe 5 aus dem MCPWM. Ein Board mit
weniger Pumpen nutzt nur, was es braucht.

### Modulvarianten

Die Firmware gibt es für drei ESP32-S3-Module mit gleicher Pinbelegung und 8 MB
Octal-PSRAM. Sie unterscheiden sich nur in der Flash-Größe und damit in der
Partitionstabelle:

| Variante | Flash | Module (Beispiel) | Partitionstabelle | App-Slots | Speicher (Historie, Dateien) |
|---|---|---|---|---|---|
| `N8R8` | 8 MB Quad | ESP32-S3-WROOM-1-N8R8 | `partitions_8mb.csv` | 2 × 3 MB | 1,75 MB |
| `N16R8` | 16 MB Quad | ESP32-S3-WROOM-1-N16R8 (Waveshare DEV-KIT-N16R8) | `partitions.csv` | 2 × 5 MB | 5,75 MB |
| `N32R8` | 32 MB Octal, 1,8 V | ESP32-S3-WROOM-2-N32R8V | `partitions_32mb.csv` | 2 × 5 MB | 21,75 MB |

Ohne Angabe baut `idf.py build` die Variante N16R8. Eine andere Variante baut in ein
eigenes Verzeichnis mit eigenem `sdkconfig`:

```bash
idf.py -B build-N8R8 -DVARIANT=N8R8 build
```

Ein Gerät erkennt seine Variante an der Flash-Größe seines Images und holt sich beim
Update aus dem Manifest die passende Datei. Ein Image für eine andere Flash-Größe lehnt
es beim Upload ab (`wrong_variant`). N32R8 ist nur gebaut, nicht auf Hardware getestet
(Flash über 16 MB unterstützt ESP-IDF nur als Octal-Flash, daher das WROOM-2-Modul).

### Speicher

| Speicher | Enthält |
|---|---|
| Interner RAM (~340 KB nutzbar, im Betrieb ~120 KB frei) | Code, der während Flash-Schreibvorgängen laufen muss (Schrittakte), Task-Stacks, Netzwerkstack (lwIP, WLAN, W5500-Puffer), HTTP- und WebSocket-Verbindungen, Anmeldesitzungen |
| PSRAM (8 MB) | Log-Puffer (32 KB, Engineering-Menü), jede Anforderung über 16 KB, alle TLS-Verbindungen (Update-Prüfung, OTA-Download, MQTT über TLS) |
| Flash `nvs` | Einstellungen, Pläne, Kalibrierung, Netzwerk- und MQTT-Zugang, Hash des Admin-Passworts und API-Schlüssel |
| Flash `fctry` | Geräte-Secret, Platinenrevision, Bestückung (bleibt beim Werksreset erhalten) |
| Flash `coredump`, `ota_0`/`ota_1` | der letzte Absturz (eine Kopie des Speichers, der Werksreset löscht sie); die zwei Firmware-Slots mit der Weboberfläche darin |
| Flash `storage` (LittleFS) | Historie |
| EEPROM AT24C32 (RTC-Modul) | Laufzustand je Pumpe (zwei Slots mit CRC), mit einer Kopie im NVS |

TLS belegt seinen Speicher im PSRAM (`CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC`): Die Update-Prüfung
allein brauchte bis zu ~75 KB internen RAM, eine dauerhafte MQTT-TLS-Verbindung etwa 35 KB mehr.
Der Netzwerkstack bleibt im internen RAM: Er ist dort schneller, und der W5500-Treiber gibt seine
Puffer direkt an die SPI-DMA.

### Release

`tools/release.sh` baut jedes Board (`boards/`) in jeder Variante (`variants/`) nach `dist/`: je Board und
Variante das App-Image `lgal_doser-<version>-<B>-<V>.bin` (OTA, z. B. `lgal_doser-0.1.0-d5v1-N16R8.bin`) und
`lgal_doser-<version>-<B>-<V>-full.bin` (Bootloader, Partitionstabelle, OTA-Daten und App für den
ersten USB-Flash ab Adresse 0x0; ein Update-Upload lehnt sie mit `full_image` ab, weil sie
mit dem Bootloader beginnt) und die SBOM `lgal_doser-<version>-<B>-<V>.spdx.json` (siehe unten),
dazu `manifest.json`, `LICENSE` und `THIRD-PARTY-NOTICES.txt`. `BOARDS="d5v1" VARIANTS="N16R8" tools/release.sh` baut nur
einen Teil. Dieses Skript und die unten genannten Werkzeuge sind die des Core in
`components/lgal_core/tools/`. Die CI baut dieselben Kombinationen (Matrix in `.github/workflows/ci.yml`: ein
neues Board dort ergänzen).

Auf GitHub macht das `.github/workflows/release.yml`: Version in `version.txt` erhöhen,
committen, Tag `v<Version>` pushen. Der Workflow prüft, dass Tag und `version.txt`
übereinstimmen, baut alles und lässt gleichzeitig die gesamte CI (`ci.yml`) auf dem
getaggten Commit laufen. Erst wenn beides grün ist, veröffentlicht er das Release; ein
fehlgeschlagener Test hinterlässt weder ein Release noch einen geänderten Beta-Kanal (ein
Release dauert so lange wie der langsamste CI-Job, etwa 30 Minuten). Scheitert nur das
Veröffentlichen, macht „Re-run failed jobs“ auf GitHub dort weiter, wo es stehen blieb
(`publish_release.py`). Die Images enthalten kein Geheimnis (siehe [Erstinbetriebnahme](#erstinbetriebnahme-einmalig-per-usb-vor-dem-einbau)),
der Workflow braucht deshalb keine Repository-Secrets. Tags mit
Vorabversion (`v1.0.0-rc.1`) werden Vorab-Releases, die `releases/latest` überspringt.
Als Update-Quelle der Geräte dient dann
`https://github.com/<owner>/<repo>/releases/latest/download/manifest.json`.

Der Text der Release-Seite kommt von `release_notes.py`: der Abschnitt aus `CHANGELOG.md`,
dessen Überschrift die Version nennt (ein Release-Kandidat `0.2.0-rc.1` nimmt den Abschnitt von
`0.2.0`, z. B. `## Unreleased – 0.2.0`), als Zusammenfassung in Stichpunkten, danach jeder Commit
seit dem vorigen Versions-Tag (ein Release überspringt seine Release-Kandidaten und vergleicht
mit dem vorigen Release), eingeklappt unter „All changes“, und ein Link auf den vollständigen
Vergleich. Den Changelog-Abschnitt also vor dem Taggen aktuell halten.

#### SBOM

Jedes Release enthält je Board und Variante eine Software-Stückliste,
`lgal_doser-<version>-<B>-<V>.spdx.json` (SPDX 2.2 JSON): jedes Paket, das im Image steckt, mit Version,
Lieferant, Lizenz und, soweit bekannt, CPE und Package-URL – ESP-IDF und seine Teile, die
verwalteten Komponenten, Preact und htm sowie die eigenen Komponenten. `sbom.py` erzeugt
sie mit Espressifs [esp-idf-sbom](https://github.com/espressif/esp-idf-sbom) aus der
`project_description.json` des Builds:

```bash
pip install esp-idf-sbom==1.5.0
python components/lgal_core/tools/sbom.py build-d5v1-N16R8 lgal_doser-0.1.0-d5v1-N16R8.spdx.json
```

Die `sbom.yml`-Dateien beschreiben, was esp-idf-sbom nicht wissen kann: das Projekt und jede
eigene Komponente (Lieferant, GPL-3.0-or-later); die von Preact und htm liegen im Core neben
seinen Kopien der beiden (`www/ui/vendor/`). Die eigenen Komponenten bekommen die
Firmware-Version; der gemeinsame Core `components/lgal_core` behält seine eigene Version aus
seiner `idf_component.yml` (Änderungen in seiner `CHANGELOG.md`), und seine Package-URL nennt
seinen Commit. Die CI erzeugt die SBOM jedes Builds, ein ungültiges `sbom.yml` fällt also vor
einem Release auf.

Bekannte Schwachstellen der Pakete (NVD, über CPE) listet:

```bash
esp-idf-sbom check lgal_doser-0.1.0-d5v1-N16R8.spdx.json
```

Für den [Beta-Kanal](#ota-update) aktualisiert jedes Release zusätzlich das Vorab-Release
`channel-beta` (beim ersten Release angelegt): Es enthält nur eine `manifest.json`, die die
neueste Version nennt, Vorabversion oder fertige Version, mit absoluten Adressen in das Release
dieser Version (`channel_manifest.py`). Ein älteres Release, z. B. ein Hotfix, während eine
neuere Vorabversion draußen ist, lässt es unverändert. Geräte im Beta-Kanal lesen
`https://github.com/<owner>/<repo>/releases/download/channel-beta/manifest.json`.

`.github/workflows/ci.yml` führt bei jedem Push auf `main`, jedem Pull Request und jedem
Release die Host-Tests unter beiden Sanitizern, einen kurzen Fuzz-Lauf, die Prüfungen, die
End-to-End-Tests der Weboberfläche und den Build aller drei Varianten aus. Jeder Job läuft in
einem Debian-Container (GitHub bietet nur Ubuntu-Runner an). Die Schritte beider Workflows sind
Bausteine, die der Core für alle LGAL-Geräte hat (`components/lgal_core/.github/actions/`,
beschrieben in seiner README); einer davon installiert ESP-IDF 6.1.1.

## Erstinbetriebnahme (einmalig per USB, vor dem Einbau)

Bootloader, Rollback-Einstellung und Partitionstabelle werden **nur** beim USB-Flash
geschrieben. Danach laufen alle Updates per OTA.

Jedes Gerät hat ein eigenes Geheimnis in der Partition `fctry`. Daraus leitet die Firmware
das Geräte-Passwort (Etikett, Setup-WLAN, erste Anmeldung, Passwort-Wiederherstellung) und den
Engineering-Schlüssel ab. Das Firmware-Image selbst enthält kein Geheimnis, Releases können
also öffentlich sein. Werksreset und OTA-Updates lassen `fctry` unangetastet.

1. **Hersteller-Master anlegen** (einmalig, für alle Geräte): Datei `factory.secret` im
   Projektordner mit einer langen Zufallszeile (mindestens 16 Zeichen), die sonst niemand an dem
   Rechner lesen kann, z. B.
   `(umask 077; python3 -c "import secrets; print(secrets.token_hex(32))" > factory.secret)`; für
   eine Datei von früher `chmod 600 factory.secret`. Sie liegt nicht in Git und gelangt nie in die
   Firmware. **Sicher aufbewahren und sichern:** Ohne sie lassen sich Etikett-Passwort und
   Engineering-Schlüssel nicht mehr aus der MAC berechnen; wer sie hat, kann es für alle Geräte.

2. **Flashen per USB** (Board noch nicht eingesteckt), Variante passend zum Modul
   (siehe [Modulvarianten](#modulvarianten)):

   ```bash
   idf.py -p /dev/cu.usbmodem* flash
   ```

   bzw. `idf.py -B build-N8R8 -DVARIANT=N8R8 -p /dev/cu.usbmodem* flash`. Aus einem
   Release geht auch die fertige Gesamtdatei:
   `python -m esptool --chip esp32s3 write-flash 0x0 lgal_doser-0.1.0-d5v1-N16R8-full.bin`
   (sie überschreibt auch `fctry`, danach also immer Schritt 3).

3. **Provisionieren:** liest die MAC, schreibt das Geräte-Geheimnis
   HMAC-SHA256(Master, „LGAL-DEVICE“ + MAC) nach `fctry` und zeigt die Werte fürs Etikett:

   ```bash
   python3 tools/provision.py -p /dev/cu.usbmodem*
   ```

   Sind weniger Pumpen eingebaut, als das Board hat, speichert `--pumps 1,2,3` zusätzlich die
   Werks-Bestückung: die Pumpen, die bei Auslieferung und nach jedem Werksreset bestückt sind
   (ohne Angabe: alle Pumpen des Boards). `--board-rev 1.1` speichert die Revision der
   Platine (Standard 1.0, siehe [Boards](#boards)). Erneutes Provisionieren (z. B. nach einem
   Komplett-Flash) braucht dieselben Werte.

   **Geräte-Passwort aufs Etikett** (z. B. Aufkleber ins Gehäuse), den Engineering-Schlüssel
   nicht. Beides lässt sich jederzeit aus der MAC neu berechnen:

   ```bash
   python3 tools/ap_password.py AA:BB:CC:DD:EE:FF --engineering
   ```

   Danach zeigt `idf.py -p /dev/cu.usbmodem* monitor` beim Start MAC, Hostname, Setup-WLAN
   und Passwort.

   **Ohne Provisionieren** (z. B. Nachbau aus einem Release) erzeugt das Gerät beim ersten
   Start selbst ein zufälliges Geheimnis und zeigt Geräte-Passwort und Engineering-Schlüssel
   einmal auf der seriellen Konsole. Diese Werte sofort notieren: Niemand kann sie neu
   berechnen. Nachträgliches Provisionieren ersetzt sie.

4. Board einstecken, LAN-Kabel anschließen.

## Zugang

| Weg | Adresse | Anmeldung |
|---|---|---|
| LAN | `http://lgal-doser-xxxx.local/` oder DHCP-/feste IP | `/login` |
| WLAN (Ersatz oder fest, siehe [Netzwerk](#netzwerk-m4)) | `http://lgal-doser-xxxx.local/` oder IP | `/login` |
| Setup-WLAN `LG-Aquatic-Life-Setup-XXXX` | `http://192.168.4.1/` | WLAN: Geräte-Passwort, Web: `/login` |

Anmeldung auf `/login`, einer reinen Anmeldeseite mit Logo, dem Benutzer „admin“ (angezeigt für
Passwort-Manager, das Gerät kennt nur diesen einen Benutzer) und dem Passwort. Angemeldete Browser
werden direkt zum Ziel weitergeleitet; Passwort, API-Schlüssel und Engineering liegen in der
Weboberfläche.
- **Geräte-Passwort** (Etikett): meldet nie an. Es setzt nur in Schritt 2 der
  [Ersteinrichtung](#ersteinrichtung-m4) das erste eigene Admin-Passwort (8–64 Zeichen) und
  setzt ein vergessenes über das Setup-WLAN zurück. Ohne Admin-Passwort führt `/login` zur
  Einrichtung.
- **Sitzungen** (Cookie `lgal_session`, max. 16, vom Token wird nur der SHA-256 gehalten) liegen
  im RAM: 7 Tage ohne Nutzung bzw. 30 Tage absolut, nach Neustart oder OTA neu anmelden. Mit
  **Angemeldet bleiben** auf der Anmeldeseite überlebt das Cookie den Browser und die Sitzung
  wird in NVS gespeichert (`auth`/`sess`, max. 8; die letzte Nutzung wird höchstens einmal am Tag
  geschrieben): Sie gilt 90 Tage nach der letzten Nutzung, über Neustarts und Updates hinweg.
  Normale Anmeldungen verdrängen nie eine gespeicherte. Passwort ändern meldet alle anderen
  Browser ab; **Überall abmelden** (Einstellungen → Anmeldung) beendet jede Sitzung, auch die
  gespeicherten. API-Schlüssel bleiben gültig.
- **API-Schlüssel** (max. 4) für App, Home Assistant und Skripte, Header `X-API-Key: lgal_…` oder
  `Authorization: Bearer lgal_…`. Der Schlüssel wird nur einmal angezeigt; gespeichert ist nur
  sein SHA-256. Schlüssel überleben Neustarts und Passwortwechsel. Was ein Schlüssel darf, wird beim
  Erzeugen gewählt:

  | Zugriff | Erlaubt |
  |---|---|
  | `read` (Nur lesen) | alle Werte sehen, auch live über den WebSocket; ändert nichts |
  | `control` (Steuern, die Vorgabe) | zusätzlich das Gerät bedienen: dosieren, füllen und leeren, Zeitpläne, Sperrzeiten, Pumpeneinstellungen, Uhrzeit, Name, LED, Neustart und die Updates der Update-Quelle. Reicht für Home Assistant |
  | `full` (Alles) | zusätzlich Netzwerk, MQTT, Update-Kanal und tägliche Prüfung, Firmware-Dateien hochladen, den Absturzbericht laden oder löschen und, mit dem Engineering-Schlüssel, den Engineering-Bereich |

  Alles andere bekommt 403 `key_not_allowed`. Was ein Schlüssel darf, lässt sich nicht mehr ändern:
  einen neuen erzeugen und den alten löschen. Schlüssel von vor Firmware 0.1.8 behalten alles, und
  eine Firmware vor 0.1.8 kennt die Stufen nicht: Nach dem Zurückgehen auf eine solche darf jeder
  Schlüssel alles.
- **Fehlversuche:** 5 frei, danach Wartezeit pro IP ab 1 s, verdoppelt bis 300 s. Eine IP wird
  erst nach 1 h Ruhe vergessen; sind alle 8 Plätze belegt, teilen sich weitere IPs eine
  gemeinsame Wartezeit (viele Adressen bremsen sich gegenseitig aus).
- **Passwort vergessen:** Taster 3 s halten → Setup-WLAN. Darüber verbunden kann `/login`
  mit dem Geräte-Passwort ein neues Admin-Passwort setzen. Einstellungen, Zeitpläne und
  Kalibrierung bleiben erhalten.
- **Engineering** (nur Hersteller): in der Fußzeile der Weboberfläche 7× auf die
  Firmware-Version tippen, Schlüssel pro Gerät aus dem Geräte-Geheimnis abgeleitet
  (`tools/ap_password.py --engineering`). Gilt für die angemeldete Sitzung und sperrt 15 min nach
  der letzten Engineering-Anfrage. Mit einem API-Schlüssel, der alles darf, öffnet ihn der Header
  `X-Engineering-Key` für diese eine Anfrage. Die Weboberfläche sperrt beim Start eine
  Freischaltung, die nicht aus demselben Browser-Tab stammt – ein geschlossener Tab bleibt damit
  gesperrt.

Browser-Seiten ohne Anmeldung leiten auf die Anmeldung um (`login?next=…`), API-Aufrufe antworten
mit 401 `unauthorized`, 403 `key_not_allowed` oder 403 `engineering_locked`.

Die Seiten nennen jede Adresse relativ zur Startseite (`api/v1/…`, `ui/…`, `login`), und auch die
Weiterleitungen des Geräts sind relativ. So funktioniert die Weboberfläche auch hinter einem Pfad
eines Proxys, etwa wenn Home Assistant sie auf Wunsch in seiner Seitenleiste zeigt
(`/api/lg_aquatic_life/ui/<id>/`). `next` ist eine Seite dieses Geräts relativ zur Startseite
(`setup`, `#/pump/3`); die Anmeldung folgt ihm nur zu Seiten unter ihrer eigenen Startseite.

Ändernde Anfragen (alles außer GET) aus dem Browser nimmt das Gerät nur von seinen eigenen
Seiten an (Origin = Host, sonst 403 `forbidden_origin`), auch Anmelden, Abmelden,
Passwortwechsel, API-Schlüssel und Engineering-Freischaltung. Das schützt zusätzlich zum
`SameSite=Lax`-Cookie (von einer anderen Seite aus nur beim Öffnen einer Seite gesendet, damit
ein Link oder die eingetippte Adresse funktioniert; mit `Strict` ließ Safari es dann weg und die
Seite fiel auf die Anmeldung zurück) vor anderen Geräten unter derselben Heim-Domain. Clients ohne
Origin-Header (Home Assistant, Apps, Skripte) sind nicht betroffen.

Alle Seiten haben eine Content Security Policy: Der Browser führt nur die Skriptdateien des Geräts
aus und die Skripte, die in den Seiten stehen; die erkennt er an ihrem Hash (`tools/csp.py` des Core
berechnet ihn beim Bauen). Text von außen, z. B. der Name eines WLANs, kann kein Skript mitbringen,
selbst wenn eine Seite ihn ungeschützt anzeigen würde. Attribute mit Code (`onclick="…"`)
funktionieren in der Weboberfläche deshalb nicht. Andere Webseiten dürfen die Seiten in einem Frame
zeigen, wie es Home Assistant tut.

Im Werkszustand (`setup_completed = false`) ist das Setup-WLAN immer an und `/` führt
zur [Ersteinrichtung](#ersteinrichtung-m4). Bis zum Abschluss erreicht ein angemeldeter Browser
nur die Einrichtung selbst: Assistent, Anmeldung, Netzwerk, Uhrzeit, Sprache, Systeminfo,
Wartungsseite und Firmware-Updates. Alles andere – Pumpen, Zeitpläne, Verlauf, Backup, MQTT,
Engineering, Weboberfläche und ihr WebSocket, neue API-Schlüssel – antwortet 409
`setup_required` (Seiten: Weiterleitung auf `/setup`). Ohne eigenes Passwort und abgeschlossene
Einrichtung kommt also niemand an die Pumpen; für einen Testlauf vor dem Versand das Gerät
einrichten und danach zurücksetzen.

## Ersteinrichtung (M4)

1. Mit dem Setup-WLAN `LG-Aquatic-Life-Setup-XXXX` verbinden (Passwort vom Etikett).
   Das **Captive Portal** öffnet die Einrichtung auf Handy und Laptop meist von selbst;
   sonst `http://192.168.4.1/` aufrufen.
2. Die Seite **`/setup`** führt durch fünf Schritte. Die ersten beiden brauchen keine
   Anmeldung: Sprache → eigenes Admin-Passwort, gesetzt mit dem Geräte-Passwort vom Etikett
   (`auth/claim`, speichert auch die Sprache). Dann geht der Browser auf `/login` und meldet sich
   einmal mit dem neuen Passwort an (Benutzer „admin“ – der Passwort-Manager kann es hier
   speichern); danach geht der Assistent weiter mit Netzwerk (LAN-Status, WLAN suchen, testen,
   speichern) → Zeitzone, NTP-Server, ggf. Uhrzeit vom Browser → Abschluss. Eine abgebrochene
   Einrichtung geht nach dem Anmelden beim Netzwerk-Schritt weiter.
3. **Abschließen** geht erst mit Admin-Passwort und verbundenem LAN oder WLAN. Die Seite
   zeigt die neuen Adressen (`http://lgal-doser-xxxx.local/` und IP); 20 s später schaltet
   das Setup-WLAN ab.

| Thema | Verhalten |
|---|---|
| Captive Portal | DNS-Server auf dem Setup-WLAN beantwortet jeden Namen (A) mit `192.168.4.1`, andere Typen leer. Unbekannte Seiten leiten Setup-WLAN-Clients auf `http://192.168.4.1/` um. LAN/WLAN-Clients bekommen ein normales 404. |
| Wiederholen | `/setup` bleibt nach dem Abschluss erreichbar (Link auf der Wartungsseite), schaltet das Setup-WLAN dann aber nicht erneut ein. |
| Werkseinstellungen | Taster 10 s, Wartungsseite (Admin-Passwort erneut eingeben) oder Engineering-Menü löscht alles (siehe [Taster und LED](#taster-und-led)) → Ersteinrichtung beginnt von vorn. |

## Netzwerk (M4)

In der Weboberfläche unter **Einstellungen → Netzwerk** (Status für alle, Einstellungen, WLAN-Suche und Verbindungstest in der Profi-Ansicht).

| Thema | Verhalten |
|---|---|
| Schnittstelle | `auto` (Standard): LAN hat Vorrang. Ist das LAN 30 s ohne Adresse (Kabel weg, kein DHCP), startet der WLAN-Client; sobald das LAN wieder eine Adresse hat, geht das WLAN-Funkmodul aus. `lan`: nur LAN, WLAN bleibt aus. `wlan`: nur WLAN, Ethernet wird abgeschaltet. |
| Adressen | LAN und WLAN getrennt: DHCP oder fest (IP, Maske /8–/30, Gateway, DNS 1/2). Die DNS-Server folgen der aktiven Schnittstelle. |
| IPv6 | Nicht verwendet, das Gerät hat nur IPv4-Adressen. Viele Programme fragen beim `.local`-Namen auch nach der IPv6-Adresse; das Gerät antwortet sofort, dass es keine gibt, sonst würden manche Browser 5 s warten. Eine interne Adresse (`fe80::…`) wäre keine Lösung: Sie gilt nur zusammen mit dem Netzwerkanschluss, über den gesendet werden soll. Home Assistant kann an sie geraten, verliert diese Angabe und erreicht das Gerät nicht. Die mDNS-Komponente von Espressif kann diese Antwort noch nicht geben, deshalb ergänzt sie der Kern beim Bauen, bis Espressif sie veröffentlicht hat (`components/lgal_core/patches/mdns.cmake`). |
| WLAN | WPA2 oder neuer (Passwort 8–63 Zeichen) oder offen. Wiederverbindung mit Wartezeit 2 s, verdoppelt bis 60 s. Kein Stromsparen (das Gerät hängt am Netz): Der Funk bleibt wach, Antworten warten also nicht bis zu einem Beacon-Intervall (~100 ms). |
| Übernahme | Gespeichert sofort (NVS `net`), angewendet 1 s nach der Antwort – sonst erreicht die Antwort bei einer neuen IP den Browser nicht mehr. |
| Verbindungstest | Prüft SSID/Passwort/Adressen ohne zu speichern (max. 25 s); danach gelten wieder die gespeicherten Einstellungen. |
| Ausgesperrt? | Taster 3 s → Setup-WLAN, dort `http://192.168.4.1/` öffnen, anmelden und unter Einstellungen → Netzwerk (Profi-Ansicht) ändern. Das Setup-WLAN läuft parallel zum WLAN-Client. |

Einstellungen (`PUT /api/v1/net/settings`; fehlende Felder bleiben, leere Adresse = keine):

```json
{"mode": "auto",
 "lan":  {"dhcp": false, "ip": "192.168.1.50", "netmask": "255.255.255.0",
          "gateway": "192.168.1.1", "dns1": "192.168.1.1", "dns2": ""},
 "wlan": {"ssid": "Riff", "password": "…", "dhcp": true}}
```

Das WLAN-Passwort wird nie zurückgegeben (`"password_set": true`); ohne `password` bleibt das
gespeicherte. Fehler: 400 `invalid_param` mit `field` (z. B. `lan.gateway`), 400
`wlan_not_configured` für `wlan` ohne SSID.

## WebSocket (M4)

**`/api/v1/ws`** für Echtzeit-Werte, das Füllen und das Leeren. Anmeldung wie bei der REST-API
(Sitzungs-Cookie oder API-Schlüssel-Header). Ein API-Schlüssel, der nur liest, bekommt die
Live-Werte und darf pingen; jede andere Nachricht wird mit `key_not_allowed` beantwortet.
Nachrichten sind JSON-Textframes.

| Thema | Verhalten |
|---|---|
| Status-Push | `{"type":"status","seq","utc","time_valid","pumps":[…]}` direkt nach dem Verbinden, bei jeder Änderung (geprüft alle 250 ms) und mindestens alle 10 s. Pro Pumpe nur die Live-Werte: Tätigkeit, Phase, Fortschritt (`done_ml`, `target_ml`, `rpm`, `prime_s`), Behälter, Tagesmenge, letzter Lauf. Alles andere liefert `GET /api/v1/pumps`. Ein Client, der keine Daten mehr abnimmt (Handy gesperrt, VPN weg), wird getrennt, sobald ein Push 2 s auf Platz in seinem Sendepuffer wartet; die Pushes laufen im Webserver, ein längeres Warten hielte jede Anfrage auf. Die Verbindung wird dabei zurückgesetzt (`SO_LINGER` 0) statt ordentlich geschlossen, damit ihre ungesendeten Frames keinen RAM belegen, während das Gerät sie minutenlang an einen schlafenden Client wiederholen würde. |
| Anfragen | `{"type":"…","id"?:n,…}` → Antwort mit gleichem `type`/`id`, `"ok"` und bei Fehler `"error"` (Code). `{"type":"ping"}` zum Testen. Gehen dem Gerät die Sockets (20) aus, schließt es die Verbindung mit dem ältesten Verkehr; ein zugestellter Status-Push zählt mit, Live-Verbindungen bleiben also offen und ruhende Browser-Verbindungen gehen zuerst. Die Weboberfläche pingt trotzdem etwa alle 30 s. |
| Füllen, Leeren | `{"type":"prime","pump":1,"action":"start\|beat\|stop"}` füllt den Schlauch, `{"type":"drain",…}` leert ihn rückwärts, dieselben Felder, beide mit der Geschwindigkeit der Pumpe (ein `tier` wird mit `invalid_param` abgelehnt). Beim Halten alle 150 ms `beat`; `beat` und `stop` wirken nur auf die eigene Tätigkeit (sonst `not_priming` bzw. `not_draining`). Bricht die Verbindung ab, stoppt die Pumpe sofort (zusätzlich nach `prime_heartbeat_ms` ohne Heartbeat). |
| Sicherheit | Browser nur von den eigenen Seiten (Origin = Host, sonst 403 `forbidden_origin`). Max. 4 Verbindungen (503 `too_many_clients`). Abmelden, Passwortwechsel oder gelöschter API-Schlüssel beenden die Verbindung (Prüfung alle 5 s und bei jeder Nachricht). |

Die Weboberfläche nutzt den WebSocket für Live-Werte, das Füllen und das Leeren und fällt
ohne ihn auf Abfragen und REST zurück.

## Weboberfläche (M5)

`http://lgal-doser-xxxx.local/` öffnet die Oberfläche (Anmeldung wie unter [Zugang](#zugang)).
Sie besteht aus zwei Teilen:

- Der **Rahmen**, auf jedem LG-Aquatic-Life-Gerät gleich, kommt aus dem
  [Core](https://github.com/ssiergl/lgal-core/blob/main/README.de.md#weboberfläche)
  (`components/lgal_core/www/ui/`): Kopf, Menü und Sprachen, die Seiten für Einstellungen und
  Wartung und der Zugang zum Engineering-Bereich mit dem Firmware-Update dort.
- Die **Seiten des Dosers** liegen in `components/webui/www/`: Übersicht, Pumpen mit ihren
  Zeitplänen, Verlauf, die Sperrzeiten in den Einstellungen und die übrigen Abschnitte des
  Engineering-Bereichs mit der Datensicherung. `app.js` übergibt sie dem Rahmen, `lib/data.js`
  fügt die Pumpen zu den Daten hinzu, die er lädt, und `lib/texts.js` ersetzt die Texte des Core,
  die beim Doser mehr sagen, z. B. dass ein Update die Pumpen sperrt.

Beide sind in die Firmware eingebettet: Der Core komprimiert sie beim Build mit gzip
(`CONFIG_LGAL_WEB_UI_DIR` nennt den Ordner des Dosers), zusammen mit dem Logo und dem gemeinsamen
Design aus `brand/` (≈ 370 KB mit allen Sprachen und den Lizenztexten). Mit der Firmware werden sie
per OTA aktualisiert – Oberfläche und API passen so immer zusammen, und der Rollback gilt auch für
die Oberfläche. Preact und htm liegen unverändert in `components/lgal_core/www/ui/vendor/`
(Versionen und Prüfsummen dort im README); einen Node-Build gibt es nicht, `idf.py build` reicht.

Das Aussehen, das alle LG-Aquatic-Life-Geräte teilen, kommt aus dem Marken-Repository
(`brand/web/`, GPL): `lgal.css` (Farb-Tokens beider Designs, Karten, Buttons, Formulare, Schalter,
Dialoge, Kopfleiste, Hintergrund; ausgeliefert als `/ui/lgal.css`), `reef.js` (Hintergrund-Riff,
`/ui/lib/reef.js`) und `flags.js` (Flaggen und Sprachauswahl, `/flags.js`). Die Stile des Rahmens
und seiner Seiten folgen in `/ui/core/style.css`, zuletzt `www/style.css` mit dem, was dem Doser
gehört (Pumpenfarben, Übersicht, Pumpenseiten, …); Anmelde- und Einrichtungsseite brauchen nur
`lgal.css`. Gemeinsame Stile werden im Marken-Repository oder im Core geändert, hier nie
überschrieben.

| Thema | Verhalten |
|---|---|
| Seiten | Übersicht, Pumpe (Detail mit Zeitplan), Verlauf, Einstellungen, Wartung (`/#/maintenance`, aus den Einstellungen). Adressen als Hash-Routen, z. B. `/#/pump/3` oder `/#/history/3` (Ereignisse vorgefiltert auf Pumpe 3); alte Links `/#/schedule/3` öffnen die Pumpe. |
| Übersicht | Zwei Ansichten: ab 940 px Breite (Desktop, Tablet quer) zwei Spalten, die fünfte Karte gleich breit unten links; darunter eine Spalte (Mobil, Tabs als Leiste unten), auf sehr schmalen Handys brechen lange Werte um. Pro Pumpe: Behälter-Grafik mit Füllstand (Rand gelb, wenn er weniger Tage reicht als die Warnschwelle, Standard 7, rot unter der Alarmschwelle, Standard 4; beide Schwellen pro Pumpe einstellbar, gestrichelt ohne Behälter-Erfassung), heute dosiert / geplant (bei Boost türkis inkl. Boost-Anteil der heutigen Dosen), Reichweite in vollen Tagen, abgerundet (aus dem Zeitplan; „< 1 Tag“ bei weniger als einem Tag, „0 Tage“ bei 0 ml), Behältermengen mit 2 Nachkommastellen, darunter der Restinhalt oder „Leer“ mit der seitdem dosierten (bei Pause ausgelassenen) Menge, nächste Dosis (mit Boost hervorgehoben), laufende Dosierung. Neben dem Status nur kleine Icon-Badges mit Anzahl für Fehler und Warnungen sowie ein Boost-Icon (Text als Tooltip), damit alle Karten gleich hoch bleiben; die Texte (Treiberfehler im letzten Lauf, Behälter fast leer oder leer – nur einer von beiden, Kalibrierung fehlt oder ist zu alt, Tageslimit, Schlauch, Sperrzeit, ausgelassene Dosen) stehen in der Pumpenansicht. |
| Pumpe | Behälter-Karte als Übersicht, bei allen Pumpen gleich groß, darunter je eine Karte für Alarme (rot) und Warnungen (gelb) mit den Texten der Übersichts-Badges, nur wenn es welche gibt: große Behälter-Grafik, heute dosiert / geplant, Reichweite, nächste Dosis (mit Boost-Anteil; darunter „inkl. Boost (+x ml je Dosis)“ in Türkis), dazu „Nachgefüllt“ und „Ändern“ (Größe 0 = ohne Erfassung); solange der Behälter leer ist „Leer · seitdem … ml dosiert“ mit Menge und Dosen wie in der Übersicht (ab 255 Dosen „255+“, da das Gerät nicht weiter zählt), und nach dem Nachfüllen mit einer Menge seit leer die Frage, ob sie als Boost nachgeholt wird (in der Einheit der Boost-Karte: bei einem Plan, der jeden Tag läuft, über so viele Tage, dass jeder höchstens die Tagesmenge des Plans dazubekommt, mindestens bis zur nächsten Dosis, sonst über so viele Dosen, dass jede höchstens eine normale Dosis dazubekommt; „Anpassen…“ füllt die Boost-Karte, ein laufender Boost wird ersetzt und sein Rest eingerechnet); jetzt dosieren mit Fortschritt und Stopp (Sperrzeit: Meldung mit Ende bzw. „startet danach“), Kalibrier-Assistent (Start-Dialog fragt, ob der Schlauch gefüllt ist, und füllt ihn per Halten direkt dort – WebSocket mit Totmann, sonst REST; in Einfach die einzige Stelle zum Füllen, damit nichts aus Versehen läuft → Messbecher → gemessene Menge übernehmen oder verwerfen), Verbrauch (Tageslimit, letzter Lauf, gesamt, Pumpenschlauch-Stunden; nur in Profi „Halten zum Füllen“, „Halten zum Leeren“ (rückwärts in den Behälter) und „Pumpenschlauch getauscht“ – nach einem neuen Pumpenschlauch steht „Neuer Pumpenschlauch – neu kalibrieren“ als Warnung an der Pumpe, bis sie kalibriert ist). „Pumpenschlauch“ ist der verschleißende Schlauch im Pumpenkopf, „Schlauch“ allein die ganze Leitung (Füllen, Leeren, Kalibrieren) und Einstellungen. Name, Betrieb (automatisch / nur manuell / aus), Kalibrier-Erinnerung (aus, 3, 6, 9 oder 12 Monate, Standard 3) und, mit Behälter-Erfassung, was bei leerem Behälter passiert (weiter dosieren, Standard, oder pausieren) für alle; Geschwindigkeit beim Dosieren, Zielmenge der Kalibrierung und Feintuning nur in Profi. Das Einstellungsformular übernimmt Änderungen von anderer Stelle (anderer Browser, Home Assistant) in den Feldern, die gerade nicht bearbeitet sind, und beim Speichern gehen nur die bearbeiteten ans Gerät. Einfach zeigt aktive Profi-Werte als Hinweis. |
| Zeitplan | Karte im Pumpen-Detail: die Dosen von heute auf einer 24-h-Leiste mit aktueller Uhrzeit, darunter der Plan – genau einer pro Pumpe. **Einfach:** Tagesmenge in N Dosen zwischen zwei Uhrzeiten, täglich, mit Vorschau der Uhrzeiten; ein in Profi angelegter Plan wird nur zusammengefasst und bleibt aktiv (bearbeiten in Profi oder durch einfachen Plan ersetzen). **Profi:** Planart „Verteilt“ (Tagesmenge in N Dosen) oder „Einzelzeiten“ (bis 24 Uhrzeiten mit eigener Menge), täglich / Wochentage / alle N Tage, sowie das Verhalten nach Stromausfall. Ob der Plan läuft, bestimmt der Betrieb der Pumpe (automatisch / nur manuell). Die Leiste zeigt ungespeicherte Änderungen sofort; Raster-, Tageslimit- und Sperrzeit-Konflikte werden mit Uhrzeit bzw. Pumpen und Uhrzeiten gemeldet. In Profi: ein Hinweis, solange eine Pumpe mit Zeitplan kein Tageslimit hat; „Limit vorschlagen“ trägt das Doppelte der geplanten Tagesmenge in die Einstellungen der Pumpe ein, dort lässt es sich ändern oder speichern. Ebenfalls in Profi: Zeitplan der Pumpe als JSON-Datei exportieren und (auch auf eine andere Pumpe) importieren; das Gerät prüft den importierten Plan wie einen bearbeiteten. |
| Verlauf | Für alle: dosierte Menge pro Tag als kleines Diagramm je Pumpe (7, 14 oder 30 Tage oder mit zwei Datumsfeldern ein beliebiger Zeitraum, so weit zurück, wie der Verlauf aufbewahrt wird), wahlweise Balken (Standard) oder Linie (im Browser gemerkt), mit beschrifteten Achsen (ml; Wochentage bzw. Datum, „heute“ immer beschriftet); Zeigen oder Tippen nennt Tag, Menge, Anzahl Dosen und ausgelassene Dosen (Punkt unter der Achse), dazu eine Tabellenansicht. Nur Profi: Ereignisliste (Dosen, ausgelassene Dosen, Füllen, Leeren, Kalibrierung, Behälter, Pumpenschlauch, Alarme) mit Filter nach Pumpe, Art und Zeitraum (dieselbe Auswahl), „Mehr laden“ und CSV-Export. Das Pumpen-Detail verlinkt unter „Verbrauch“ auf den Verlauf der Pumpe. |
| Boost | Karte im Pumpen-Detail (Einfach und Profi): Zusatzmenge über 1–30 Tage oder über die nächsten 1–100 geplanten Dosen (endet mit der letzten davon). Die Einheit folgt dem Plan: Tage bei einem Plan, der jeden Tag läuft (täglich, alle sieben Wochentage, alle 1 Tage), sonst Dosen, denn über Tage landet ein Boost auf den wenigen Dosistagen dazwischen; Profi kann umschalten. Vor dem Start zählt das Gerät die Dosen des Zeitraums (`GET /api/v1/pumps/boost`), und die Vorschau nennt sie mit dem Anteil jeder Dosis und dem Ende („36 Dosen bis Mo. 14:05 · ≈ 0,17 ml zusätzlich je Dosis“, über Dosen „≈ 0,50 ml zusätzlich je Dosis · bis …“); liegt nur eine Dosis im Zeitraum, warnt sie, dass diese alles bekommt, ein Zeitraum ohne Dosen lässt sich nicht starten. Hinweis bei fehlendem Zeitplan oder wenn der stärkste Tag (ein Dosistag des Plans plus der Anteil seiner Dosen) das Tageslimit überschreiten würde, mit der Menge des Boosts, die etwa hineinpasst; ein laufender Boost, den das Limit kürzt, sagt das. Steht der Betrieb nicht auf automatisch, sagt die Karte nur das in einer Zeile („Die Pumpe ist aus – kein Boost möglich.“); ein laufender Boost ruht dann, lässt sich aber beenden. Ein laufender Boost zeigt Rest, Fortschritt, Ende (Tag und Uhrzeit) sowie die noch offenen Dosen mit ihrem Anteil und lässt sich beenden; Übersicht und Kopfzeile zeigen ihn ebenfalls. |
| Sperrzeiten | Nur Profi, in den Einstellungen: Pumpenpaare mit Mindestabstand in Minuten (bis 10 Regeln) und ob eine manuelle Dosis in der Sperrzeit abgelehnt wird oder wartet. Das Gerät prüft beim Speichern alle Zeitpläne gegen die Regeln und meldet Kollisionen. |
| Uhrzeit | In den Einstellungen: Gerätezeit und Quelle (Zeitserver, Uhrenmodul, von Hand), Warnung bei mehr als 2 min Abweichung zum Browser, stummem Uhrenmodul oder verlorener Uhrzeit (Pufferbatterie), „Uhrzeit von diesem Browser übernehmen“. Zeitzone (Liste wie im Einrichtungsassistenten oder POSIX-Angabe, Vorschlag aus dem Browser) für alle; Zeitserver (NTP) und letzter Abgleich nur in Profi; Datum und Uhrzeit von Hand (Profi) nur ohne Zeitserver – mit Zeitserver stellt das Gerät die Uhr selbst. |
| Status-LED | In den Einstellungen für alle: was die LED gerade zeigt, die Bedeutung der Farben und der Nachtmodus (Zeitfenster, Bereit-Licht nachts aus / 10 / 25 / 50 %). |
| Netzwerk | In den Einstellungen: Status (aktive Schnittstelle, LAN- und WLAN-Adresse, Signal, Setup-WLAN, Countdown bis zum WLAN-Ersatz) für alle. Nur Profi: Schnittstelle (automatisch / nur LAN / nur WLAN), DHCP oder feste Adressen je Schnittstelle (vorbelegt mit den aktuellen), WLAN-Suche, Passwort, Verbindungstest und Speichern; ändert sich die feste LAN-Adresse, nennt die Seite die neue. Ein Gerät im WLAN verlässt für den Test sein Netz: Die Seite sagt das vorher, wartet dann, bis das Gerät zurück ist, und zeigt das Ergebnis. |
| MQTT | In den Einstellungen: Verbindungsstatus mit letztem Fehler (Hostname, nicht erreichbar, TLS, Anmeldung) für alle. Nur Profi: Broker und Port, Verschlüsselung (keine / TLS mit öffentlichem Zertifikat / TLS mit eigenem CA-Zertifikat inkl. Hochladen, Ersetzen, Entfernen), Benutzer und Passwort, Basis-Topic, Home-Assistant-Erkennung mit Präfix, „Steuerung über MQTT erlauben“ mit Warnhinweis und die Liste der Topics. Siehe [MQTT / Home Assistant](#mqtt--home-assistant-m6). |
| Anmeldung | In den Einstellungen: Passwort ändern (bzw. erstmals festlegen) und Abmelden für alle; API-Schlüssel (Liste, erzeugen mit Auswahl, was der Schlüssel darf, einmaliger Anzeige und Kopieren, löschen) nur in Profi. `/login` bleibt für Anmeldung und Passwort vergessen. |
| Wartung | Firmware-Version, Erstellungsdatum, Adresse, Laufzeit und Hinweis nach einem Rollback für alle; nur mit [Update-Quelle](#ota-update) die Karte „Updates“: installierte und verfügbare Version (Badge „Aktuell“ / „Neu: x.y.z“), Zeit der letzten Prüfung, Link „Was ist neu“, „Nach Updates suchen“, „x.y.z installieren“ mit Rückfrage und Fortschritt, Schalter „Täglich prüfen“, nur Profi: Update-Kanal Stabil/Beta (Beta mit Warnung, danach Badge „Beta“ und Hinweis in jeder Ansicht); Firmware-Update per `.bin`-Upload mit Fortschritt (gesperrt, solange eine Pumpe läuft), danach wartet die Seite auf den Neustart und lädt neu; Neustart mit Rückfrage; Werkseinstellungen mit erneuter Eingabe des Admin-Passworts; Lizenzen (GPLv3 und Fremdsoftware). Nur Profi: Warnung, solange http für Updates erlaubt ist, Speicherplatz und OTA-Zustand, MAC, letzter Neustart-Grund, Speicher, Log und Absturzbericht (laden, löschen). |
| Ansicht | **Einfach** / **Profi**, gespeichert pro Browser. Nur in Profi: detaillierte Zeitpläne, Pumpen-Feintuning (Stufe, Rückzug, Tageslimit), Regeln zwischen Pumpen (Sperrzeiten, Vormerken, Stromausfall) sowie Netzwerk- und MQTT-Einstellungen, Zeitserver und API-Schlüssel. In Profi Eingestelltes bleibt in Einfach aktiv. |
| Live-Werte | Per WebSocket; ohne Verbindung fragt die Seite jede Sekunde ab. Antwortet das Gerät nicht, endet eine Abfrage nach 20 s mit „Keine Verbindung zum Gerät“, eine Änderung nach 60 s, und die Seite fragt erst wieder, wenn die letzte Antwort da oder ihre Zeit um ist. |
| Gerät | In den Einstellungen: Gerätename (bis 32 Bytes, z. B. „Riffbecken“) für Kopfzeile, Home Assistant und mDNS-Dienst. Der Hostname folgt daraus (Kleinbuchstaben, Umlaute als ae/oe/ue/ss, sonst „-“, z. B. `riffbecken.local`); nur Profi: eigener Hostname (a–z, 0–9, „-“, bis 32 Zeichen). Ohne Namen bleibt `lgal-doser-xxxx`. mDNS übernimmt den Namen sofort, der Router nach der nächsten Adressvergabe. MQTT-Topics und Home-Assistant-IDs bleiben, bis man in der MQTT-Karte „Topics auf den Gerätenamen umziehen“ drückt. |
| Darstellung | Dunkel, hell oder wie das System; Sprache wie auf allen Geräteseiten; Zeitformat 24 Stunden (Standard) oder 12 Stunden mit AM/PM für alle angezeigten Uhrzeiten (im Browser gemerkt; Eingabefelder für Uhrzeiten folgen dem Browser). Im Hintergrund ein Korallenriff in drei Tiefen, das `reef.js` aus dem Marken-Repository beim Laden aus einem festen Startwert zeichnet (gleiches Bild bei jedem Aufruf, ≈ 3 KB statt ≈ 130 KB SVG); Seegras wiegt sich, Luftblasen steigen auf – aus bei „Bewegung reduzieren“. |
| Service | 7× schnell auf die Firmware-Version im Fuß klicken → Dialog für den Engineering-Schlüssel, danach direkt das [Engineering-Menü](#engineering-menü-m6) (ist der Bereich schon freigeschaltet, sofort). Dort liegen auch die [Datensicherung](#datensicherung-m6) und „Jetzt sperren“. |
| Notfall | `/recovery` bleibt als schlichte Wartungsseite ohne die Skripte der Weboberfläche (Geräteinfo, Firmware-Upload, Neustart, Log, Links auf Weboberfläche und Einrichtung; das gemeinsame Design ohne Logo, Riff und Animation) für den Fall, dass die Oberfläche nicht lädt. Sie ist bewusst nirgends verlinkt: Adresse von Hand eingeben, z. B. `http://lgal-doser-xxxx.local/recovery` (Hinweis gehört in die Bedienungsanleitung). |
| Dateien | `/ui/…` ohne Anmeldung (nur Programmcode, keine Gerätedaten), ETag und `no-cache`. |

### Mock-Server (ohne Gerät)

`tools/mock/` simuliert den Doser für die Weboberfläche – nur Python-Standardbibliothek, nur
`localhost`:

```bash
python3 tools/mock/doser.py
```

Danach `http://localhost:8767/` öffnen (optional: ein anderer Port als Argument). Die Seiten kommen
direkt aus `components/webui/www/` und `components/lgal_core/www/`, mit den Sicherheits-Headern der
Firmware; nach einer Änderung reicht Neuladen. REST-API und WebSocket laufen mit Zustand im Speicher.
Der Mock des Core (`components/lgal_core/tools/mock/`) spielt Netzwerk, Anmeldung, Uhrzeit, MQTT und
Updates, dazu Einrichtungsassistent (`/setup`), Anmeldeseite und Notfallseite (`/recovery`). Der Doser
ergänzt seinen Teil: Pumpen mit Dosieren, Füllen und Leeren (Totmann) und Kalibrieren, Zeitpläne,
Verlauf, Datensicherung und Engineering-Menü. Testwerte: Admin-Passwort `test-admin-pw`,
Engineering-Schlüssel `test-eng-key`. Er startet angemeldet; nach dem Abmelden sperrt er wie das Gerät:
Seiten leiten zur Anmeldung um, API-Aufrufe antworten 401; nach fünf falschen Passwörtern wartet die
Anmeldung 1, 2, 4 … s (429). Eine Adresse, die er nicht kennt, beantwortet er mit 404 und dem Header
`X-Mock-No-Route`; so findet der Vertragstest (siehe Prüfungen) Firmware-Routen, die dem Mock fehlen.
Der Zustand geht beim Beenden verloren.

Die Umgebung bestimmt den Zustand beim Start, `components/lgal_core/tools/mock/server.py` nennt alle
Einstellungen. `MOCK_FACTORY=1` startet im Werkszustand; `MOCK_BOARD_REV=1.1` simuliert Platine v1.1
mit 24-V-Messung, `MOCK_SUPPLY=<Volt>` deren Versorgung (Standard 24.1; unter 20 V antworten Dosierungen
`supply_low`, unter 12 V `supply_missing`). `MOCK_STRICT_AUTH=1` meldet wie die Firmware pro Client an
(Sitzungs-Cookie oder API-Schlüssel, auch `X-Engineering-Key`) statt mit einem gemeinsamen Zustand und
startet abgemeldet; die End-to-End-Tests und die des Abnahmeskripts nutzen das.
`MOCK_PREFIX=/proxy/d1/` liefert die Seiten nur unter diesem Pfad, wie hinter einem Proxy (Home
Assistant); jede andere Adresse antwortet 404. `MOCK_DEMO=1` ist ein aufgeräumtes Gerät für die Bilder
der Anleitungen (`tests/e2e/screenshots.config.js`): fünf eingerichtete und kalibrierte Pumpen, kein
Fehler. Im laufenden Mock zieht `curl -X POST 'http://localhost:8767/mock/motor?open=3'` den Motor von
Pumpe 3 ab, sodass ihre Dosen mit einem Fehler enden; `open=0` steckt alle Motoren wieder an.

## OTA-Update

In der Weboberfläche unter Wartung, über die Notfallseite (`/recovery`) per Datei-Upload oder per Skript:

```bash
python3 tools/ota_upload.py lgal-doser-xxxx.local          # fragt nach dem Admin-Passwort
python3 tools/ota_upload.py lgal-doser-xxxx.local --key    # fragt nach einem API-Schlüssel
```

Anmeldung: Was man eintippt, ist nicht zu sehen. Für Skripte nimmt das Werkzeug `LGAL_API_KEY` oder
`LGAL_PASSWORD` aus der Umgebung; ein Wert direkt hinter `--key` oder `--password` geht auch, bleibt
aber in der Shell-Historie stehen. Der API-Schlüssel muss einer sein, der alles darf. Ein neues Gerät
braucht zuerst sein Admin-Passwort aus der Einrichtung (Schritte 1 und 2); ab dann gehen Updates,
auch bevor die restliche Einrichtung erledigt ist. Mit Passwort meldet sich das Skript nach dem
Neustart selbst wieder an.

Ablauf und Schutz:
- Das Image wird vor dem Schreiben geprüft (ESP32-S3, Projektname `lgal_doser`, Flash-Größe, Board) und
  nach dem Schreiben per Hash verifiziert.
- Das neue Image startet als `PENDING_VERIFY` und wird nach 60 s stabiler Laufzeit als gültig
  markiert, sobald Motorsteuerung, Dosier-Engine und Scheduler laufen und der Webserver erreichbar
  ist (LAN, WLAN oder Setup-WLAN). Ist er es noch nicht (Router startet neu, WLAN verbindet noch),
  prüft das Gerät 5 min lang alle 10 s erneut. Ob die Pumpentreiber antworten, zählt nicht: Das
  hängt von der Hardware ab und ist ein eigener Alarm.
- Bis dahin liegt im anderen Slot die Firmware für den Weg zurück; ein weiteres Update wird deshalb
  abgelehnt (409 `ota_unconfirmed`, „Das letzte Update wird noch geprüft“).
- Absturz, Watchdog oder Stromausfall vorher, oder die Prüfung schlägt nach diesen 5 min immer noch
  fehl: automatischer **Rollback** auf die vorherige Firmware. Ein Neustart, den der Benutzer in
  dieser Zeit auslöst (Oberfläche, API, Werkseinstellungen), ist kein Fehler: Das Image wird wieder
  als neu markiert und nach dem Neustart noch einmal geprüft. Neustarts, die die Firmware selbst
  auslöst (24 V wieder da), nicht, damit eine Firmware, die immer wieder neu startet, trotzdem
  zurückrollt.
- Ab dem Moment, in dem ein Update angenommen ist, startet keine Dosis mehr: Eine manuelle bekommt
  409 `locked`, eine geplante wartet (höchstens `max_delay_min`). Die Pumpentreiber werden für die
  Dauer des Updates abgeschaltet. Ebenso bei einem Rollback nach einer fehlgeschlagenen Prüfung: Die
  Pumpen arbeiten dann, deshalb darf erst zu Ende gehen, was läuft (höchstens 10 min), bevor das
  Gerät neu startet.

**Update-Quelle:** Eine feste Adresse für das Release-Manifest, z. B.
`https://github.com/<owner>/<repo>/releases/latest/download/manifest.json`. Ab Werk aus
`CONFIG_LGAL_OTA_SOURCE` in `sdkconfig.defaults`: die Releases dieses Repositorys (ein Build aus
einem Fork trägt dort seine eigene Adresse ein, leer = keine Quelle); ändern lässt sie sich nur
im [Engineering-Menü](#engineering-menü-m6). „latest“ überspringt Vorabversionen. Das Manifest nennt die Version und je Board
(`d5v1`, …) und Modulvariante (`N8R8`, `N16R8`, `N32R8`, nach Flash-Größe des Builds) Datei,
SHA-256 und optional Größe:

```json
{"version":"0.2.0","notes":"https://github.com/<owner>/<repo>/releases/tag/v0.2.0",
 "builds":[{"board":"d5v1","variant":"N16R8","url":"lgal_doser-0.1.0-d5v1-N16R8.bin","sha256":"<64 Hex-Zeichen>","size":1234567}]}
```

- `url` absolut oder relativ zur eingestellten Manifest-Adresse (nicht zum Ziel einer Weiterleitung);
  `notes` wird nur als http(s)-Adresse übernommen. Manifest höchstens 4 KB.
- Versionen nach Semantic Versioning, eine Vorabversion (`1.0.0-rc.1`) ist älter als `1.0.0`.
  Angeboten wird nur eine neuere Version als die laufende.
- **Automatisch prüfen** (ab Werk an): etwa 10 min nach dem Start, danach täglich, nach einem
  Fehler stündlich. Das meldet nur – installiert wird nie ohne Auftrag.
- **Kanal:** Solange die Quelle die ab Werk ist, wählt der Admin in der Profi-Ansicht unter
  Wartung → Updates zwischen **Stabil** (ab Werk) und **Beta**: Das Manifest des Beta-Kanals
  (`CONFIG_LGAL_OTA_SOURCE_BETA`, siehe [Release](#release)) bietet auch Vorabversionen an. Der
  Wechsel auf Beta braucht eine Bestätigung mit Warnung; solange Beta an ist, zeigt die Karte
  in jeder Ansicht ein Badge „Beta“ und eine Warnung. Zurück auf Stabil spielt nie eine ältere
  Version ein: Das Gerät behält die Vorabversion, bis eine neuere fertige Version erscheint
  (oder deren Datei hochgeladen wird). Eine eigene Quelle aus dem Engineering-Menü hat keinen
  Kanal; wird eine gesetzt, springt der Kanal auf Stabil zurück.
- Installieren lädt das Manifest noch einmal, dann die Datei des eigenen Boards und der eigenen Variante; stimmen
  SHA-256 oder Größe nicht, wird das Image verworfen, bevor es aktiv wird. Sonst wie beim Upload
  (gesperrt, solange eine Pumpe läuft; Rollback-Schutz).
- Für Quelle und Datei gelten https und die http-Regel wie beim Update von einer Adresse.

**Update von einer Adresse:** Das Gerät lädt die `.bin` selbst herunter, z. B. von einer
Release-Seite – im [Engineering-Menü](#engineering-menü-m6) oder per REST mit Engineering-Freischaltung:

```bash
curl -H "Authorization: Bearer lgal_..." -H "X-Engineering-Key: ..." -d '{"url":"https://example.com/lgal_doser.bin"}' \
     http://lgal-doser-xxxx.local/api/v1/ota/url
```

- Ab Werk nur **https**, das Server-Zertifikat wird gegen die in der Firmware enthaltene Liste
  öffentlicher Zertifizierungsstellen geprüft. Bis zu 5 Weiterleitungen.
- **http** lässt sich im Engineering-Menü erlauben (mit Rückfrage). Solange das
  aktiv ist, zeigt die Wartungsseite (Profi) eine Warnung, und jede http-Adresse wird vor dem Start noch
  einmal bestätigt: über http kann die Firmware unterwegs unbemerkt ausgetauscht werden. Ohne
  diese Erlaubnis wird auch eine Weiterleitung von https auf http abgelehnt.
- Fortschritt und Ergebnis kommen zusätzlich auf `<basis>/ota/state` (MQTT).
- Abgelehnt, solange eine Pumpe läuft (`pump_running`), schon ein Update läuft (`ota_in_progress`)
  oder das letzte noch nicht bestätigt ist (`ota_unconfirmed`); der Download läuft im Hintergrund,
  Prüfung, Neustart und Rollback wie beim Upload.

## Abnahmetest am Gerät

`tools/acceptance.py` prüft ein Gerät im Netz, nach jedem Release Candidate und beim
Hardwaretest. Es liest nur, solange es nicht dosieren oder aktualisieren soll:

```bash
python3 tools/acceptance.py lgal-doser-xxxx.local --snapshot vorher.json    # fragt nach dem Admin-Passwort
python3 tools/acceptance.py lgal-doser-xxxx.local \
    --ota build-d5v1-N16R8/lgal_doser.bin --expect-version 0.1.0-rc.9
python3 tools/acceptance.py lgal-doser-xxxx.local --dose 1:2                # fragt vor dem Dosieren noch einmal
```

- **Zugang:** Jede GET-Route aus den Firmware-Quellen antwortet ohne Anmeldung mit 401 (offen sind
  nur `auth/status` und `system/language`), der WebSocket ebenso; ein falsches Passwort wird
  abgelehnt; eine Änderung oder ein WebSocket von einer fremden Seite bekommt 403; der
  Engineering-Bereich ist gesperrt.
- **Firmware:** Version (`--expect-version`), Update bestätigt (`VALID`; `PENDING_VERIFY` ist eine
  Warnung), kein Rollback, letzter Start kein Absturz (Panic, Watchdog, Brownout), kein
  gespeicherter Absturzbericht, freier Speicher.
- **Gerät:** Uhr und Uhrmodul, Netzwerk, 24-V-Versorgung (Board v1.1), kein laufendes Update; je
  Pumpe Betriebsart, letztes Ergebnis, Kalibrierung und übersprungene Dosen (Warnungen).
- **Hardware** (mit `LGAL_ENG_KEY`): jeder bestückte Treiber antwortet über UART und hat seine
  Register gesetzt, kein Fehler, Treiber in Ruhe aus, Fehlerrate beider UART-Busse, Uhrmodul,
  EEPROM (fehlt es: der I²C-Bus-Scan des letzten Starts aus dem Log), Verlaufsspeicher.
- **Live-Verbindung:** Der WebSocket schickt sofort den Status und beantwortet einen Ping.
- **Einstellungen:** `--snapshot` schreibt sie (Pumpen, Zeitpläne, Sperrzeiten, Netzwerk, MQTT, LED,
  Zeit, Updates, Namen der API-Schlüssel – nur mit dem Passwort, das Gerät nennt seine Schlüssel nur einer Sitzung; mit `LGAL_ENG_KEY` auch die Engineering-Werte und
  Treiber) in eine Datei, `--compare` listet jede Abweichung. `--ota` lädt das Image hoch, wartet
  auf den Neustart, prüft die andere Partition, führt alle Prüfungen erneut aus und vergleicht die
  Einstellungen mit dem Stand davor.
- **Testdosis** (`--dose PUMPE:ML`, bis 50 ml, mehrfach möglich): fragt zuerst nach einem
  Messbecher (`--yes` ohne Nachfrage); geprüft werden Ergebnis und dosierte Menge, die Menge im
  Becher liest du selbst ab.

Das Skript fragt nach dem Admin-Passwort oder nimmt `LGAL_API_KEY` oder `LGAL_PASSWORD` aus der
Umgebung, den Engineering-Schlüssel nur von dort (`LGAL_ENG_KEY`). Für die Prüfungen reicht ein
API-Schlüssel, der nur liest; `--dose` braucht einen zum Steuern, `--ota` und der
Engineering-Schlüssel einen, der alles darf. Damit ein Geheimnis nicht in der Shell-Historie stehen
bleibt, liest man es in die Umgebung ein, statt es in den Befehl zu tippen:

```bash
read -rs LGAL_ENG_KEY && export LGAL_ENG_KEY    # Schlüssel eintippen (er ist nicht zu sehen), dann Enter
```

Exit-Code 0: bestanden (Warnungen erlaubt), 1: eine Prüfung fehlgeschlagen, 2: nicht erreichbar oder
Anmeldung abgelehnt. Der Engineering-Zugang einer Sitzung wird am Ende wieder gesperrt.

## Langzeittest am Gerät

`tools/endurance.py` beobachtet ein Gerät 24 Stunden lang (`--hours`), ohne etwas zu ändern: Die
Pumpen dosieren nach ihren eigenen Zeitplänen, ihre Schläuche müssen also in einem Behälter
enden. Jede Minute (`--interval`) liest es das Gerät, alle 5 Minuten die Pläne des Tages und die
Hardware, und alle 15 Minuten (`--report`) gibt es eine Statuszeile aus; Neustarts, Ausfälle,
Netzwechsel und Treiberprobleme erscheinen sofort. `--log lauf.csv` hält jede Messung fest
(Speicher, Antwortzeit, Netz, Versorgung, WebSocket-Frames, Chiptemperatur). Strg-C beendet den
Lauf vorzeitig und prüft, was bis dahin aufgezeichnet ist. Der Rechner muss den ganzen Lauf wach
bleiben, z. B. auf dem Mac:

```bash
caffeinate -i python3 tools/endurance.py lgal-doser-xxxx.local --log lauf.csv
```

Am Ende prüft es:

- **Lauf:** jede Messung beantwortet (ein Ausfall ab 3 Minuten am Stück schlägt fehl),
  Antwortzeiten, kein Neustart (Laufzeit ging zurück: schlägt fehl, mit Grund des Neustarts),
  kein neuer Core-Dump, die Firmware hat sich nicht geändert.
- **Speicher:** niedrigster freier Speicher, ein Leck (freier Speicher in der letzten Stunde mehr
  als 16 KiB unter der ersten Stunde, ab 3 Stunden Laufzeit), größter freier Block.
- **Uhr und Netzwerk:** durchgehend gültige Zeit, höchstens 10 s Abstand zur Uhr dieses Rechners,
  eine NTP-Synchronisierung (ab 4 Stunden, wenn ein Zeitserver eingestellt ist), durchgehend
  dieselbe Netzwerkschnittstelle, die 24-V-Versorgung (Board v1.1).
- **Live-Verbindung:** ein WebSocket bleibt den ganzen Lauf offen und pingt alle 30 s; Abbrüche
  oder mehr als 30 s ohne Status-Frame sind Warnungen.
- **Dosen:** pro Pumpe im Automatikbetrieb hat jeder Termin, den der Zeitplan im Lauf vorsah
  (außer in den letzten 15 Minuten), seinen Eintrag im Verlauf: ausgeführt (mit Menge; weniger
  als das Ziel ist eine Warnung), übersprungen mit Grund (Warnung), fehlgeschlagen oder fehlend
  (schlägt fehl). Dosen ohne Termin sind Warnungen, Alarme im Lauf Warnungen bzw. bei Treiber-,
  Uhr- und Versorgungsfehlern Fehler. Eine Dosis darf nach ihrem Termin um die längste Sperrzeit
  ihrer Pumpe plus die längste Verzögerung des Schedulers (Engineering-Wert, ohne Engineering-Key
  30 Minuten) später starten.
- **Hardware** (mit `LGAL_ENG_KEY`): jeder bestückte Treiber antwortet den ganzen Lauf ohne
  Fehler, Fehlerquote beider UART-Busse im Lauf, Chiptemperatur, der Stack, der jedem Task der
  Firmware im knappsten Moment noch blieb (unter 300 Byte eine Warnung), keine verworfenen
  Verlaufseinträge.

Anmeldung und Exit-Codes wie beim Abnahmetest.

## API

Alle Endpunkte brauchen eine Sitzung oder einen API-Schlüssel (siehe [Zugang](#zugang)): Für GET
reicht einer, der nur liest; ändert eine Anfrage etwas, braucht sie einen zum Steuern; wo die Tabelle
„voller Zugriff“ sagt und bei allen Endpunkten mit Engineering-Freischaltung muss er alles dürfen.
Ohne Anmeldung erreichbar: `/login`, `/setup`, `/api/v1/auth/status`, `/api/v1/auth/login`,
`/api/v1/auth/claim`, `/api/v1/auth/recover` und `GET /api/v1/system/language`. Vor dem Abschluss
der Ersteinrichtung ist nur die Einrichtung offen (409 `setup_required`, siehe [Zugang](#zugang)).
Die `engineering`-Endpunkte und alle `/api/v1/hw/…`-Endpunkte brauchen zusätzlich die
Engineering-Freischaltung.

**Parameter:** Ein nicht angegebener Query-Parameter behält seinen Wert (Einstellungen) oder nimmt
seinen Standard. Eine Zahl, die falsch geschrieben, leer oder außerhalb des Bereichs ist, ein zu
langer Text und ein unbekanntes Wort werden mit 400 `invalid_param` abgelehnt: `message` nennt,
was erlaubt ist, und geändert wird nichts.

**Mehrsprachigkeit:** Firmware, Logs und API sind englisch. Fehler kommen immer als
`{"error":{"code":"pump_busy","message":"Pump is busy"}}`; der `code` ist fest und wird von den
Seiten übersetzt (Englisch Standard; Deutsch, Französisch, Spanisch, Italienisch,
Niederländisch, Polnisch, Türkisch, Chinesisch – alle außer Deutsch maschinell übersetzt). Die englischen Texte der Weboberfläche stehen
beim Code (`add()` in jeder Ansicht); jede andere Sprache ist eine Datei `lang/<code>.json` mit
allen Schlüsseln in jedem ihrer beiden Teile (`components/webui/www/` und
`components/lgal_core/www/ui/`), die erst geladen wird, wenn die Sprache gewählt ist – ein
fehlender Schlüssel erscheint englisch. Die Geräteseiten (Anmeldung, Einrichtung, `/recovery`)
tragen ihre Wörterbücher selbst, weil `/recovery` ohne Weboberfläche funktionieren muss. Neue
Sprache: im Core der Eintrag in `settings::kLanguages` und in `languages` von `lib/i18n.js`, die
Datei in `lang/` und die Wörterbücher der Geräteseiten, im Doser seine Datei in `lang/` und seine
Texte für die Geräteseiten (`components/webui/core_i18n.js`). Die Sprache der Oberfläche ist eine
Geräteeinstellung, gewählt mit einer Auswahl, die die Flagge jeder Sprache zeigt (`/flags.js`), auf
Anmelde-, Einrichtungs- und `/recovery`-Seite sowie in den Einstellungen der Weboberfläche.

| Methode | Pfad | Funktion |
|---|---|---|
| GET | `/` | Weboberfläche (M5); im Werkszustand Weiterleitung auf `/setup` |
| GET | `/recovery` | Wartungsseite (Notfall, im Firmware-Image) |
| GET | `/ui/…` | Dateien der Weboberfläche (ohne Anmeldung) |
| GET | `/favicon.ico` | Weiterleitung auf `/ui/icon.svg` (Browser fragen von sich aus danach) |
| GET | `/apple-touch-icon.png`, `/apple-touch-icon-precomposed.png` | Icon für den Home-Bildschirm (wie `/ui/apple-touch-icon.png`, das jede Seite nennt; Safari fragt von sich aus nach diesen Pfaden) |
| GET | `/login` | Anmeldung, Passwort vergessen (Setup-WLAN), erstes eigenes Passwort |
| GET | `/api/v1/net/status` | aktive Schnittstelle, LAN, WLAN (Zustand, RSSI, Fehlergrund), Setup-WLAN, `fallback_in_s` |
| GET / PUT | `/api/v1/net/settings` | Einstellungen (JSON, siehe [Netzwerk](#netzwerk-m4)); PUT (voller Zugriff) nimmt Teil-Dokumente |
| POST / GET | `/api/v1/net/scan` | WLAN-Suche starten / Ergebnis (`idle\|running\|done\|failed`, stärkstes zuerst) |
| POST / GET | `/api/v1/net/wlan/test` | voller Zugriff: Verbindungstest `{"ssid","password"?,"dhcp",…}`, beginnt 1 s nach der Antwort (über WLAN ist das Gerät so lange nicht erreichbar) / jeder Schlüssel: Ergebnis (`ok` mit `ip`, `failed` mit `reason`) |
| GET | `/api/v1/auth/status` | angemeldet?, Passwort gesetzt?, bleibt dieser Browser angemeldet (`remember`), wie viele tun es (`remembered`), Engineering-Restzeit, Wiederherstellung möglich?; mit einem API-Schlüssel, was er darf (`access`) |
| POST | `/api/v1/auth/login` | `{"password","remember"?}` → Sitzungs-Cookie (`remember`: 90 Tage nach der letzten Nutzung angemeldet bleiben, auch über Neustarts); ohne Admin-Passwort 409 `password_not_set` |
| POST | `/api/v1/auth/claim` | `{"device_password","new","language"?}` erstes Admin-Passwort, nur solange keins gesetzt ist; keine Sitzung |
| POST | `/api/v1/auth/logout` | Sitzung beenden |
| POST | `/api/v1/auth/logout_all` | alle Sitzungen beenden, auch gespeicherte (Sitzung); API-Schlüssel bleiben gültig |
| POST | `/api/v1/auth/password` | `{"current","new"}` |
| POST | `/api/v1/auth/recover` | `{"device_password","new"}`, nur aus dem Setup-WLAN |
| GET / POST / DELETE | `/api/v1/auth/keys[?slot=1]` | API-Schlüssel auflisten / `{"name","access"?}` anlegen (`read`, `control` = Vorgabe oder `full`; nach der Ersteinrichtung) / löschen (Sitzung) |
| POST / DELETE | `/api/v1/auth/engineering` | `{"key"}` freischalten / sperren |
| GET | `/api/v1/system/info` | Modell und Board, Version, Partition, OTA-Status, Netz, Speicher, Zeit, Sprache, Links; `board_rev` (`"1.1"`), `eeprom_ok` (`false` = das EEPROM antwortet nicht) und auf einer Platine mit 24-V-Messung `supply` (`{"state":"ok"\|"low"\|"missing","volts"}`) |
| GET / POST | `/api/v1/system/language?lang=en\|de\|fr\|es\|it\|nl\|pl\|tr\|zh` | Sprache der Oberfläche |
| GET / PUT | `/api/v1/system/led` | angezeigter Zustand (`shown`), dessen Name bei laufender Pumpe (`active_name`: `"dosing"`) und Nachtmodus / `{"night":{"enabled","start":"22:00","end":"07:00","brightness":0..100}}` (fehlende Felder bleiben, 400 `invalid_param` mit `field`) |
| GET / PUT | `/api/v1/system/time` | Uhrzeit, Quelle, Zeitzone, NTP-Server / `{"timezone"?,"ntp_server"?,"utc"?}` oder statt `utc` `"local":"2026-11-10T18:30"` (Ortszeit des Geräts; alles geprüft, bevor etwas übernommen wird; 400 `invalid_param` mit `field`) |
| GET | `/setup` | Ersteinrichtung (Seite ohne Anmeldung) |
| GET / PUT | `/api/v1/system/device` | `name`, `hostname` (in Gebrauch), `own_hostname` (`""` = aus dem Namen), `default_hostname` / `{"name","own_hostname"}` teilweise; 400 `invalid_param` mit `field` |
| GET | `/api/v1/setup` | `completed`, `password_set`, `connected`, `hostname`, `urls` |
| POST | `/api/v1/setup/complete` | Einrichtung abschließen (409 `password_not_set` / `not_connected`), Setup-WLAN aus nach 20 s |
| GET | `/i18n.js` | gemeinsame Übersetzungsbasis der Seiten (ohne Anmeldung) |
| GET | `/flags.js` | Flaggen der Sprachen und Stile der Sprachauswahl, für die Seiten und die Weboberfläche (ohne Anmeldung) |
| GET | `/api/v1/system/log` | RAM-Log der letzten ~32 KB |
| POST | `/api/v1/system/reboot` | Neustart: laufende Aufträge stoppen vorher wie mit dem Stopp-Knopf (die nicht gepumpte Menge wird gutgeschrieben, Verlauf `aborted`), neue warten (`locked`, eine geplante Dosis läuft nach dem Neustart); nach höchstens 2 s startet das Gerät trotzdem neu |
| GET / DELETE | `/api/v1/system/coredump` | voller Zugriff: letzter Absturz-Dump (ELF) / löschen |
| POST | `/api/v1/system/factory_reset` | `{"password":"…"}` – Werksreset mit Neustart; nur mit Browser-Sitzung (kein API-Schlüssel) und Admin-Passwort, Fehlversuche zählen wie beim Login (403 `wrong_password`, 429 `too_many_attempts`) |
| POST | `/api/v1/ota/firmware` | voller Zugriff: Firmware-Upload (rohe `.bin`); 409 `pump_running` / `ota_in_progress` / `ota_unconfirmed` (das letzte Update wird noch geprüft, siehe [OTA-Update](#ota-update)) |
| GET | `/api/v1/ota/release` | letzte Prüfung der Update-Quelle: `{"source","channel"(null = keine Wahl),"board","variant","current","auto_check","checking","checked_at"(null = noch nicht / Uhr unbekannt),"latest"(null = unbekannt),"available","notes"?,"error"?,"detail"?}` |
| POST | `/api/v1/ota/release/check` | Quelle jetzt prüfen → 202 `started` (Ergebnis bei `GET /api/v1/ota/release`); 400 `no_source` |
| POST | `/api/v1/ota/release/install` | neuere Version der Quelle installieren → 202 `started`, Fortschritt bei `GET /api/v1/ota/status`; Fehler dort u. a. `no_update`, `sha256_mismatch`, `manifest_invalid`, `no_build`; 409 wie beim Upload |
| POST | `/api/v1/ota/url` | Engineering. `{"url":"https://…"}` → 202 `started`, das Gerät lädt selbst; 400 `invalid_url` / `http_not_allowed`, 409 wie beim Upload |
| GET | `/api/v1/ota/status` | `{"state":"idle\|running\|failed\|rebooting","source":"api\|mqtt","http","received","total","error"?,"detail"?}` |
| GET / PUT | `/api/v1/ota/settings` | `{"source","channel","auto_check","allow_http"}`; `auto_check` ab Werk `true`, `allow_http` ab Werk `false`. `channel` `"stable"` (ab Werk) oder `"beta"`, `null`, solange es keine Wahl gibt; dann 409 `no_channel`. PUT braucht vollen Zugriff; `source` und `allow_http` ändern nur mit Engineering (`source` oder `channel` geändert → sofortige Prüfung) |
| GET | `/api/v1/pumps` | Status, Kalibrierung, Rückzug, Limit, Behälter, Schlauch aller Pumpen; `fitted` = bestückt; `last` = der letzte Lauf, beim Ergebnis `fault` mit der Ursache in `fault` (wie in der [Historie](#historie-m6)) |
| POST | `/api/v1/pumps/dose?pump=1&ml=1.5` | Dosieren (optional `tier=0..2`, ein anderer Wert: 400 `invalid_param`). Während einer Sperrzeit: 409 `collision_lock` mit `retry_at`/`retry_local`, `pump` (die sperrende Pumpe) und `ask`, oder 202 `queued` (Sperrzeit-Regel „vormerken“). Bei der Regel „nachfragen“ wiederholt der Aufrufer ihn mit `lock=queue` (warten) oder `lock=override` (trotzdem dosieren); bei jeder anderen Regel wird `lock=` abgelehnt (400) |
| POST | `/api/v1/pumps/stop?pump=1..5` | sanfter Stopp, Rückzug läuft noch; verwirft eine vorgemerkte Dosis. Eine Pumpe nach der anderen, wie in der Weboberfläche (`pump=0` wird abgelehnt) |
| POST | `/api/v1/pumps/prime?pump=1&action=start\|beat\|stop` | Schlauch füllen mit der Geschwindigkeit der Pumpe (ein `tier` wird abgelehnt) und Totmann-Heartbeat (besser per WebSocket); `beat` und `stop` wirken nur auf das Füllen, eine laufende Dosis, Kalibrierung oder ein Leeren läuft weiter (nichts zu stoppen: trotzdem 200, ein `beat` ohne Füllen: 409 `not_priming`) |
| POST | `/api/v1/pumps/drain?pump=1&action=start\|beat\|stop` | Schlauch leeren: läuft rückwärts in den Behälter, solange gehalten wird, wie das Füllen (Geschwindigkeit der Pumpe, kein `tier`, Totmann; `beat` und `stop` wirken nur auf das Leeren, ein `beat` ohne Leeren: 409 `not_draining`) |
| GET | `/api/v1/ws` | WebSocket: Status-Push, Füllen und Leeren (siehe [WebSocket](#websocket-m4)) |
| POST | `/api/v1/pumps/calibrate?pump=1&action=start[&ml=10]` | Kalibrierlauf mit der Geschwindigkeit der Pumpe, mit der sie auch dosiert (die Menge pro Umdrehung hängt etwas davon ab; ein `tier` wird abgelehnt); danach `action=apply&measured_ml=…` (409 `pump_busy`, solange die Pumpe läuft) oder `cancel` |
| POST | `/api/v1/pumps/settings?pump=1&…` | `name`, `mode=auto\|manual_only\|disabled`, `tier`, `daily_limit_ml`, `retract_rev` (Umdrehungen, `off` = 0 = aus, `global` = Service-Wert; ab Werk aus), `direction=cw\|ccw` (Drehrichtung von vorne gesehen, über `GCONF.shaft`, ab Werk `cw`; nur solange kein Auftrag der Pumpe läuft, auch nicht zwischen seinen Fahrten, sonst 409 `pump_busy`; vor den übrigen Parametern angewendet und gespeichert, die unverändert bleiben, wenn das scheitert), `warn_days`/`low_days` (eigene Behälter-Schwellen in Tagen Reichweite, 0 = Service-Standard; Alarm höchstens gleich Warnung, geprüft, wenn sich einer der beiden ändert), `remind_months` (Kalibrier-Erinnerung 0–24 Monate, 0 = aus), `on_empty=continue\|pause` (bei erfasstem Behälter mit 0 ml: weiter dosieren, Standard, oder jede Dosis mit 409 `container_empty` ablehnen, bis er nachgefüllt ist) |
| POST | `/api/v1/pumps/container?pump=1&…` | `capacity_ml`, `remaining_ml` (nur Kapazität = neuer, voller Behälter; jeweils höchstens 100 l, der Restinhalt höchstens die Kapazität); eine neue Menge startet die Zählung seit leer neu |
| POST | `/api/v1/pumps/tube?pump=1&hours=0` | Schlauchzähler setzen/zurücksetzen; `hours=0` = neuer Pumpenschlauch: `calibration.tube_changed` bleibt `true` bis zur nächsten Kalibrierung |
| GET | `/api/v1/history?…` | Ereignisse, neueste zuerst: `pump=1..5`, `kind=dose,skip,…`, `days=1..90`, oder `from_date`/`to_date` (`YYYY-MM-DD`, Ortstage, beide einschließlich, höchstens 90 Tage), oder `from`/`to` in UTC-Sekunden, `limit=1..500` (100), `offset` → `{"events":[…],"more"}` (siehe [Historie](#historie-m6)) |
| GET | `/api/v1/history.csv?…` | dieselben Filter als CSV-Download, ohne Limit |
| GET | `/api/v1/history/daily?days=14` | dosierte Menge, Anzahl Dosen und ausgelassene Dosen je Ortstag und Pumpe (1–90 Tage bis heute oder `from_date`/`to_date` wie oben; älteste zuerst; ohne gültige Uhrzeit leer) |
| GET / POST | `/api/v1/history/settings?keep_days=30` | Aufbewahrungszeit `keep_days` (30–90, ab Werk 90; eine kürzere Zeit aus einer älteren Firmware oder Sicherung wird auf 30 angehoben); ändern nur mit Engineering-Freischaltung |
| DELETE | `/api/v1/history` | Historie löschen und die heutigen Mengen und übersprungenen Dosen zurücksetzen (Engineering) |
| GET | `/api/v1/backup?secrets=0\|1` | Datensicherung der ganzen Konfiguration (Engineering, siehe [Datensicherung](#datensicherung-m6)) |
| POST | `/api/v1/backup?parts=system,network,pumps,engineering,mqtt,auth` | Sicherung einspielen (Engineering); erst alles prüfen, dann die gewählten Teile übernehmen; 409 `pump_busy` solange eine Pumpe läuft, 409 mit dem Grund, wenn die Zeitpläne danach nicht passen würden (siehe [Datensicherung](#datensicherung-m6)) |
| GET / PUT | `/api/v1/mqtt` | MQTT-Einstellungen (ohne Passwort, `password_set`), Basis-Topic und Port in Gebrauch, `name_topic` (Basis-Topic mit dem aktuellen Hostnamen), Verbindungsstatus `disabled\|connecting\|connected` mit letztem Fehler, CA-Info; PUT (voller Zugriff) teilweise, Passwort weglassen = behalten, `""` = löschen; die Antwort kommt sofort, die Verbindung wechselt im Hintergrund |
| PUT / DELETE | `/api/v1/mqtt/ca` | voller Zugriff: CA-Zertifikat(e) als PEM-Text im Body (max. 8 KB, wird geprüft) bzw. entfernen (409 `ca_in_use`, solange TLS „eigenes CA-Zertifikat“ aktiv ist); unterbrochen wird nur eine Verbindung, die es benutzt |
| GET / POST | `/api/v1/engineering/dosing?…` | Engineering: `retract_rev`, `calib_ml`, `tier1_rpm`…`tier3_rpm`, `prime_max_s`, `prime_heartbeat_ms`, `min_dose_ml`, `tube_life_h`, `limit_mode=calendar_day\|rolling_24h`, `warn_days` (Warnung, wenn der Behälter weniger Tage reicht, Standard 7), `low_days` (Alarm „fast leer“, Standard 4; je 0 = aus, Alarm höchstens gleich Warnung); 409 `dose_too_small` mit der Pumpe (siehe unten) für ein `min_dose_ml` über einer Dosis eines gespeicherten Zeitplans, und 409 `speed_too_high` für eine Geschwindigkeit, die eine Pumpe mit ihren Mikroschritten nicht erreicht (`pump`, dazu `max_rpm` = die höchste, die sie schafft, siehe [Schritt-Takte](#hardware-m1)); geändert wird dann nichts |
| GET / PUT | `/api/v1/pumps/schedule?pump=1` | Zeitplan einer Pumpe (JSON, siehe unten) + Zeitraster `grid_min` + heutige Dosen |
| GET | `/api/v1/pumps/boost?pump=1&days=3` | Vorschau eines jetzt gestarteten Boosts über `days=1..30` oder `doses=1..100`: `doses` = geplante Dosen des Zeitraums (0 = keine, der Start antwortet `no_slots`), `end_utc`/`end_local` = sein Ende (Tage: jetzt + Tage × 24 h, Dosen: die letzte davon) |
| POST | `/api/v1/pumps/boost?pump=1&ml=30&days=3` | Boost starten, verteilt über `days=1..30` Tage oder die nächsten `doses=1..100` Dosen; `action=stop` beendet ihn |
| GET | `/api/v1/schedule/status` | nächste Dosis (`ml` inkl. erwartetem Boost-Anteil, dieser als `boost_ml`), Verzögerung, Warteschlange, heute übersprungene Dosen und die zuletzt übersprungene (`last_skip`: Grund und Zeit), der Alarm einer ausgefallenen oder verpassten Dosis (`dose_alarm`: `level` `critical` oder `warning`, und `reason`; ohne Alarm null, siehe [Zeitplan](#zeitplan-m3)), die letzte Dosis (`last_run`: ihr Ende, siehe Dosier-Engine), der Plan (`plan`: `every_day`, dazu `day_ml` und `day_doses` eines Tages, an dem er läuft; null ohne Plan), Boost (Rest, `days` bzw. `doses`, `doses_left`, `per_dose_ml`, `today_ml` = Boost-Anteil der heutigen Dosen, `limited` = für einen Teil war im Tageslimit bisher kein Platz, Start und Ende; beim Dosen-Fenster ist das Ende die letzte seiner Dosen), Reichweite aller Pumpen |
| GET / PUT | `/api/v1/schedule/locks` | Sperrzeiten zwischen Pumpen + Regel für manuelle Dosen (JSON) |
| GET / POST | `/api/v1/engineering/scheduler?…` | Engineering: `grid_min` (Teiler von 1440, ≤ 60), `max_delay_min`; 409 mit dem Grund (siehe unten), wenn die gespeicherten Zeitpläne nicht in das neue Raster passen, geändert wird dann nichts |
| GET | `/api/v1/engineering/telemetry` | Engineering: Laufzeit, Neustartgrund, Chip-Temperatur, Heap (frei, Minimum, größter Block, Fragmentierung), PSRAM, NVS-Einträge, LittleFS und Historie, Stack-Reserve je Task (kleinster je freier Stack in Byte, knappste zuerst) |
| POST | `/api/v1/engineering/reset?what=network` | Engineering: Netzwerkeinstellungen zurücksetzen (gilt nach 1 s); den Werksreset gibt es nur in der Wartung mit Admin-Passwort |
| GET | `/api/v1/hw/status` | Board (`id`, `rev`, `model`, `pumps`), Treiber und Pumpen des Boards, RTC, EEPROM, UART-Statistik; Bestückung `fitted` (jetzt), `fitted_next` (nach dem nächsten Neustart) und `fitted_factory` (Werks-Bestückung, `provision.py --pumps`) |
| POST | `/api/v1/hw/channels?pumps=1,2,3,4` | Bestückung speichern (mindestens eine Pumpe), wirkt nach einem Neustart |
| POST | `/api/v1/hw/pump/run?pump=1&steps=±N&sps=N` | Raw-Fahrt von höchstens 300 Umdrehungen (`max_steps` in `/hw/status`, etwa 80 ml) mit der Rampe der Treiber-Konfiguration (optional `force=1`; `accel`/`vstart` werden mit 400 `invalid_param` abgelehnt, die Rampe stellt `config` ein) |
| POST | `/api/v1/hw/pump/stop?pump=1..5&mode=soft\|hard` | Stopp einer Pumpe |
| POST | `/api/v1/hw/pump/config?pump=1&run_ma=…` | `run_ma`, `hold_ma`, `microsteps`, `full_steps`, `invert`, `accel`, `vstart`; nur solange kein Auftrag der Pumpe läuft (409 `pump_busy`). Auch gespeichert, wenn der Treiber nicht antwortet (502 `driver_config_failed`, er bekommt die Werte, sobald er wieder konfiguriert wird); lassen sie sich nicht speichern, bleiben die alten Werte (500 `storage_error`). 409 `speed_too_high` wie oben, wenn die benutzten Geschwindigkeiten für die neuen Mikroschritte zu hoch sind |
| GET | `/api/v1/hw/tmc?pump=1` | TMC2209-Rohregister |
| POST | `/api/v1/hw/rtc/aging?offset=…` | DS3231 Aging-Offset von Hand (−128…127), nur ohne Zeitserver (sonst 409 `ntp_active`: automatischer Abgleich) |
| POST | `/api/v1/hw/eeprom/test` | EEPROM-Schreib-/Lesetest |

Coredump auswerten:

```bash
idf.py coredump-info -c coredump.elf
```

## Hardware (M1)

| Baugruppe | Umsetzung |
|---|---|
| TMC2209 | UART auf GPIO38/GPIO4 (TX/RX, Pumpe 1–4) und GPIO39/GPIO5 (Pumpe 5), 115200 Bd; TX über 1 kΩ, RX direkt am Bus. Das Echo jeder Anfrage wird geprüft und verworfen, Antwortverzögerung SENDDELAY = 24 Bit (mehrere Treiber an einem Bus). Konfiguration: StealthChop, Interpolation, Strom per Register (Rsense 0,11 Ω), Freilauf bei Haltestrom 0. Kontrolle über IFCNT, Neukonfiguration nach Treiber-Reset (GSTAT). Ein Wechsel der Drehrichtung (`GCONF.shaft`) wird zurückgelesen, bevor die Pumpe anläuft; übernimmt der Treiber ihn nicht, läuft die Pumpe nicht an, und der Treiber wird neu konfiguriert. |
| Schritt-Takte | Pumpe 1–4: RMT (exakte Schrittzahl per Encoder). Pumpe 5: MCPWM + PCNT (Zähler stoppt beim Zielwert). Trapezrampe in Ganzzahl-Arithmetik, alle 5 parallel, IRAM-sicher. Höchstens 100.000 Schritte/s: 600 U/min mit bis zu 32 Mikroschritten, 468 U/min mit 64, 234 mit 128, 117 mit 256. |
| EN | gemeinsam: an, sobald eine Pumpe fährt; 0,5 s nach der letzten Fahrt aus (außer Haltestrom > 0). Ein Absturz schaltet es zuallererst ab, noch bevor der Absturzbericht geschrieben wird: Die Schritt-Takte laufen in Hardware und würden sonst bis zum Neustart weiterlaufen. |
| Überwachung | alle 100 ms während der Fahrt: SG_RESULT, PWM_SCALE, DRV_STATUS (Kurzschluss/Übertemperatur → Stopp). Reihum jede Sekunde: Treiber vorhanden, GSTAT. Ein Treiber, der 30 s lang nicht antwortet oder seine Konfiguration nicht annimmt, ist ein Alarm (`driver_unavailable`). |
| Watchdog | Motorsteuerung, Dosier-Engine und Scheduler stehen unter dem Task-Watchdog, wie die Idle-Tasks beider Kerne: Hängt einer davon 10 s lang, stoppen die Pumpen, das Gerät schreibt einen Absturzbericht und startet neu (Grund `watchdog` in der [Historie](#historie-m6)). |
| Speicherprüfung | Schreibt eine Funktion über das Ende eines Puffers auf ihrem Stack hinaus, gibt es einen Absturzbericht und einen Neustart, die Pumpen zuerst aus, statt mit beschädigten Daten weiterzulaufen (`CONFIG_COMPILER_STACK_CHECK_MODE_NORM`). |
| Notbetrieb | Ein Gerät, das immer wieder abstürzt, dosiert kaum noch. Nach drei Abstürzen in Folge (oder Neustarts durch den Watchdog, jeweils weniger als 10 min nach dem Start) startet es ohne Netzwerk und alles, was daran hängt (LAN, WLAN, Webserver, MQTT, Updates), und dosiert nach seinen Zeitplänen weiter; die LED blinkt rot, in der Historie steht `emergency`. Nach einer Stunde, sobald keine Pumpe etwas zu tun hat, startet es mit Netzwerk neu. Noch ein Absturz führt sofort zurück in den Notbetrieb, 10 min ohne Absturz beenden das Zählen. Stürzt es ohne Netzwerk auch dreimal ab, liegt es nicht daran, und es startet wieder mit Netzwerk. Strom weg oder der Taster, 3 s gehalten, beendet den Notbetrieb sofort. Ein Gerät, das noch nicht eingerichtet ist, geht nie hinein: Es hat keine Zeitpläne, nach denen es weiter dosieren könnte, und die Einrichtung braucht das Netzwerk. Der Zähler liegt im RTC-Speicher, den ein Neustart so lässt, wie er ist (`lgal/emergency.h` und `lgal/start.h` des Core, Host-getestet). |
| Motor nicht angeschlossen | Ein Lauf endet mit dem Fehler `motor_open`, wenn ein Motor nicht eingesteckt oder eine seiner Leitungen gebrochen ist. Das Open-Load-Flag des Treibers allein sagt das nicht, es kann auch bei einem drehenden Motor gesetzt sein; zusätzlich muss die Stromregelung an ihre Grenze gegangen sein (PWM_SCALE_SUM = 255, ein angeschlossener Motor braucht etwa 150 bei 600 U/min und 1 A), fünf Messungen in Folge. Laut Datenblatt dauert das bis etwa 2 ml; kleinere Dosen zählen zusammen, dann stoppt eine der nächsten. Was die Schritte seit dem Setzen des Flags gemacht haben, zählt nicht als dosiert. Eine erzwungene Fahrt des [Engineering-Menüs](#engineering-menü-m6) läuft auch ohne Motor. Ein verstopfter Schlauch oder ein blockierter Motor wird nicht erkannt. |
| Uhr | DS3231 speichert UTC. Start: Zeit aus RTC. NTP stellt die RTC nach, und zwar phasengenau zum Sekundenbeginn und erst ab 0,5 s Abweichung oder solange ihr Oszillator-Stopp-Flag gesetzt ist (das Stellen löscht das Flag; solange es gesetzt ist, traut ein Start der RTC-Zeit nicht). Dazwischen misst die Firmware bei jedem NTP-Abgleich die Abweichung an der Sekundenflanke; nach mindestens einem Tag ergibt das die Drift in ppm, die den Aging-Offset korrigiert (etwa 0,1 ppm pro Schritt). Ohne Zeitserver gibt es keine Referenz: dann wird der Aging-Offset im Engineering von Hand gesetzt, mit Zeitserver lehnt die Firmware einen Handwert ab (409 `ntp_active`). Hatte das Uhrenmodul beim Start die Zeit verloren (Oszillator stand, obwohl die Firmware die Uhr schon einmal gestellt hatte), meldet `rtc_lost` in `/api/v1/system/time`: Pufferbatterie prüfen. Findet der erste NTP-Abgleich danach die RTC-Zeit weniger als 0,5 s daneben, lief die RTC weiter und nur ihr Flag war gesetzt: `rtc_lost` wird wieder gelöscht. Im Betrieb fragt das Gerät das Modul jede Minute: Nach drei Fehlern in Folge wird `rtc_ok` false und der Alarm `rtc_fault` beginnt, die erste gute Antwort beendet ihn. All das steckt im Core (`lgal/rtc.h`, `lgal/rtc_trim.h`), sein Zustand im NVS (`lgal`/`rtctrim`); der Zustand von Firmware bis 0.1.6 (`hw`/`rtctrim`) wird beim ersten Start übernommen (`doser/rtc_trim_adopt.h`) und bleibt für einen Rollback erhalten. Ohne NTP stündlicher Abgleich aus der RTC. Zeitzone POSIX (`CET-1CEST,M3.5.0,M10.5.0/3`) und NTP-Server (Standard `pool.ntp.org`, leer = aus) über `/api/v1/system/time` einstellbar, gespeichert in NVS. |
| EEPROM | AT24C32 auf 0x57 (Adresspins A0–A2 offen) mit Seitenschreiben + ACK-Polling. Hält Laufzustand und Zeitplan-Fortschritt jeder Pumpe (siehe unten). Ein Zugriff macht mehrere Versuche, und jedes Schreiben wird zurückgelesen. Solange der Baustein nicht arbeitet, warnt das Gerät (`eeprom_fault`, LED gelb) und prüft ihn jede Minute erneut. Beim Start listet das Log alle I²C-Adressen, die antworten. |
| 24-V-Messung | Nur Platine v1.1 (`provision.py --board-rev 1.1`; auf v1.0 ist GPIO 6 offen und wird nie angefasst): GPIO 6 (ADC1, 12 dB, kalibriert, Mittel aus 16 Messungen) × 11. Siehe [24-V-Versorgung](#24-v-versorgung-platine-v11). |

### 24-V-Versorgung (Platine v1.1)

Der ESP hängt über den R-78E5.0 an 24 V, die 3,3-V-Schiene der Platine (Treiber, W5500,
Uhrenmodul) über den R-78E3.3. Nur über USB versorgt, wird die Schiene bloß über die I/O-Pins
rückgespeist: Die Module spielen dann verrückt und der I²C-Bus läuft in Timeouts. Mit dem
Messeingang prüft die Firmware die Versorgung, bevor sie sie anfasst (`lgal/supply.h` des Core;
Schwellen und die Platinenrevision, ab der sie misst, im Board-Header `doser/boards/d5v1.h`):

| Versorgung | Zustand | Verhalten |
|---|---|---|
| unter 12 V | `missing` | beim Start: TMC2209, W5500 und DS3231/EEPROM werden nicht initialisiert, EN wird freigegeben (Eingang), damit es die Schiene nicht rückspeist; WLAN, Weboberfläche und OTA laufen, das Einrichtungs-WLAN öffnet für 30 min (auch bei abgeschlossener Einrichtung), der Laufzustand liegt in NVS. Kritischer Alarm `supply_missing`, jeder Dosierstart → 409 `supply_missing`, geplante Dosen werden mit diesem Grund ausgelassen. Im Betrieb: Pumpen stoppen sofort (Sperre), EN freigegeben, der Auftrag endet mit `supply_missing`. |
| 12–20 V | `low` | normaler Start, Warnung `supply_low`; laufende Dosierungen laufen zu Ende, neue → 409 `supply_low` (geplante: ausgelassen) |
| ab 20 V | `ok` | normaler Betrieb |

Hysterese 0,5 V an beiden Schwellen; im Betrieb braucht ein Wechsel 3 Messungen in Folge (alle
0,5 s). Kommt die Versorgung zurück, nachdem sie gefehlt hat (beim Start oder später), startet
das Gerät von selbst neu (nicht während eines Updates), damit die Peripherie sauber anläuft.
Ohne Platinenrevision (`board_rev` fehlt = v1.0) läuft nichts davon, das Gerät verhält sich wie
bisher.

Die Weboberfläche zeigt die Versorgung auf der Wartungskarte („Versorgung 24,1 V“) und ein
Banner, solange sie fehlt oder zu niedrig ist; `/api/v1/system/info` hat sie als `supply`, MQTT
als `supply_v` in `<basis>/state` mit dem Diagnose-Sensor „Versorgungsspannung“ in Home
Assistant (nur Platine v1.1).

Standardwerte pro Pumpe (im Engineering-Menü änderbar, in NVS gespeichert): 600 mA Laufstrom,
0 mA Haltestrom, 16 Mikroschritte, 200 Vollschritte/U (Schrittwinkel 1,8°),
Rampe 600 U/min pro s, Start 20 U/min, max. 600 U/min.

Bereich D des [Engineering-Menüs](#engineering-menü-m6) zeigt Treiberstatus, Rohregister,
StallGuard und EEPROM-Selbsttest und fährt einzelne Pumpen um X Schritte. „Auch ohne
Treiberantwort takten“ erzeugt STEP-Pulse auch ohne antwortenden TMC2209 (Test mit
Oszilloskop/Logikanalysator).

## Dosierung (M2)

| Thema | Umsetzung |
|---|---|
| Menge → Schritte | Kalibrierung in µl pro Motorumdrehung (unabhängig von den Mikroschritten). Ohne Kalibrierung Nennwert 0,27 ml/U (≈ 81 ml/min bei 300 U/min; mit Wasser auf Board v1.0 gemessen: 0,256 ml/U, der Nennwert liegt etwas darüber, damit eine unkalibrierte Pumpe eher zu wenig dosiert). |
| Ablauf | Rückzug ausgleichen → Hauptfahrt → Anti-Tropf-Rückzug. Der ausgeführte Rückzug wird spannungsausfallsicher gespeichert. Der Rückzug ist pro Pumpe **ab Werk aus** und lässt sich auf „Standard“ (globaler Wert) oder einen eigenen Wert stellen; beim Ausschalten wird ein offener Rückzug bei der nächsten Dosis noch ausgeglichen. |
| Verbuchung | Beim Start wird die volle Menge auf Tageslimit, Behälter und Gesamtzähler gebucht und gesichert; ein Abbruch schreibt die nicht geförderte Menge gut. Der angezeigte Inhalt geht nie unter 0 ml (vergessenes Nachfüllen); die Dosis läuft trotzdem, und was sie unter 0 ml entnimmt, zählt als seit leer dosiert (`container.since_empty_ml`, `since_empty_doses`, das bei 255 stehen bleibt; im Laufzustand wird der Inhalt negativ, bis 100 l), bis der Behälter nachgefüllt oder gesetzt wird. Mit `on_empty=pause` startet bei 0 ml keine Dosis (`container_empty`); eine geplante wird mit diesem Grund ausgelassen, und ihre Menge zählt ebenfalls als seit leer. Füllen und Kalibrieren laufen weiter. Stromausfall oder Absturz während der Fahrt → Menge bleibt gebucht (sichere Seite, niemand weiß, wie viel herauskam): Die laufende Dosis wird mit dem Zustand gesichert, daher gibt ihr der nächste Start einen Eintrag in der Historie (Ergebnis `interrupted`, die gebuchte Menge, ihr Ende aus Start und Laufzeit geschätzt) und lässt ihre Sperrzeit zählen; ein gewünschter Neustart stoppt die Fahrt vorher (`POST /api/v1/system/reboot`). Die angezeigten und gesendeten dosierten Mengen (`daily.used_ml` und `total_ml` von `GET /api/v1/pumps`, `used_today_ml` des Live-Zustands, `total_ml` über MQTT) lassen eine laufende Dosis weg und zählen sie an ihrem Ende, mit der geförderten Menge: Sie sinken nie, wenn eine Dosis gestoppt wird (Home Assistant `total_increasing` würde ein Sinken als neuen Zähler lesen). Das Tageslimit zählt die laufende Dosis voll. |
| Tageslimit | hart pro Pumpe; Fenster Kalendertag oder rollierend 24 h (Engineering). Gebucht in Stunden-Töpfen über 26 h, die zu den vollen Stunden der Ortszeit beginnen, sodass der Kalendertag auch bei einem Zeitzonen-Versatz von hh:30 oder hh:45 um Mitternacht beginnt. Rollierend 24 h zählt die Stunden, die in den letzten 24 h begonnen haben: Eine Dosis fällt 23 bis 24 h später heraus, sodass ein Plan, dessen Tagesmenge dem Limit entspricht, jeden Tag läuft. Ausnahme: Am Tag der Umstellung auf Sommerzeit kommt eine Dosis 23 h nach der zur gleichen Uhrzeit am Vortag; am Limit wird sie ausgelassen. Ohne gültige Uhrzeit werden Pumpen mit Limit gesperrt. |
| Kalibrierung | Lauf mit Zielmenge (Standard 10 ml), dann gemessene Menge eintragen. Plausibel: 0,25- bis 4-facher Nennwert; die Einstellungen und eine Sicherung nehmen keinen anderen Wert an, und einen anderen gespeicherten verwirft das Gerät beim Start (die Pumpe ist dann unkalibriert). Übernommen wird die gemessene Menge nur, solange die Pumpe steht, eine gerade laufende Dosis geht vor. Die aufgefangene Menge wird vom Behälter abgezogen, bis 0 ml (sie geht in den Messbecher, nicht ins Aquarium, und zählt daher nie als seit leer). Erinnerung pro Pumpe (`remind_months`, 0 = aus, bis 24, Standard 3): ist die letzte Kalibrierung älter, meldet die Pumpe `calibration.due` (nur mit gültiger Uhrzeit). |
| Füllen | läuft, solange der Button gehalten wird (Heartbeat alle 150 ms, Stopp nach 500 ms ohne Heartbeat oder sofort bei Abbruch der WebSocket-Verbindung, max. 60 s). Zählt nicht für Behälter/Limit, aber für die Pumpenschlauch-Laufzeit. |
| Leeren | wie Füllen, aber rückwärts: Die Flüssigkeit geht zurück in den Behälter (das Schlauchende am Aquarium muss dabei aus dem Wasser sein, sonst zieht die Pumpe Aquariumwasser). Kein Rückzug davor oder danach. Zählt nicht für den Behälter (die Menge ist unsicher, ein Teil ist Luft) und nicht für das Limit, aber für die Pumpenschlauch-Laufzeit. |
| Sperren | Betriebsart `disabled` (der Wechsel dorthin stoppt auch, was die Pumpe gerade tut, sanft wie `/api/v1/pumps/stop`), OTA-Update, Treiberfehler. |
| Letzter Lauf | Ergebnis, Mengen und Zeit des letzten beendeten Auftrags jeder Pumpe (Dosis, Füllen, Leeren, Kalibrierlauf), auf der Pumpenseite und in Home Assistant. Das Gerät hält ihn im RAM und holt ihn beim Start aus der [Historie](#historie-m6) zurück (der neueste solche Eintrag jeder Pumpe), so übersteht er einen Neustart und ein Update. Ein Lauf ohne Eintrag (Füllen, Leeren oder ein Kalibrierlauf, den ein Stromausfall abgebrochen hat, oder jeder Lauf ohne gültige Uhrzeit) zählt nicht: Dann erscheint der Lauf davor. Ohne jeden Eintrag (Historie gelöscht oder der Lauf älter als die Aufbewahrungszeit) bleibt der letzte Lauf unbekannt, bis die Pumpe läuft. |
| Letzte Dosis | Ende der letzten Dosis jeder Pumpe, die etwas gefördert hat, egal wodurch gestartet (Plan, Boost, von Hand, API, MQTT). Füllen, Leeren und Kalibrierlauf zählen nicht, ebenso wenig eine Dosis, die mit 0 ml endete (z. B. ein Treiberfehler gleich am Anfang). In Home Assistant „Letzte Dosis“, in der API `last_run` im Zeitplan-Status. Wie der letzte Lauf liegt sie im RAM und kommt beim Start aus der Historie zurück (die neueste solche Dosis der Pumpe), mit denselben Grenzen. |
| Speicher | Einstellungen in NVS (`dose`). Eine Änderung, die sich nicht speichern lässt (500 `storage_error`), gilt auch nicht; was läuft, ist also immer, was der nächste Start vorfindet. Für die Zeitpläne gilt dasselbe. Laufzustand je Pumpe im EEPROM als A/B-Datensätze (Folgenummer + CRC32, ab 0x000), mit einer Kopie im NVS (`s0`–`s4`): gleich nach einer Änderung, aber höchstens alle 10 min und nicht, während eine Pumpe läuft, dazu vor einem Update oder einem gewünschten Neustart. Antwortet das EEPROM bei einem Start nicht, macht das Gerät mit dieser Kopie weiter (nach einem Stromausfall können darin die Buchungen der letzten rund 10 min fehlen) und hält den Laufzustand im NVS, bis das EEPROM wieder antwortet. Es gilt immer, was zuletzt gesichert wurde. |

Engineering-Standardwerte (global; Rückzug zusätzlich pro Pumpe):
Rückzug „Standard“ ¼ U (≈ 0,07 ml), Kalibrier-Zielmenge 10 ml, Stufen 100/200/300 U/min
(≈ 27/54/81 ml/min), Füllen max. 60 s / Heartbeat 500 ms, kleinste Dosis 0,02 ml,
Schlauch-Lebensdauer 1000 h, Tageslimit pro Kalendertag. Änderungen brauchen die
Engineering-Freischaltung (siehe [Zugang](#zugang)).

Die Weboberfläche bedient das pro Pumpe; die Engineering-Parameter liegen im
[Engineering-Menü](#engineering-menü-m6).

## Zeitplan (M3)

| Thema | Umsetzung |
|---|---|
| Plan | genau einer pro Pumpe: „verteilt“ („X ml in N Dosen zwischen A und B“, gleichmäßig auf das Raster gelegt, Rundungsrest auf die ersten Dosen, höchstens 96 Dosen pro Tag) oder „Einzelzeiten“ (bis 24 Uhrzeiten, jede mit eigener Menge). Tage und Stromausfall-Verhalten gelten für den ganzen Plan; ob er läuft, bestimmt der Betrieb der Pumpe. |
| Tage | täglich, Wochentage oder „alle N Tage“ (1–30) ab einem Startdatum. |
| Raster | Zeiten auf dem Zeitplan-Raster (Standard 5 min, Engineering). Ortszeit der Geräte-Zeitzone. |
| Zeitumstellung | Zeitzone als POSIX-Regel. Fällt eine Zeit in die Lücke im Frühjahr, wird sie nach hinten verschoben; eine doppelte Stunde im Herbst wird einmal (beim ersten Auftreten) dosiert. |
| Zeitzone geändert | Der Plan geht in der neuen Ortszeit weiter. Weiter westlich zeigt die Uhr Stunden noch einmal, die sie an dem Tag schon gezeigt hat: Eine Dosis, die darin schon an der Reihe war, gegeben oder ausgelassen, kommt kein zweites Mal. Der Laufzustand merkt sich dafür die Ortszeit der letzten, auch über einen Neustart und einen geänderten Plan, bis der Plan gelöscht wird. Weiter östlich lässt die Uhr Stunden aus: Die Dosen darin laufen nicht, außer der Plan holt sie noch nach. |
| Prüfung beim Speichern | alle Pumpen zusammen: Laufzeit jeder Dosis (Menge, Kalibrierung, Geschwindigkeit, Rampe, Rückzug + 2 s) darf die nächste Dosis derselben Pumpe nicht erreichen; Sperrzeiten zwischen Pumpen auch über Mitternacht und für Intervall-Tage, gezählt ab der vollen Minute, in der eine Dosis endet (eine Dosis von wenigen Sekunden um 08:00 und eine um 08:30 passen zu einer Sperrzeit von 30 min, eine längere Dosis zählt ab ihrem Ende); Tageslimit. Verstöße → 409 mit Liste der kollidierenden Dosen, nichts wird gespeichert. |
| Laufzeit-Schutz | Jede Dosierung (auch manuell und Boost) prüft die Sperrzeiten gegen das tatsächliche Ende der letzten Dosis der anderen Pumpe, ab der vollen Minute dieses Endes. Eine geplante Dosis wartet, bis die Sperrzeit vorbei ist, egal wie lange das dauert; eine Regel, die inzwischen geändert oder gelöscht wird, gilt für sie sofort. Sie wartet auch das Ende einer Dosis der eigenen Pumpe ab. Hält sie etwas anderes auf (ein Update, eine Wiederherstellung, Füllen oder Kalibrieren der Pumpe), wartet sie höchstens `max_delay_min` (Standard 30 min) und wird dann übersprungen, bei einem Treiber, der nicht antwortet, höchstens 30 s. Wird inzwischen ein Zeitplan gespeichert oder eine Sicherung eingespielt, wartet die Dosis weiter, wenn auch der neue Plan sie zur selben Zeit dieses Tages hat, und zwar mit der Menge des neuen Plans; sonst läuft sie nicht, und die Historie nennt sie mit dem Grund `plan_changed` (zählt nicht als übersprungen). Füllen und Kalibrieren gehen in ein Glas oder den Messbecher: sie warten auf keine Sperrzeit, starten auch keine, und die andere Pumpe darf währenddessen dosieren. |
| Manuelle Dosis in Sperrzeit | Regel `reject` (Standard): 409 mit Zeitpunkt, ab dem es geht. Regel `queue`: vorgemerkt (eine pro Pumpe), startet nach Ende der Sperrzeit und wartet nach denselben Regeln wie eine geplante; kann sie auch dann nicht starten, bekommt die Historie ein `skip` mit dem Grund und mit dem Auslöser als `source`; eine geplante Dosis der Pumpe, die inzwischen fällig wird, wartet dahinter. Regel `ask`: die Weboberfläche fragt bei jeder Dosis – abbrechen, warten (vorgemerkt wie bei `queue`) oder trotzdem dosieren; eine Dosis über eine Sperrzeit hinweg nennt im Verlauf die sperrende Pumpe (`lock_overridden`, CSV-Spalte `value`). Home Assistant, MQTT und API-Aufrufe ohne `lock=` werden wie bei `reject` abgelehnt. |
| Stromausfall | Bis 2 min Verspätung gilt eine Dosis als pünktlich. Danach wird sie übersprungen (Standard) oder innerhalb eines einstellbaren Fensters nachgeholt. Dasselbe gilt für weitere Dosen einer Pumpe, die fällig werden, während eine ihrer Dosen wartet. Übersprungene Dosen werden pro Tag gezählt und mit Grund angezeigt; nach langen Ausfällen wird alles Ältere in einem Schritt übersprungen. |
| Dosis-Alarm | Rot, wenn eine Dosis aus einem technischen Grund ausgefallen ist (Treiberfehler, 24 V fehlen oder sind zu niedrig, keine gültige Uhrzeit …) oder der Treiber der Pumpe 30 s lang nicht geantwortet hat. Gelb, wenn eine Dosis verpasst wurde: Das Gerät war aus, die Dosis hat zu lange gewartet oder ihre Menge ist nicht möglich; ebenso, wenn ein Stromausfall sie beendet hat. Jede Pumpe merkt sich einen Grund mit ihrem Laufzustand: Rot geht vor Gelb, bei gleicher Stufe zählt der neueste. Er bleibt, bis eine Dosis der Pumpe gelingt, egal wodurch gestartet, oder bis kein Zeitplan mehr läuft, der das könnte (andere Betriebsart, Zeitplan gelöscht). Eine Pumpe ohne laufenden Zeitplan hat nur den Alarm ihres Treibers, solange er nicht antwortet. Tageslimit und leerer Behälter haben eigene Alarme; eine von Hand gestoppte Dosis ist keiner. |
| Uhr zurückgestellt | Um bis zu einen Tag (z. B. korrigiert NTP ein vorgelaufenes Uhrmodul): bereits gegebene Dosen werden nicht wiederholt. Um mehr als einen Tag, im Betrieb oder beim Start erkannt: der Zeitplan beginnt ab jetzt neu, und eine Dosis, die gerade auf ihren Start wartet, entfällt. Für Sperrzeiten und Tageslimit zählt eine Dosis aus der Zeit, in der die Uhr vorging, als jetzt gegeben. |
| Boost | Zusatzmenge über 1–30 Tage ab dem Start (Tage × 24 h) oder über die nächsten 1–100 geplanten Dosen, gleichmäßig auf die geplanten Dosen in diesem Zeitraum verteilt: jede Dosis bekommt Rest ÷ noch ausstehende Dosen. Die geplanten Dosen gehen vor: Mit einem Tageslimit nimmt eine Dosis nur so viel vom Boost, wie das Limit neben ihr und den danach geplanten Dosen frei lässt (bis Mitternacht, bei `rolling_24h` denen der nächsten 24 h), so kostet ein Boost nie eine geplante Dosis; eine Dosis mit ihrem Anteil ist höchstens 1 l groß. Was eine Dosis nicht bekommt, der Anteil einer ausgelassenen und was eine Störung (Treiber, 24-V-Versorgung) nicht fördern lässt, geht auf die folgenden; ein Rest nach der letzten Dosis des Zeitraums entfällt, und das Ereignis `finished` in der Historie nennt, was dosiert wurde. Abgezogen wird der Anteil beim Start der Dosis: Ein Stopp von Hand oder ein Stromausfall bringt ihn nicht zurück, und mit der letzten Dosis des Zeitraums zählt er als dosiert. Ein geänderter Zeitplan zählt die Dosen neu. Endet von selbst. Die Vorschau vor dem Start zählt die Dosen eines Zeitraums genauso. |
| Reichweite | Behälter-Restmenge geteilt durch den Tagesdurchschnitt des Plans über eine volle Periode seiner Tage (eine Woche bei täglich und Wochentagen, N Tage bei „alle N Tage“), damit sie nicht von Tag zu Tag springt. Der Rest eines laufenden Boosts wird vorher vom Behälter abgezogen; wird der Behälter vor dem Ende des Boosts leer, reicht er Rest ÷ (Plan pro Tag + Boost-Rest pro verbleibendem Boost-Tag). |
| Ohne gültige Uhrzeit | Es wird nichts geplant; manuelle Dosen bleiben möglich (außer bei Pumpen mit Tageslimit). |
| Speicher | Pläne, Sperrzeiten, Parameter in NVS (`sched`). Fortschritt je Pumpe (zuletzt bearbeitete Dosis, Boost, Zähler) im EEPROM als A/B-Datensätze ab 0x640, mit einer Kopie im NVS (`r0`–`r4`) wie beim Laufzustand [oben](#dosierung-m2). Ein Start, der nur diese Kopie hat, holt die Dosen von davor nicht nach, denn sie können schon gelaufen sein. Geschrieben wird nur, wenn eine Dosis bearbeitet wurde. Grund und Zeit der zuletzt übersprungenen Dosis liegen im RAM; beim Start kommen sie aus der [Historie](#historie-m6) zurück (das neueste Überspringen der Pumpe an dem Tag, zu dem ihr Zähler gehört). |

Zeitplan als JSON (`PUT /api/v1/pumps/schedule?pump=1`; unbekannte Felder werden ignoriert, ein
GET-Ergebnis kann also bearbeitet zurückgeschickt werden):

```json
{"kind": "spread", "start": "08:00", "end": "20:00", "count": 12, "ml": 24,
 "days": {"mode": "daily"}, "power_loss": "skip_missed", "catch_up_min": 60}

{"kind": "times", "times": [{"time": "09:00", "ml": 5}, {"time": "21:30", "ml": 2.5}],
 "days": {"mode": "interval", "every": 2, "anchor": "2026-11-06"}}

{"kind": "none"}
```

Sperrzeiten (`PUT /api/v1/schedule/locks`):

```json
{"manual": "reject", "rules": [{"pumps": [1, 2], "gap_min": 5}]}
```

`"end"` braucht es nur bei mehr als einer Dosis; Einzelzeiten werden beim Speichern sortiert.
Fehler nennen die Stelle (`"entry": 2, "field": "ml"` für
die zweite Uhrzeit in sortierter Reihenfolge) bzw. bei 409 `conflict` die
kollidierenden Dosen (`"conflicts": [{"code": "collision_lock", "first": {…}, "second": {…}, "gap_min": 5}]`).
Weil jedes Speichern alle Zeitpläne zusammen prüft, kann der Grund im Plan einer anderen Pumpe
liegen: `"pump"` nennt sie, `"grid_min"` das Raster, gegen das die Uhrzeiten geprüft wurden.
Zeitpunkte kommen als UTC-Sekunden plus Ortszeit des Geräts (`"at"` + `"local"`), weil der
Browser in einer anderen Zeitzone sein kann.

Zeitpläne, Sperrzeiten und Boost bearbeitet die Weboberfläche (Pumpen-Detail, Einstellungen),
die Scheduler-Parameter das [Engineering-Menü](#engineering-menü-m6).

## Historie (M6)

Das Gerät zeichnet Ereignisse als 24-Byte-Einträge auf der LittleFS-Partition `storage` auf
(eine Datei pro UTC-Tag unter `/storage/hist`, Prüfsumme je Eintrag). Tage älter als die
Aufbewahrungszeit (Engineering-Menü, 30–90 Tage, ab Werk 90, Teil der Datensicherung) löscht es
stündlich, nach dem Verkürzen innerhalb einer Minute, ebenso Tage nach morgen, geschrieben bei
vorgehender Uhr. Geschrieben wird über eine Warteschlange in einem eigenen Task – Dosierung
und Zeitplan warten nie auf den Flash. Ohne gültige Uhrzeit wird nichts aufgezeichnet.
Bei rund 240 Dosen am Tag sind das etwa 6 KB pro Tag, 90 Tage ≈ 520 KB (Speicher 1,75 MB bei N8R8, 5,75 MB bei N16R8).
Die Tagesdateien dürfen höchstens drei Viertel der Partition belegen; würde ein neuer Eintrag das
überschreiten oder ist der Flash voll, löscht das Gerät zuerst die ältesten Tage – nie den Tag des
neuen Eintrags.
Werkseinstellungen löschen die Historie mit; einzeln löscht sie das Engineering-Menü und setzt
dabei auch die heutigen Mengen (und damit das Tageslimit) und die heute übersprungenen Dosen
zurück.

| `kind` | Inhalt |
|---|---|
| `dose`, `prime`, `drain`, `calib_run` | Ziel- und Ist-Menge, Ergebnis (`success`, `aborted`, `interrupted` – eine Dosis, die ein Stromausfall oder Absturz beendet hat, voll gezählt, `fault`, `locked`, `supply_missing`, `heartbeat_lost`, `max_duration`), Auslöser (`schedule`, `manual`, `api`, `boost`, `mqtt`); eine Dosis, die (teilweise) aus einem rechnerisch leeren Behälter kam, hat `from_empty`; beim Ergebnis `fault` ist `fault` die Ursache (`motor_open`, `driver_lost`, `driver_reset`, `driver_error`, `short_circuit`, `overtemperature`, `driver_unavailable`; fehlt in Einträgen von Firmware vor 0.1.8) |
| `skip` | ausgelassene Dosis des Zeitplans (`source` `schedule`) oder eine Dosis von Hand, die auf eine Sperrzeit gewartet hat und verworfen wurde (mit ihrer `source`, zählt nicht als ausgelassen), mit Grund (`missed` – das Gerät war aus, `collision_lock`, `pump_busy` oder `locked` – fällig, während eine andere Dosis der Pumpe darauf wartete, `daily_limit`, `delay_timeout`, `supply_missing`, `supply_low`, `container_empty` – pausiert bei leerem Behälter, `plan_changed` – sie wartete, und der inzwischen gespeicherte Zeitplan hat sie nicht mehr, …); nach einem Stromausfall oder einer Wartezeit ein Eintrag mit `count` |
| `container` | Behälter gesetzt oder nachgefüllt (`remaining_ml`, `capacity_ml`; `since_empty_ml`, wenn seit leer eine Menge dosiert oder ausgelassen wurde) |
| `calibration` | übernommene Kalibrierung (`ul_per_rev`, `measured_ml`, `target_ml`) |
| `tube` | Schlauchzähler gesetzt (`hours`) |
| `alarm` | Beginn eines Alarms: `container_low`, `container_empty` (bei 0 ml zusammen mit `container_low`, beide enden beim Nachfüllen), `tube_worn`, `driver_unavailable` (der Treiber einer Pumpe antwortet nicht), `rtc_fault` (das Uhrenmodul antwortet nicht oder hat keine gültige Zeit), `eeprom_fault`, `supply_missing`, `supply_low` (Pumpe 0 = Gerät); Treiberfehler, Tageslimit und ausgefallene oder verpasste Dosen stehen schon als Ergebnis bzw. ausgelassene Dosis drin |
| `alarm_end` | Ende eines Alarms, gleiche Codes |
| `boost` | `started` (`total_ml`, `days` oder `doses`), `cancelled` (von Hand, `done_ml` bis dahin), `finished` (von selbst: alle Dosen gegeben oder Zeitraum vorbei, `done_ml`) |
| `mode` | Betriebsart geändert (`mode`: `auto`, `manual_only`, `disabled`) |
| `schedule` | Zeitplan geändert (`set` mit `daily_ml` und `doses` pro Tag) oder gelöscht (`cleared`); derselbe Plan noch einmal gespeichert wird weder in den Flash geschrieben noch aufgezeichnet |
| `settings` | übrige Pumpeneinstellungen geändert; `changed` nennt die Gruppen (`name`, `speed`, `retract`, `daily_limit`, `container`, `thresholds`, `calibration`, `reminder`, `direction`, `on_empty`), bei geänderter Drehrichtung zusätzlich `direction` (`cw`/`ccw`, die neue) |
| `locks` | Sperrregeln geändert (Pumpe 0, `rules`) |
| `system` | Gerät (Pumpe 0): `boot` (`reason`: `power_on`, `restart`, `crash`, `watchdog`, `brownout`, …), `updated` (`version`, `from`), `restored` (Datensicherung), `time_set`, `cleared` (Verlauf gelöscht – der erste Eintrag danach), `settings` (`area`: `language`, `time` – Zeitzone oder Zeitserver, `led`, `name`), `network`, `mqtt`, `channels` (`pumps`), `engineering`, `password`, `key_added`, `key_removed`, `emergency` (ohne Netzwerk gestartet, siehe [Hardware](#hardware-m1)) |

`source` sagt, wer es war: `manual` = Weboberfläche (angemeldeter Browser), `api` = API-Schlüssel,
`mqtt` = Home Assistant/MQTT, `schedule` = Zeitplan (auch das Ende eines Boosts), `boost` =
Dosis mit Boost-Anteil; ohne `source` hat das Gerät es selbst festgestellt (Alarme, Start). Eine von Hand in der Weboberfläche ausgelöste Dosis ist damit `manual`. Was eine
Datensicherung beim Einspielen ändert, steht nur als `system`/`restored` im Verlauf.
Start und Firmwarewechsel werden nachgetragen, sobald die Uhrzeit gültig ist (RTC sofort,
sonst nach der ersten Zeitsynchronisation), mit dem Zeitpunkt des Starts.

Die CSV hat die Spalten `utc,local,kind,pump,source,code,target_ml,done_ml,value`; `done_ml`
eines Behälter-Eintrags ist die Menge seit leer; `value` ist die Pumpe, deren Sperrzeit
übergangen wurde, und `from_empty` (Dosis), die Ursache eines Fehlers (alle Läufe), der Inhalt (Behälter), µl pro Umdrehung (Kalibrierung), Stunden (Schlauch), die Anzahl
(ausgelassen), Tage bzw. negative Dosenzahl (Boost), die Betriebsart (Modus), Dosen pro Tag
(Zeitplan), die Zahl der Regeln (Sperrregeln), die geänderten Gruppen mit `+` verbunden, die
Drehrichtung als `direction(ccw)` (Einstellungen), Startgrund, Version oder der Bereich der
Einstellungen (System). Einträge von vor der Aufzeichnung der Gruppen und Bereiche haben keine.

## MQTT / Home Assistant (M6)

Ab Werk aus. In den Einstellungen (Profi) Broker eintragen; das Gerät verbindet sich, meldet sich
mit Last Will ab und baut die Verbindung nach Fehlern alle 10 s neu auf. Verschlüsselung:

| Einstellung | Verwendung |
|---|---|
| keine | Port 1883, nur im eigenen Netz |
| TLS, öffentliches Zertifikat | Port 8883, Server-Zertifikat gegen die in der Firmware enthaltene Liste öffentlicher Zertifizierungsstellen geprüft (z. B. Cloud-Broker) |
| TLS, eigenes CA-Zertifikat | Port 8883, gegen ein hochgeladenes CA-Zertifikat (PEM, z. B. vom eigenen Mosquitto mit selbst signiertem Zertifikat) |

Topics unter dem Basis-Topic (Standard: `lg-aquatic-life/<gerätetyp>/<werks-hostname>`, z. B.
`lg-aquatic-life/doser/lgal-doser-e4f5`), Zustände `retained`, Ereignisse nicht. Bekommt das Gerät
einen Namen, bleibt das Topic zunächst; „Topics auf den Gerätenamen umziehen“ (MQTT-Karte, sichtbar
solange das Topic vom Namen abweicht) setzt es auf `lg-aquatic-life/<gerätetyp>/<hostname>`. Nach
jeder Änderung des Basis-Topics löscht das Gerät beim Broker die gespeicherten (`retained`)
Nachrichten unter dem alten. Client-ID und Home-Assistant-IDs hängen an der MAC und ändern sich nie:

| Topic | Inhalt |
|---|---|
| `<basis>/status` | `online` / `offline` (Last Will) |
| `<basis>/state` | `{"critical","warning","conditions":["pump1_container_low","pump1_container_empty","rtc_fault","supply_missing",…]}` (ein leerer Behälter setzt `container_low` und `container_empty` sowie `critical`; ein [Dosis-Alarm](#zeitplan-m3) ist eines von `pump<n>_driver_unavailable` und `pump<n>_dose_failed`, beide `critical`, und `pump<n>_dose_missed`), auf Platine v1.1 zusätzlich `"supply_v"` (24-V-Versorgung in V, erneut ab 0,2 V Änderung) |
| `<basis>/pump/<n>/state` | `{"activity","total_ml","planned_ml","remaining_ml","since_empty_ml","days","next","schedule","amount_ml","tube_h","last"}` – bei Änderung, sonst alle 5 min; `total_ml` zählt eine Dosis an ihrem Ende, mit der geförderten Menge |
| `<basis>/event` | jedes Verlaufs-Ereignis einzeln (QoS 1), Felder wie `GET /api/v1/history` plus `"replay"`; siehe unten |
| `<basis>/pump/<n>/dose/set` | `PRESS` = eingestellte Menge, oder Menge in ml (`2.5`) – nur mit Steuerung |
| `<basis>/pump/<n>/amount/set` | Menge für `PRESS` in ml (1 ml, bis sie gesetzt wird; bleibt über einen Neustart erhalten) – nur mit Steuerung |
| `<basis>/pump/<n>/schedule/set` | `ON` / `OFF` – Betrieb automatisch / nur manuell (eine ausgeschaltete Pumpe bleibt aus) – nur mit Steuerung |
| `<basis>/pump/<n>/stop/set` | beliebig – Pumpe stoppen wie ihr Stopp-Knopf (verwirft auch eine Dosis, die auf eine Sperrzeit wartet) – nur mit Steuerung |
| `<basis>/update` | `{"installed_version","latest_version","release_url"?,"in_progress","update_percentage"}` für die Update-Entität; `latest_version` = installierte, solange keine neuere bekannt ist |
| `<basis>/update/set` | `install` – neuere Version der [Update-Quelle](#ota-update) installieren (nie eine freie Adresse) – nur mit Steuerung |
| `<basis>/ota/state` | Fortschritt wie `GET /api/v1/ota/status` (beim Start, alle 5 s, am Ende) |

Befehle (`…/set`) zählen nur, wenn sie ankommen, während das Gerät verbunden ist. Ein
gespeicherter (`retained`) Befehl kommt nach jedem Verbinden wieder und würde jedes Mal eine Dosis,
einen Stopp oder ein Update wiederholen; das Gerät ignoriert ihn und schreibt eine Warnung ins Log
(beim Broker löschen, z. B. `mosquitto_pub -r -n -t <topic>`). Home Assistant sendet seine Befehle
ohne Retain.

**Home-Assistant-Erkennung** (Standard an): ein Gerät „LGAL Doser XXXX“ per Device-Discovery
(`homeassistant/device/lgal_doser_xxxx/config`) mit je Pumpe Status, dosiert gesamt
(`total_increasing`, Tageswerte bildet Home Assistant), geplant heute, Vorrat, Menge seit
leerem Behälter, Reichweite in Tagen, nächste Dosierung und Pumpenschlauch-Betriebsstunden (Diagnose); dazu Alarm und
Warnung des Geräts, auf Platine v1.1 die Versorgungsspannung (Diagnose) sowie – mit Update-Quelle – die Update-Entität „Firmware“ (installierte und
neuere Version, Link zum Release, Fortschritt). Namen folgen der Gerätesprache und den Pumpennamen. Mit **Steuerung**
kommen je Pumpe Zeitplan-Schalter, Dosiermenge, „Dosieren“ und „Stoppen“ sowie
„Installieren“ an der Update-Entität hinzu (auch dann gesperrt, solange eine Pumpe läuft); ohne
Steuerung entfernt das Gerät diese Entitäten wieder und ignoriert Befehle. Startet Home
Assistant neu (`homeassistant/status` = `online`), sendet das Gerät Discovery und Zustände erneut.
Dosen über MQTT laufen wie manuelle Dosen (Tageslimit, Sperrzeiten, Behälter) und stehen
mit Quelle `mqtt` im Verlauf. Geplant heute und die Menge seit leer sind einfache Messwerte in mL
ohne Geräteklasse: Home Assistant erlaubt `volume` nur für Summen, und die Menge seit leer sinkt,
wenn ein Abbruch gutgeschrieben wird.

**Ereignisse** (`<basis>/event`, Funktionsbeschreibung 1 und 9): alle Einträge des
[Verlaufs](#historie-m6) – Dosen, ausgelassene Dosen, Füllen, Kalibrierung, Behälter,
Schlauch, Boost, Betriebsart, Zeitplan, Einstellungen, Alarme und Geräte-Ereignisse – gehen in
der Reihenfolge des Verlaufs raus, z. B. `{"utc":1794330000,"local":"2026-11-10 18:20:00","kind":"dose","pump":2,"source":"schedule","code":"success","target_ml":1.5,"done_ml":1.5,"replay":false}`.
Das Gerät merkt sich, bis wohin gesendet ist (NVS, höchstens einmal pro Minute geschrieben).
Nach einem Ausfall von Netz oder Broker oder einem Neustart folgen die im Verlauf gepufferten
Ereignisse (bis zur Aufbewahrungszeit) mit `"replay":true`, etwa 80 pro Sekunde; der Zeitplan
läuft davon unberührt weiter. Zustellung mindestens einmal: nach einem Neustart können die
Ereignisse der letzten Minute doppelt kommen (`utc`, `pump`, `kind` erkennen sie), und wenn die
Uhr zurückgestellt wird, die aus der Zeit, die sie vorging. Beim allerersten Start beginnt der
Strom mit dem aktuellen Zeitpunkt.

## Datensicherung (M6)

**Zeitplan pro Pumpe** (alle): im Pumpen-Detail als JSON-Datei exportieren und importieren, auch
auf eine andere Pumpe (`{"format":"lgal-doser-schedule","version":1,…,"schedule":{…}}`).

**Ganzes Gerät** (nur Engineering, Bereich F des Engineering-Menüs): eine Datei mit Gerätename und eigenem Hostname,
Sprache, Zeitzone, Zeitserver, LED-Nachtmodus, Netzwerk, allen Pumpen-Einstellungen inkl. Kalibrierung, Zeitplänen,
Sperrzeiten, Servicewerten, Hardware-Parametern (Ströme, Mikroschritte, Bestückung – diese wirkt nach einem Neustart), der Aufbewahrungszeit des Verlaufs und
den MQTT-Einstellungen samt CA-Zertifikat.
Behälterinhalt, Zähler und Verlauf gehören nicht dazu. Beim Export wählbar:

| Variante | Inhalt |
|---|---|
| ohne Passwörter | kein WLAN- und MQTT-Passwort, keine Zugangsdaten; beim Einspielen bleibt das gespeicherte WLAN-Passwort, wenn das Netz (SSID) gleich ist, und das MQTT-Passwort bei gleichem Broker und Benutzer |
| mit Passwörtern | zusätzlich WLAN- und MQTT-Passwort (Klartext) sowie Admin-Passwort und API-Schlüssel samt ihren Rechten (nur als PBKDF2- bzw. SHA-256-Hash, wie im Gerät gespeichert) |

Beim Einspielen zeigt die Seite Gerät, Firmware und Datum der Sicherung und lässt die Teile
wählen; Netzwerk und Zugangsdaten sind vorab abgewählt. Die Firmware prüft das ganze Dokument
(Format, Version, jeden Wert wie die einzelnen Endpunkte) bevor sie etwas übernimmt, und lehnt
es ab, solange eine Pumpe läuft. Sie prüft auch den Zustand nach dem Einspielen, wie bei jedem
Speichern eines Zeitplans: Zeitraster, Laufzeiten (Geschwindigkeit, Kalibrierung, Treiber),
Zeitpläne, Sperrzeiten und Tageslimits zusammen, für nicht gewählte Teile mit den aktuellen
Werten. Passen sie nicht, bleibt alles unverändert und die Antwort ist ein 409 mit dem Grund
(`pump`, `entry`, `conflicts`, `grid_min` wie unter [Zeitplan](#zeitplan-m3)); Geschwindigkeiten,
die die Mikroschritte der Sicherung nicht zulassen, werden abgelehnt wie im Engineering-Menü
(`speed_too_high`). Eine Dosis, die während des Einspielens fällig wird, startet gleich danach,
und eine, die schon wartet, wartet weiter, wenn auch der eingespielte Zeitplan sie hat.
Zugangsdaten melden alle ab; ein neues Netzwerk gilt 2 s nach der Antwort. Der
Engineering-Schlüssel (Hersteller) ist nie Teil der Sicherung.

## Engineering-Menü (M6)

Verstecktes Experten-Menü für den Hersteller (`#/engineering`, Funktionsbeschreibung 11):
erreichbar über den Engineering-Dialog (7× auf die Firmware-Version im Fuß klicken), jede
Anfrage braucht die Engineering-Freischaltung. Live-Werte fragt die Seite nur ab, solange
jemand Maus oder Tastatur benutzt – so sperrt das Gerät 15 min nach der letzten echten
Eingabe.

| Bereich | Inhalt |
|---|---|
| A · Mechanik | Dosier-Physik für alle Pumpen: Rückzug „Standard“, Kalibrier-Zielmenge, drei Geschwindigkeitsstufen (U/min mit ml/min und Schritten/s). Treiber pro Pumpe: Lauf- und Haltestrom, Mikroschritte, Vollschritte/U, Beschleunigung, Startgeschwindigkeit, Drehrichtung; wahlweise für alle bestückten Pumpen. Bestückung: welche Pumpen eingebaut sind (mindestens eine; bei Auslieferung und nach einem Werksreset die Werks-Bestückung aus `provision.py --pumps`, sonst alle Pumpen des Boards); eine nicht bestückte Pumpe wird nie angesprochen (keine Treiber-Abfrage, kein Zeitplan, kein Alarm, Dosieren → 409 `pump_not_fitted`) und ist in der Weboberfläche und in Home Assistant ausgeblendet, ihre Einstellungen bleiben erhalten. Wirkt nach einem Neustart (Speichern startet das Gerät neu). |
| B · Grenzen | Schlauch füllen und leeren: max. Dauer und Totmann-Timeout; kleinste Einzeldosis, Fenster des Tageslimits, Zeitplan-Raster, max. Verzögerung einer geplanten Dosis. |
| C · Wartung | Pumpenschlauch-Lebensdauer, Betriebsstunden pro Pumpe setzen/zurücksetzen. DS3231-Temperatur, Aging-Offset: mit Zeitserver automatischer Abgleich (Messung seit, Abweichung jetzt, letzte Korrektur), ohne Zeitserver Eingabe von Hand, Hinweis bei leerer Pufferbatterie. Verlauf: aufgezeichnete Tage und Größe, verlorene Ereignisse, Aufbewahrungszeit (30–90 Tage). |
| D · Diagnose | Raw-Stepper-Test (Schritte vor/zurück, höchstens 300 Umdrehungen, Frequenz, Stopp/Sofort-Stopp, Live-Position und StallGuard; an Behälter, Zeitplan und Verlauf vorbei). Treiberdiagnose: Statusflags (Kurzschluss, Übertemperatur, offene Spule, Stillstand, StealthChop, Stromstufe) und TMC2209-Rohregister. Systemtelemetrie inkl. UART-Statistik, Stack-Reserve je Task und EEPROM-Selbsttest. Gefahrenzone: Verlauf löschen, Netzwerk zurücksetzen (den Werksreset gibt es in der Wartung). |
| E · Firmware-Update | Update-Quelle (Adresse des Release-Manifests, leer = keine; Speichern prüft sofort) mit Modulvariante, unverschlüsseltes http erlauben (mit Warnung); Update von einer Adresse mit Fortschritt. |
| F · Datensicherung | Ganzes Gerät sichern und wiederherstellen (siehe [Datensicherung](#datensicherung-m6)). |

Der Werksreset (Wartungsseite oder Taster 10 s) stoppt alle Pumpen, löscht das EEPROM (Laufzustand von
Dosierung und Zeitplan: Zähler, Behälter, Schlauchstunden), NVS, die Datenpartition und den letzten
Absturzbericht und startet neu im Einrichtungsmodus.

## Taster und LED

| Taster (GPIO0) | Aktion beim Loslassen | LED während des Haltens |
|---|---|---|
| ≥ 3 s | Setup-WLAN für 30 min (auch zum Zurücksetzen des Admin-Passworts); ohne Webserver (Notbetrieb) stattdessen ein Neustart mit Netzwerk | Weiß |
| ≥ 10 s | Werkseinstellungen (Pumpen stoppen, EEPROM, NVS, Datenpartition und Absturzbericht löschen) | Rot |

Beim Einschalten gedrückt = ESP-Download-Modus (Hardware). Ein dauerhaft gedrückter
Taster löst nichts aus, solange er nicht einmal losgelassen wurde.

LED-Zustände, höchste Priorität zuerst:

| Farbe | Bedeutung |
|---|---|
| Rot, schnell blinkend | Alarm: Behälter leer (erfasst, 0 ml übrig), heute eine geplante Dosis wegen Tageslimit ausgelassen, letzter Lauf mit Treiberfehler, eine ausgefallene Dosis oder ein Treiber, der nicht antwortet ([Dosis-Alarm](#zeitplan-m3)), Uhrenmodul antwortet nicht, keine 24-V-Versorgung (Platine v1.1), Notbetrieb (drei Abstürze in Folge, das Gerät dosiert ohne Netzwerk) |
| Weiß, schnell blinkend | Firmware-Update läuft |
| Magenta pulsierend | Kalibrierung, Schlauch füllen oder leeren |
| Blau pulsierend | Pumpe läuft |
| Weiß, langsam pulsierend | Setup-WLAN an |
| Gelb, langsam blinkend | Warnung: Behälter fast leer (reicht weniger Tage als die Alarmschwelle, Standard 4), eine verpasste Dosis, Pumpenschlauch-Lebensdauer erreicht, kein Netz oder kein Webserver (die Pumpen dosieren weiter), keine gültige Uhrzeit, EEPROM antwortet nicht, 24-V-Versorgung unter 20 V (Platine v1.1) |
| Grün | bereit, per LAN oder WLAN verbunden |
| Weiß aufblendend | Start |

Die LED nutzt nur reine Farben, damit jeder Zustand eindeutig bleibt, auch wenn die Farbkanäle der
LED unterschiedlich hell sind: Die Farbe sagt, worum es geht (Rot Fehler, Gelb Warnung, Grün bereit,
Blau Pumpe läuft, Magenta Arbeit an einer Pumpe, Weiß das Gerät selbst), das Muster, wie dringend es
ist. Ein Pulsieren beginnt hell und ein Blinken beginnt eingeschaltet, sobald der Zustand auftritt –
so ist auch eine Dosis von 2 s zu sehen. Der grüne Chip der Leuchte ist deutlich heller als der rote
(Vorwiderstände Rot 1 kΩ, Grün/Blau 470 Ω), daher werden Gelb und Weiß mit weniger Grün gemischt:
Gelb mit 15 % Grün-Tastverhältnis, Weiß mit 30 % Grün und Blau (auf Platine d5v1 nach Augenmaß
eingestellt, `led.cpp`).

Ausgeschaltete Pumpen (Betrieb „aus“) lösen weder Alarm noch Warnung aus. Die Regel steht in
`doser/alarms.h` (Host-getestet); `main.cpp` wertet sie alle 2 s aus.

**Nachtmodus** (Einstellungen → Status-LED oder `PUT /api/v1/system/led`): dimmt das Bereit-Licht
(Grün) in einem Zeitfenster der Ortszeit, z. B. 22:00–07:00, oder schaltet es aus. Alarme,
Warnungen und laufende Vorgänge bleiben voll sichtbar; ohne gültige Uhrzeit bleibt das Licht hell.
Ab Werk aus.

## Meilensteine

- [x] **M0** Grundgerüst: Partitionen, Ethernet, Setup-WLAN, mDNS, OTA + Rollback, Wartungsseite, LED, Taster
- [x] **M1** Hardware-Ebene: TMC2209-UART, Schritt-Takte (RMT + MCPWM/PCNT), RTC, Raw-Stepper-Test
- [x] **M2** Dosier-Engine: Rückzug, Kalibrierung, Priming, Behälter, Tageslimit, Schlauch-Laufzeit; Mehrsprachigkeit (en/de)
- [x] **M3** Zeitplan, Zeitumstellung, Kollisionsschutz, Boost, Verhalten nach Stromausfall (mit Host-Tests)
- [x] **M4** WLAN-Client, Captive Portal, Ersteinrichtung, Auth, REST, WebSocket
- [x] **M5** WebUI (SPA, eingebettet ins Firmware-Image)
- [x] **M6** MQTT + Home-Assistant-Discovery, Historie, Backup, Engineering-Modus

Alle Meilensteine sind umgesetzt und mit Host-Tests, Fuzzer, Geräte-Mock und auf den Platinen v1.0
und v1.1 geprüft.

## Lizenz

- **Firmware und übrige Software:** GNU General Public License Version 3 oder neuer
  (GPL-3.0-or-later), Volltext in [LICENSE](../../LICENSE). Copyright © 2026 Lars Greiss / LG Aquatic Life.
  Zusatzerlaubnis nach GPLv3 Abschnitt 7: Die Firmware darf zusammen mit den nur als Binärdatei
  veröffentlichten Espressif-Bibliotheken (WLAN, PHY, Koexistenz, ROM) weitergegeben werden –
  sonst wäre ein GPL-Image mit ESP-IDF-WLAN streng genommen nicht verteilbar. Der Wortlaut steht
  am Anfang von [THIRD-PARTY-NOTICES.txt](../../THIRD-PARTY-NOTICES.txt).
- **Hardware** (Gehäuse/STL/STEP/3MF, Schaltplan, Platinenlayout, Gerber, Stückliste):
  Creative Commons BY-NC-SA 4.0, siehe [LICENSE-hardware.md](../../LICENSE-hardware.md). Nicht-kommerzielle
  Nutzung und Weitergabe unter gleichen Bedingungen mit Namensnennung; kommerzielle Nutzung nur mit
  schriftlicher Erlaubnis.
- **Fremdsoftware:** ESP-IDF, Espressif-Komponenten (mdns, mqtt, w5500), Mbed TLS und htm unter
  Apache 2.0; FreeRTOS, Preact, esp_littlefs, HTTP-Parser unter MIT; lwIP, littlefs, wpa_supplicant,
  TLSF, Picolibc unter BSD. Alle sind mit der GPLv3 vereinbar. Liste und Volltexte stehen in
  [THIRD-PARTY-NOTICES.txt](../../THIRD-PARTY-NOTICES.txt); `tools/third_party_notices.py` erzeugt die
  Datei aus den Lizenzdateien von ESP-IDF und den Komponenten neu (nach jedem ESP-IDF- oder
  Komponenten-Update ausführen und committen).
- **Im Gerät:** Die Firmware enthält beide Texte; die Wartungsseite verlinkt sie
  (`/ui/licenses/gpl-3.0.txt`, `/ui/licenses/third-party.txt`). So liegen die Hinweise auch bei
  einer Weitergabe nur der .bin-Datei bei, wie es MIT, BSD und Apache verlangen.
