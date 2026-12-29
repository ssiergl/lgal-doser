<!-- SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life -->
<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# LGAL Doser – Nachbau-Anleitung

*[English](../build-guide.md) · Deutsch*

Diese Anleitung beschreibt, wie man die Dosierpumpe selbst aufbaut: Teile, elektrische
Sicherheit, Firmware aufspielen, Inbetriebnahme und Test. Sie richtet sich an Bastler, die
löten, mit einem Multimeter messen und ein Python-Skript auf der Kommandozeile starten können.

> **Stand:** Die Platinen v1.0 (11/2026) und v1.1 (12/2026) sind gebaut, die Firmware ist fertig
> und läuft auf beiden. KiCad-Projekt, Stückliste, Gerber-Daten und Gehäuse
> (OpenSCAD-Quelle und STL-Dateien) beider Platinen liegen in
> [`hardware/`](../../hardware/).

> **Dosierfehler können Tiere töten.** Ein selbst gebautes Gerät erst ausgiebig ohne Tiere
> testen (Abschnitt [Probelauf](#8-probelauf-ohne-tiere)). Nachbau und Betrieb auf eigene
> Verantwortung, siehe [Sicherheit und Haftung](../../README.de.md#sicherheit-und-haftung).

## Inhalt

1. [Teileliste](#1-teileliste)
2. [Werkzeug](#2-werkzeug)
3. [Elektrische Sicherheit](#3-elektrische-sicherheit)
4. [Platine aufbauen und prüfen](#4-platine-aufbauen-und-prüfen)
5. [Firmware aufspielen und provisionieren](#5-firmware-aufspielen-und-provisionieren)
6. [Zusammenbau](#6-zusammenbau)
7. [Inbetriebnahme und Test](#7-inbetriebnahme-und-test)
8. [Probelauf ohne Tiere](#8-probelauf-ohne-tiere)

## 1. Teileliste

Mengen für ein Gerät mit fünf Pumpen. Die Beispiel-Teilenummern zeigen den Typ; gleichwertige
Teile anderer Hersteller passen ebenso.

### Platine

Es gibt zwei Versionen, auf beiden läuft dieselbe Firmware. v1.1 ist die neuere: Sie ist kleiner,
braucht keinen Umbau (v1.0 braucht zwei zusätzliche Drähte, siehe [unten](#tmc2209-treiber)) und
misst ihre 24-V-Versorgung, sodass das Gerät eine fehlende oder zu niedrige meldet. Jede Version
hat ihr eigenes Gehäuse. Alle Bauteile (Widerstände, Kondensatoren, Dioden, Transistoren,
Spannungsregler, Sicherung, Steckverbinder und Buchsenleisten) sind bedrahtet; die Stückliste
(englisch) nennt sie mit Referenzen, Werten, Footprints und Beispiel-Teilenummern:

| Version | Bauteile | Stückliste | Gerber- und Bohrdaten | Gehäuse |
|---|---|---|---|---|
| v1.1 (12/2026) | 70 | [`bom.csv`](../../hardware/d5v1/pcb/v1.1/bom.csv) | [`gerber/`](../../hardware/d5v1/pcb/v1.1/gerber/) | [`enclosure/v1.1/`](../../hardware/d5v1/enclosure/v1.1/) |
| v1.0 (11/2026) | 72 | [`bom.csv`](../../hardware/d5v1/pcb/v1.0/bom.csv) | [`gerber/`](../../hardware/d5v1/pcb/v1.0/gerber/) | [`enclosure/v1.0/`](../../hardware/d5v1/enclosure/v1.0/) |

Auf der Platine sitzen unter anderem: der 24-V-Eingang mit Hohlbuchse (5,5 × 2,1 mm, Plus innen),
Sicherung 3,15 A träge, Verpol- und Überspannungsschutz, die Spannungsregler RECOM R-78E5.0
(5 V) und R-78E3.3 (3,3 V), der Taster Multimec 3FTH9 und die Buchsenleisten für die
Steckmodule. Die 3-poligen Stiftleisten J11–J15 (GPIO 7, 15–18) der Platine v1.0 sind optional:
Sie sind für spätere Erweiterungen da, die Firmware nutzt sie nicht.

### Module und Geräteteile

| Pos. | Anzahl | Teil | Typ / Beispiel | Hinweis |
|---|---|---|---|---|
| 1 | 1 | Platine LGAL Doser v1.1 oder v1.0 | mit den Teilen aus ihrer Stückliste | siehe [oben](#platine) |
| 2 | 1 | ESP32-S3-Board (U1) | Waveshare ESP32-S3-DEV-KIT-N16R8 | 16 MB Flash, 8 MB PSRAM; vor dem Einstecken flashen, die USB-Buchse ist im Gehäuse nicht erreichbar. Zu N8R8 und N32R8 siehe [technische Doku](technik.md#modulvarianten) |
| 3 | 5 | Schrittmotortreiber TMC2209-StepStick (U4–U8) | z. B. Ulegqin TMC2209 V2.0, mit Kühlkörper | Steckrichtung: EN auf das eckige Pad (Markierung „EN“); Sense-Widerstand prüfen (siehe [unten](#tmc2209-treiber)) |
| 4 | 1 | Ethernet-Modul W5500 | USR-ES1 (z. B. Joy-IT SBC-USR-ES1) | Reihenabstand 20,32 mm prüfen |
| 5 | 1 | Uhrmodul DS3231 mit AT24C32-EEPROM | beliebiges DS3231-Modul; für das Gehäuse der Platine v1.1 der Typ ZS-042 (etwa 38 × 22 mm) | Platine v1.1: steht in einer Tasche des Gehäuses; Platine v1.0: flach aufgesteckt |
| 6 | 1 | Anschluss des Uhrmoduls | Platine v1.1: Kabel, JST-XH-Stecker 4-polig auf 2,54-mm-Buchsen; Platine v1.0: gerade Stiftleiste 1 × 4, 2,54 mm | v1.1: **nach der Beschriftung verdrahten**, J10 hat 3,3 V, SDA, SCL, GND in dieser Reihenfolge, das Modul eine andere; v1.0: die Stiftleiste an die 4er-Lochreihe des Moduls löten |
| 7 | 1 | Pufferbatterie für das Uhrmodul | LIR2032 (3,6 V, Akku) | eine CR2032 **nur nach Auslöten der Ladediode** am Modul, siehe [Sicherheit](#3-elektrische-sicherheit) |
| 8 | 1 | RGB-Leuchte, gemeinsame Anode, mit Stecker | Mentor 2660.8302 | Steckerbelegung vor dem Anschließen prüfen; im Gehäuse für Platine v1.1 ist ihr Kabel zu kurz, dazu eine 2 × 2-Verlängerung (2,54 mm, Buchse auf Stifte, etwa 10 cm) |
| 9 | 5 | Schlauchpumpe mit Schrittmotor | Kamoer KPHM100-ST | 24 V, 1,0 A, 200 Vollschritte/U, ohne Getriebe; Kabel mit JST-XH-Stecker 4-polig |
| 10 | 1 | Netzteil 24 V DC, Schutzkleinspannung (SELV) | Mean Well GST60A24-P1J (24 V / 2,5 A / 60 W) | Hohlstecker 5,5 × 2,1 mm, Plus innen |
| 11 | 1 | Netzkabel C13 (Kaltgerätekabel) | – | für das Netzteil |
| 12 | 1 | Gehäuse | STL-Dateien in [`hardware/d5v1/enclosure/`](../../hardware/d5v1/enclosure/), je Platinenversion | Schrauben, Gewindeeinsätze und andere Kleinteile: siehe die [Gehäuse-README](../../hardware/d5v1/enclosure/README.md) (englisch) |
| 13 | – | Pumpenschlauch BPT 3 × 5 mm als Ersatz, Dosierschläuche, Rückschlagventile, Halter am Becken | – | Rückschlagventil oder Schlauchende über dem Wasserspiegel |
| 14 | 1 | Aufkleber für das Typenschild | – | Geräte-Passwort und Name des Setup-WLANs |

Pinbelegung und Schaltung sind festgelegt, siehe [CLAUDE.md](../../CLAUDE.md).

## 2. Werkzeug

- Lötstation, Lötzinn, Entlötlitze
- Multimeter (Spannung, Durchgang)
- USB-Kabel für das ESP-Board und ein Rechner mit Python 3 (für `esptool` und die Skripte);
  zum Selbstbauen der Firmware ESP-IDF v6.1.1 (siehe [technische Doku](technik.md#toolchain))
- Messbecher oder Spritze mit 0,1-ml-Teilung zum Kalibrieren
- 3D-Drucker für das Gehäuse (oder ein eigenes Gehäuse)

## 3. Elektrische Sicherheit

Die Dosierpumpe selbst arbeitet nur mit **24 V Gleichspannung**. Gefährlich ist die
Kombination aus Netzteil, Wasser und Salz:

- **Netzteil:** nur ein fertiges, geprüftes Netzteil mit CE-Kennzeichnung und
  Schutzkleinspannung (SELV) verwenden, kurzschluss- und überlastfest, 24 V mit mindestens
  2,5 A (60 W), z. B. das aus der Stückliste. Die Netzseite (230 V) nie selbst bauen oder öffnen.
- **Absicherung:** Zusätzlich zum Schutz im Netzteil hat die Platine eine Sicherung im
  24-V-Eingang (F1, 3,15 A träge, TR5), damit ein Fehler auf der Platine (z. B. ein defekter
  Treiber) keinen Brand auslösen kann. Nur durch denselben Wert ersetzen, nie überbrücken.
  Dahinter sitzen Verpolschutz und eine TVS-Diode gegen Überspannung.
- **Fehlerstrom-Schutzschalter:** Das Netzteil an einer Steckdose mit FI (RCD, 30 mA)
  betreiben – am Aquarium ohnehin Pflicht für alle Geräte.
- **Wasser:** Gerät und Netzteil oberhalb des Wasserspiegels und außerhalb von Spritzwasser
  aufstellen, Kabel mit Tropfschlaufe verlegen, Salzkriechen beachten. Keine Schläuche über das
  Gerät führen.
- **Motoren nie unter Spannung an- oder abstecken.** Ein TMC2209 kann dabei sofort
  zerstört werden. Vorher das Netzteil ziehen.
- **StepSticks richtig herum** einsetzen (Beschriftung GND/VM bzw. EN beachten); falsch
  herum zerstört sie und kann die Platine beschädigen.
- **Pufferbatterie:** Viele DS3231-Module laden die Batterie über eine Diode und sind für einen
  LIR2032-Akku gedacht. Eine nicht wiederaufladbare **CR2032 darf nur ohne diese Ladediode**
  eingesetzt werden, sonst kann sie auslaufen oder platzen.
- **Erst messen, dann bestücken:** siehe nächster Abschnitt.

## 4. Platine aufbauen und prüfen

1. Platine nach der Stückliste ihrer Version bestücken (siehe [oben](#platine)); die Referenzen
   stehen im Bestückungsdruck. Polung der Elkos und Kathode der Dioden beachten. ESP-Board,
   StepSticks, Ethernet- und RTC-Modul noch **nicht** einstecken.
2. **Sichtprüfung:** Lötbrücken, kalte Lötstellen, Polung der Bauteile.
3. **Ohne Spannung messen:** kein Kurzschluss zwischen 24 V und GND, 5 V und GND, 3,3 V und GND.
4. **Erster Strom ohne Module:** 24 V anlegen (am besten über ein Labornetzteil mit
   Strombegrenzung) und 5 V sowie 3,3 V an den Buchsenleisten nachmessen.
5. Spannung wieder trennen.

### TMC2209-Treiber

- **UART-Umbau (Platine v1.0):** pro Treiber-Bus einen Draht von GPIO 4 (Bus A) und GPIO 5
  (Bus B) an die PDN_UART-Leitung der Treiber legen, siehe
  [Platine](../../hardware/d5v1/pcb/README.md#rework-rx-lines-of-the-driver-uart) (englisch). Ohne
  diese Drähte bekommt die Firmware keine Antworten von den Treibern.
- Die Treiber werden ausschließlich per UART konfiguriert. Ein Poti oder VREF muss nicht
  eingestellt werden, Jumper für Mikroschritte gibt es nicht: Die Adressen 0–3 (Bus A) und 0
  (Bus B) sind auf der Platine fest verdrahtet.
- **Sense-Widerstand prüfen:** Die Firmware rechnet die Motorströme mit 0,11 Ω (bei diesen
  Modulen üblich, Aufdruck meist `R110`). Steht dort ein anderer Wert, stimmen die Ströme nicht
  – dann vor dem ersten Motorlauf ein Issue eröffnen.
- Kühlkörper aufkleben.

## 5. Firmware aufspielen und provisionieren

Das ESP-Board ist im fertigen Gerät nicht per USB erreichbar. Die erste Firmware wird deshalb
**vor dem Einstecken** in die Platine aufgespielt, danach laufen alle Updates über das Netz.

Jedes Gerät braucht ein eigenes Geheimnis, aus dem es Geräte-Passwort und
Engineering-Schlüssel ableitet. Dafür gibt es zwei Wege:

**A – mit eigenem Hersteller-Master (empfohlen, wenn man mehrere Geräte baut):**

1. Einmalig eine Datei `factory.secret` mit einer langen Zufallszeile im Projektordner anlegen
   und sicher aufbewahren:

   ```bash
   (umask 077; python3 -c "import secrets; print(secrets.token_hex(32))" > factory.secret)
   ```

   Durch `umask 077` kann nur das eigene Benutzerkonto sie lesen.

2. Firmware flashen – aus einem Release die Gesamtdatei passend zu Board und Modul
   (`d5v1` = LGAL Doser 5, Platinen v1.0 und v1.1):

   ```bash
   python -m esptool --chip esp32s3 write-flash 0x0 lgal_doser-0.1.0-d5v1-N16R8-full.bin
   ```

   oder selbst gebaut mit `idf.py -p /dev/cu.usbmodem* flash`.

3. Provisionieren (schreibt das Geräte-Geheimnis und zeigt die Werte fürs Typenschild):

   ```bash
   python3 tools/provision.py -p /dev/cu.usbmodem*
   ```

   **Für Platine v1.1 `--board-rev 1.1` anhängen;** ohne behandelt die Firmware die Platine als
   v1.0 und misst die 24-V-Versorgung nicht. Sind weniger Pumpen eingebaut, z. B.
   `--pumps 1,2,3` anhängen: Das Gerät startet dann mit genau diesen Pumpen, auch nach einem
   Werksreset.

   Die Werte lassen sich später jederzeit aus der MAC-Adresse neu berechnen
   (`tools/ap_password.py <MAC> --engineering`).

**B – ohne Master (Einzelstück):** Beim ersten Start erzeugt das Gerät selbst ein zufälliges
Geheimnis und zeigt **Geräte-Passwort und Engineering-Schlüssel ein einziges Mal** auf der
seriellen Konsole. Damit diese Ausgabe nicht verloren geht, nach dem Flashen nicht sofort
starten, sondern erst den Monitor öffnen:

```bash
python -m esptool --chip esp32s3 --after no-reset write-flash 0x0 lgal_doser-0.1.0-d5v1-N16R8-full.bin
```

```bash
idf.py -p /dev/cu.usbmodem* monitor
```

Der Monitor startet das Board neu, die Werte erscheinen beim ersten Start. Beide sofort
notieren: Niemand kann sie neu berechnen. Provisionieren nach Weg A ersetzt sie später.

Danach: **Typenschild** mit Geräte-Passwort und Setup-WLAN-Name (`LG-Aquatic-Life-Setup-XXXX`)
beschriften und ins Gehäuse kleben. Den Engineering-Schlüssel getrennt aufbewahren, er gehört
nicht aufs Typenschild.

Einzelheiten und Hintergründe: [technische Doku, Erstinbetriebnahme](technik.md#erstinbetriebnahme-einmalig-per-usb-vor-dem-einbau).

## 6. Zusammenbau

1. Spannung aus. ESP-Board, StepSticks (richtig herum, mit Kühlkörper), Ethernet- und RTC-Modul
   (mit Batterie) einstecken. Bei Platine v1.1 kommt das RTC-Modul mit seinem Kabel an J10.
2. Platine, Pumpen, Taster und LED ins Gehäuse setzen. Beim Gehäuse für Platine v1.1 ist die
   Reihenfolge fest: zuerst die Pumpen an die Frontplatte, zuletzt die Platine, siehe
   [Druck und Teile](../../hardware/d5v1/enclosure/README.md#print-and-parts) (englisch).
3. **Pumpen anschließen:** Pumpe 1 ist von vorne gesehen die linke; jede Pumpe in den Stecker mit
   ihrer Nummer auf der Platine stecken (das Gehäuse v1.0 zeigt die Nummern auch unter den Köpfen).
4. Typenschild einkleben, LAN-Kabel einstecken, zuletzt das Netzteil.

## 7. Inbetriebnahme und Test

1. **Start:** Die LED blendet weiß auf und pulsiert dann langsam weiß (Setup-WLAN an).
2. **Einrichten** wie in der [Bedienungsanleitung](benutzer.md#3-ersteinrichtung) beschrieben.
3. **Engineering-Menü öffnen:** in der Oberfläche 7× schnell auf die Firmware-Version im Fuß
   klicken und den Engineering-Schlüssel eingeben.
4. **Bestückung** (Bereich A): Sind weniger als fünf Pumpen eingebaut und wurde ohne `--pumps`
   provisioniert, die fehlenden abwählen. Das Gerät startet danach neu.
5. **Treiber prüfen** (Bereich D): Alle bestückten Treiber müssen antworten, ohne Fehlerflags
   (Kurzschluss, Übertemperatur, offene Spule).
6. **Pumpen einzeln fahren** (Bereich D, Raw-Test): ein paar Umdrehungen vorwärts. Läuft eine
   Pumpe falsch herum, in der Ansicht Profi unter Pumpe → Einstellungen die **Drehrichtung**
   umstellen und mit „Halten zum Füllen“ im Kalibrier-Assistenten prüfen.
7. **Uhr:** Einstellungen → Uhrzeit zeigt Quelle „Zeitserver“ und das Uhrenmodul ohne Warnung.
8. **24-V-Versorgung (Platine v1.1):** Die Wartung zeigt „Versorgung“ mit etwa 24 V. Fehlt die
   Zeile, wurde ohne `--board-rev 1.1` provisioniert.
9. **Alle Pumpen kalibrieren**, siehe [Bedienungsanleitung](benutzer.md#64-kalibrieren).

## 8. Probelauf ohne Tiere

Bevor das Gerät an ein Becken mit Tieren kommt:

1. Behälter mit Wasser, Schlauchenden in Messbecher.
2. Für jede Pumpe einen Zeitplan und ein Tageslimit einstellen und mindestens 24 Stunden laufen
   lassen.
3. Die geförderten Mengen nachmessen und mit dem Verlauf vergleichen; Abweichungen über einige
   Prozent → neu kalibrieren, Schlauch prüfen.
4. Einen Stromausfall simulieren (Netzteil ziehen, nach einigen Minuten wieder einstecken) und
   prüfen, dass das Gerät sich wie eingestellt verhält (verpasste Dosen auslassen oder
   nachholen) und die Uhrzeit stimmt.
5. Erst dann mit den echten Lösungen und anfangs reduzierten Mengen starten, die Wasserwerte in
   den ersten Tagen öfter messen.

Fehler beim Nachbau oder in der Firmware bitte als Issue melden; Sicherheitslücken nicht
öffentlich, sondern wie in [SECURITY.md](../../SECURITY.md) beschrieben.
