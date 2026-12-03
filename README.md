# TempÜbersicht – Olimex ESP32-POE-ISO Datenlogger & Web-Dashboard

Vollständig lokales, hochskalierbares Temperatur-Monitoring für beliebig viele **DS18B20** (1-Wire) Sensoren auf dem **Olimex ESP32-POE-ISO** mit **microSD-Langzeitarchivierung** und **PoE/LAN-Webserver**.

## Features

- **100 % lokal über LAN/PoE:** Keine Cloud, keine externen CDNs – funktioniert auch im isolierten Offline-Netz (inkl. automatischem Browser-Uhrzeit-Fallback neben NTP).
- **Stufenlose Gesamt-Skalierung (`UI-Zoom`):** Komplettes `rem`-Layout inkl. mitwachsender HiDPI-Canvas-Graphen (`70 %` – `200 %` per Schieberegler oder `Alt +` / `Alt -` / `Alt 0`, Hell-/Dunkelmodus).
- **SD-Karten-Lebensdauer-Optimierung:** Messpunkte werden im ESP-RAM gesammelt und gebündelt (Default: alle 5 Min.) im kompakten **12-Byte-Binärformat** auf die microSD geschrieben.
- **4-stufige Datenreduktion (`Min / Max / Avg`):** Einstellbare Schwellwerte für Rohdaten (`Default 10 s`), `1×/Minute`, `1×/Stunde` und `1×/Tag` inkl. Live-Speicherreichweiten-Rechner.
- **Mehrfach-Gruppen, Grenzwerte & Auswertung:**
  - Beliebig viele Gruppen/Tags gleichzeitig pro Sensor
  - Hauptgraph umschaltbar zwischen Einzelwerten, Gruppen-/Gesamtmittelwerten und kombinierter Ansicht
  - Eigene Gruppen-Unterseite mit Gruppenmittelwert + Einzelsensoren je Gruppe
  - Fingerwärme-Erkennung (`🔥 Erwärmt sich`) zum einfachen Zuordnen neuer Sensoren
  - Farbliche Unter-/Obergrenzen-Warnungen
  - Auswertungsseite mit Extremwerten, Trends, `ΔT`-Differenzrechner und Streaming-Export (`CSV Excel DE`, `CSV Standard`, `JSON`, `PNG`)

## Projektstruktur

```text
TempÜbersicht/
├── platformio.ini                # PlatformIO Konfiguration (esp32-poe-iso, OneWireNg, ArduinoJson)
├── include/
│   ├── config.h                  # Pins (GPIO 4, 1-Bit SD_MMC), Intervalle & Limits
│   ├── network_manager.h         # LAN/PoE (DHCP / Statische IP), mDNS & NTP/Browser-Uhrzeit
│   ├── sensor_manager.h          # 1-Wire Auto-Discovery, Mehrfach-Gruppen & Grenzwerte
│   ├── time_series_store.h       # 4-stufiger 12-Byte-Zeitreihenspeicher & SD-Reichweitenrechner
│   └── web_api.h                 # REST-API & Streaming-Datenexport
├── src/
│   ├── main.cpp                  # Systemstart & FreeRTOS Hintergrund-Mess-Task
│   ├── network_manager.cpp
│   ├── sensor_manager.cpp
│   ├── time_series_store.cpp
│   └── web_api.cpp
└── data/                         # Web-Oberfläche (LittleFS)
    ├── index.html
    ├── style.css
    └── app.js
```

## Hardware-Anschluss (Olimex ESP32-POE-ISO)

| Signal | UEXT-Box (Kerbe links) | Breadboard | Wago | DS18B20 Sensor |
| :--- | :--- | :--- | :--- | :--- |
| **+3.3V** | Oben links (`+3.3V`) | Zeile 1 (`1a`–`1e`) | Wago 1 | Rot |
| **DATA** | Links, 2. von oben (`GPIO4`) | Zeile 5 (`5a`–`5e`) | Wago 2 | Gelb / Weiß |
| **GND** | Oben rechts (`GND`) | Zeile 10 (`10a`–`10e`) | Wago 3 | Schwarz |

- **Pull-Up-Widerstand:** `4,7 kΩ` bis `5,1 kΩ` zwischen Breadboard `1c` (`3.3V`) und `5c` (`DATA`).
- **microSD-Karte:** FAT32-formatiert im Onboard-Slot (nutzt 1-Bit SDMMC über `GPIO 2, 14, 15` – konfliktfrei zu `GPIO 4`).

## Installation & Flashen (PlatformIO)

```bash
# 1. Lokale Python-Umgebung mit PlatformIO einrichten
python3 -m venv .venv
.venv/bin/pip install platformio "click==8.1.8"

# 2. Firmware kompilieren & flashen
.venv/bin/pio run -t upload --upload-port /dev/ttyUSB0

# 3. Web-Oberfläche (data/) ins LittleFS-Dateisystem flashen
.venv/bin/pio run -t uploadfs --upload-port /dev/ttyUSB0

# 4. Seriellen Monitor starten (zeigt vergebene LAN-IP)
.venv/bin/pio device monitor
```

Danach ist das Web-Dashboard im lokalen Netzwerk erreichbar unter `http://tempuebersicht.local/` bzw. der angezeigten IP-Adresse.
