# 🌡️ TempÜbersicht

Das hier ist ein kleines Temperaturübersichtsprogram speziell für meinen Vater designed. Die Fuktionen wurden selbst konzipiert. Der Rest ist komplett vibecoded, aber gut getestet. 

Temperatur-Datenlogger für beliebig viele **DS18B20**-Fühler auf dem **Olimex ESP32-POE-ISO**.
Die Messwerte werden dauerhaft auf einer **microSD-Karte** gespeichert und über eine Weboberfläche im
Heimnetz angezeigt – ganz ohne Cloud, App oder Internet.

**➡️ Installation: <https://blo-ck.github.io/TemperaturUebersicht/>** (Chrome oder Edge am PC, Board per USB anstecken, Knopf drücken – fertig)

**📖 Ausführliche Anleitung mit Verkabelung (Fühler, Alarm-LEDs, Pieper, Schalter) und Bedienung: <https://blo-ck.github.io/TemperaturUebersicht/anleitung.html>**

---

## Inhalt

1. [Einkaufsliste](#1-einkaufsliste)
2. [Verkabelung](#2-verkabelung)
3. [Software installieren](#3-software-installieren)
4. [Weboberfläche öffnen](#4-weboberfläche-öffnen)
5. [Erste Schritte](#5-erste-schritte)
6. [Updates](#6-updates)
7. [Probleme lösen](#7-probleme-lösen)
8. [Für Entwickler](#8-für-entwickler)

---

## 1. Einkaufsliste

| Teil | Hinweis |
| :--- | :--- |
| **Olimex ESP32-POE-ISO** | Das Board mit Netzwerkbuchse. Die „ISO“-Variante darf gleichzeitig an PoE und USB hängen. |
| **DS18B20-Temperaturfühler** | Am besten die wasserdichte Ausführung mit Edelstahlhülse und Kabel. Beliebig viele an einem Kabel möglich. |
| **Widerstand 4,7 kΩ** | Wird einmal benötigt (nicht pro Fühler). |
| **microSD-Karte** | Jede Größe ab 1 GB. Muss **FAT32** formatiert sein (Karten über 32 GB sind oft exFAT → am PC auf FAT32 umformatieren). |
| **Stromversorgung** | Entweder ein **PoE-Switch / PoE-Injektor** (dann reicht ein LAN-Kabel für Strom + Netzwerk) oder ein USB-Netzteil + separates LAN-Kabel. |
| **USB-Datenkabel** | Für die Erstinstallation. Je nach Board-Version Micro-USB oder USB-C. |
| Klemmen / Wago-Klemmen | Zum Zusammenführen der Fühlerkabel. |

## 2. Verkabelung

Alle Fühler werden **parallel** an dieselben drei Leitungen angeschlossen (rot an rot, schwarz an schwarz, gelb an gelb):

| Leitung | Anschluss am Board (UEXT-Buchse) | Fühler-Ader |
| :--- | :--- | :--- |
| **+3,3 V** | Pin 1 (`+3.3V`) | Rot |
| **Daten** | Pin 3 (`GPIO4`) | Gelb (manchmal Weiß) |
| **Masse** | Pin 2 (`GND`) | Schwarz |

**Wichtig:** Der **4,7-kΩ-Widerstand** gehört einmal zwischen **+3,3 V** und **Daten**. Ohne ihn werden keine Fühler gefunden.

Die **microSD-Karte** in den Kartenslot auf der Unterseite des Boards stecken.

> Bei sehr langen Kabeln (mehr als ca. 20 m insgesamt) oder vielen Fühlern kann ein kleinerer Widerstand (z. B. 2,2 kΩ) helfen.

## 3. Software installieren

Das geht komplett im Browser, ohne Programme zu installieren:

1. **Google Chrome** oder **Microsoft Edge** am PC/Laptop öffnen (Safari und Handys gehen nicht).
2. Das Board per **USB-Datenkabel** an den Computer anschließen.
3. **<https://blo-ck.github.io/TemperaturUebersicht/>** öffnen und auf **„Jetzt installieren“** klicken.
4. Den Anweisungen auf der Seite folgen (dort ist jedes englische Fenster auf Deutsch erklärt).

Die Installation dauert etwa 1–2 Minuten. Danach kann das USB-Kabel ab und das Board an seinen Platz.

> **Windows findet das Board nicht?** Dann fehlt der USB-Treiber:
> [CH340-Treiber herunterladen](https://www.wch-ic.com/downloads/CH341SER_EXE.html), installieren, Browser neu starten.

## 4. Weboberfläche öffnen

Board mit dem Netzwerk verbinden (LAN-Kabel zum Router / PoE-Switch) und ca. 15 Sekunden warten. Dann im Browser (auch am Handy) aufrufen:

**<http://tempuebersicht.local/>**

Funktioniert die Adresse nicht (manche Android-Handys und ältere Windows-Versionen), die IP-Adresse im Router nachschauen:
- **FRITZ!Box:** <http://fritz.box> → *Heimnetz → Netzwerk* → Eintrag `tempuebersicht` → IP-Adresse (z. B. `192.168.178.50`) im Browser eingeben.
- Tipp: In der FRITZ!Box beim Gerät „Diesem Netzwerkgerät immer die gleiche IPv4-Adresse zuweisen“ anhaken, dann bleibt die Adresse gleich – gut für ein Lesezeichen.

## 5. Erste Schritte

**Fühler benennen:** Unter *Einstellungen* erscheinen alle gefundenen Fühler. Um herauszufinden, welcher welcher ist, einen Fühler **in die Hand nehmen** – nach einigen Sekunden erscheint bei ihm „🔥 Erwärmt sich“. Dann einen Namen vergeben (z. B. „Vorlauf“, „Rücklauf“, „Außen“). Neue Fühler können jederzeit im laufenden Betrieb angesteckt werden.

**Gruppen:** Fühler lassen sich Gruppen zuordnen (z. B. „Heizkreis“, „Speicher“). Ein Fühler kann in mehreren Gruppen sein. In der Übersicht blendet man so ganze Gruppen ein und aus und sieht den Mittelwert der Gruppe.

**ΔT-Paare (Temperaturdifferenz):** Unter *Einstellungen → Temperaturdifferenzen (ΔT-Paare)* zwei Fühler (oder Gruppenmittelwerte) wählen, z. B. Vorlauf − Rücklauf. Die Differenz wird in der Übersicht live und als eigener Verlauf angezeigt.

**Im Diagramm:**
- **Mausrad** = zoomen, **Ziehen** = verschieben. Beim Herauszoomen werden automatisch ältere Daten nachgeladen.
- **Umschalt (⇧) gedrückt halten + ziehen** = Zeitbereich markieren → zeigt Mittelwert, Minimum, Maximum je Fühler für genau diesen Bereich.

**Export:** Unter *Auswertung & Export* lassen sich die Daten als CSV (für Excel / LibreOffice), JSON oder Bild herunterladen.

**Speicher:** Rohwerte und Minutenwerte werden so lange aufbewahrt wie unter *Einstellungen → Datenspeicherung* eingestellt. Stunden- und Tageswerte werden immer dauerhaft gespeichert. Die Daten werden alle 10 Sekunden auf die SD-Karte geschrieben – bei einem Stromausfall gehen also höchstens ein paar Sekunden verloren.

**Mehrere Geräte im selben Netz:** Unter *Einstellungen → Netzwerk* den „Hostname im lokalen Netz“ ändern (z. B. `keller`), dann ist das zweite Gerät unter `http://keller.local/` erreichbar.

## 6. Updates

Updates gehen ohne USB, direkt über die Weboberfläche:

1. Auf der [Release-Seite](https://github.com/Blo-cK/TemperaturUebersicht/releases) bei der neuesten Version die Datei **`tempuebersicht-…-update.bin`** herunterladen.
2. In der Weboberfläche *Einstellungen → Firmware-Update* öffnen, die Datei auswählen und auf *Update installieren* klicken.
3. Das Gerät startet neu, die Seite lädt sich nach ca. 10 Sekunden selbst neu.

Messdaten, Fühlernamen, Gruppen und Einstellungen bleiben erhalten.
Die installierte Version steht ebenfalls unter *Einstellungen → Firmware-Update*.

> Die Datei `…-komplett.bin` ist **nicht** für das Web-Update gedacht (wird abgelehnt), sondern nur für die USB-Installation.

## 7. Probleme lösen

| Problem | Lösung |
| :--- | :--- |
| **Keine Fühler gefunden** | 4,7-kΩ-Widerstand zwischen +3,3 V und Daten vorhanden? Adern vertauscht (Daten = Gelb)? Einzelne Fühler nacheinander testen – ein defekter Fühler kann den ganzen Strang stören. |
| **Fühler fallen zeitweise aus** | Wackelkontakt in den Klemmen prüfen. Bei langen Kabeln kleineren Widerstand (2,2 kΩ) probieren. |
| **„SD-Karte fehlt“ / keine Daten gespeichert** | Karte richtig eingesteckt? Am PC auf **FAT32** formatieren (nicht exFAT/NTFS). |
| **Weboberfläche nicht erreichbar** | LAN-Kabel steckt, Link-LED an der Buchse leuchtet? IP-Adresse im Router nachsehen (siehe Abschnitt 4). Board einmal stromlos machen. |
| **Uhrzeit falsch** | Das Gerät holt die Zeit aus dem Internet. Ohne Internet übernimmt es die Uhrzeit vom Browser, sobald die Seite geöffnet wird. |
| **Gerät hängt** | *Einstellungen → Datenspeicherung → ⏻ Neustart* (speichert vorher alle Messwerte). |

Bei Fragen und Fehlern: [Issue auf GitHub öffnen](https://github.com/Blo-cK/TemperaturUebersicht/issues).

---

## 8. Für Entwickler

### Aufbau

```text
platformio.ini          PlatformIO-Konfiguration (pioarduino 54.03.21 = Arduino-Core 3.2.1)
include/config.h        Pins (1-Wire GPIO 4, SD 1-Bit), Intervalle, Limits
src/main.cpp            Start & Mess-Task
src/sensor_manager.*    1-Wire-Erkennung, Namen, Gruppen, ΔT-Paare
src/time_series_store.* Zeitreihen (12-Byte-Datensätze: Roh/Minute/Stunde/Tag) auf SD
src/network_manager.*   Ethernet, mDNS, NTP
src/web_api.*           REST-API, Export, OTA-Update
data/                   Weboberfläche (wird beim Bauen gzip-komprimiert in die Firmware eingebettet)
tools/embed_web.py      Erzeugt include/web_assets.h und setzt die Firmware-Version
installer/index.html    Web-Installer-Seite (ESP Web Tools)
```

### Bauen & flashen

```bash
python3 -m venv .venv
.venv/bin/pip install platformio "click<8.2"    # click < 8.2 wegen esptool 5.0.0
.venv/bin/pio run -t upload                     # bauen + per USB flashen
.venv/bin/pio device monitor                    # serielle Ausgabe (115200 Baud)
```

Ein separates `uploadfs` ist nicht nötig – die Weboberfläche steckt in der Firmware.

### Release veröffentlichen

```bash
git tag v1.2.0
git push origin v1.2.0
```

Die GitHub Action (`.github/workflows/release.yml`) baut dann die Firmware, legt ein Release mit
`…-komplett.bin` und `…-update.bin` an und aktualisiert den Web-Installer auf GitHub Pages.

## Lizenz

Copyright (C) 2026 Robert

Dieses Projekt ist freie Software: Sie können es unter den Bedingungen der
**GNU General Public License**, wie von der Free Software Foundation veröffentlicht,
weitergeben und/oder modifizieren – entweder gemäß Version 3 der Lizenz oder
(nach Ihrer Wahl) jeder späteren Version (`GPL-3.0-or-later`).

Wer die Firmware oder veränderte Fassungen davon weitergibt, muss den Quellcode
ebenfalls unter der GPL zur Verfügung stellen. Der vollständige Lizenztext steht in
[`LICENSE`](LICENSE).

Verwendete Bibliotheken behalten ihre eigenen Lizenzen
(ArduinoJson: MIT, OneWireNg: BSD-2-Clause, Arduino-ESP32: LGPL-2.1, ESP-IDF: Apache-2.0).
