// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert

#pragma once
#include <Arduino.h>

// ============================================================================
// Hardware- & System-Konfiguration (Olimex ESP32-POE-ISO)
// ============================================================================

// 1-Wire Bus auf GPIO 4 (UEXT Pin 3 / EXT1 Pin 9 – konfliktfrei zu SD & ETH)
constexpr uint8_t ONE_WIRE_BUS_PIN = 4;

// Alarm-Ausgänge (alle an der UEXT-Buchse, frei von ETH/SD/Strapping-Problemen beim Booten)
constexpr uint8_t ALARM_LED_HIGH_PIN = 13;  // UEXT Pin 6  – LED "zu heiß"  (Max-Grenze überschritten)
constexpr uint8_t ALARM_LED_LOW_PIN  = 5;   // UEXT Pin 10 – LED "zu kalt"  (Min-Grenze unterschritten)
constexpr uint8_t ALARM_BUZZER_PIN   = 16;  // UEXT Pin 5  – gemeinsamer Pieper (über Transistor)
// Stumm-Taster: BUT1 auf dem Board (GPIO34, Pull-up auf dem Board, gedrückt = LOW).
// Ein externer Taster wird parallel angeschlossen: GPIO34 ── Taster ── GND
constexpr uint8_t ALARM_MUTE_BUTTON_PIN = 34;
constexpr uint32_t ALARM_TEST_DURATION_MS = 3000;

// Schalter-Eingänge (interner Pull-up: Schalter verbindet den Pin mit GND = "EIN")
constexpr size_t SWITCH_COUNT = 2;
constexpr uint8_t SWITCH_PINS[SWITCH_COUNT] = {32, 33};
constexpr const char* SWITCH_DEFAULT_NAMES[SWITCH_COUNT] = {"Schalter 1", "Schalter 2"};  // änderbar in den Einstellungen
constexpr const char* SWITCH_DEFAULT_COLORS[SWITCH_COUNT] = {"#f59e0b", "#a855f7"};
constexpr const char* SD_SWITCH_LOG = "/ts/switch.bin";

// Maximale Anzahl verwalteter Sensoren & Gruppen (im RAM/Index)
constexpr size_t MAX_SENSORS = 64;
constexpr size_t MAX_GROUPS = 24;
constexpr size_t MAX_GROUPS_PER_SENSOR = 12;
constexpr size_t MAX_PAIRS = 16; // ΔT-Paare (Sensor A − Sensor B), z. B. Vorlauf − Rücklauf

// Sensor-Abtastintervall im Hintergrund (für Live-Anzeige & Fingerwärme-Check)
constexpr uint32_t LIVE_POLL_INTERVAL_MS = 2500;

// Standard-Einstellungen für Datenspeicherung & SD-Schonung
constexpr uint32_t DEFAULT_SAVE_INTERVAL_SEC = 10;      // Rohdaten alle 10 s
constexpr uint32_t DEFAULT_RAW_RETENTION_DAYS = 7;      // Rohdaten 7 Tage behalten
constexpr uint32_t DEFAULT_MIN1_RETENTION_DAYS = 90;    // 1-Min-Daten 90 Tage behalten
// 1-Std- und 1-Tag-Daten werden immer dauerhaft aufbewahrt (nicht konfigurierbar)

// SD-Karten-Schreibpuffer zur Maximierung der Flash-Lebensdauer:
// Rohdaten werden im RAM gesammelt und nur gebündelt (alle FLUSH_INTERVAL_SEC
// oder wenn der Puffer voll ist) in einem Rutsch auf die SD-Karte geschrieben.
constexpr size_t RAW_RAM_BUFFER_CAPACITY = 512;         // 512 * 12 Byte = 6 KB RAM
constexpr uint32_t DEFAULT_SD_FLUSH_INTERVAL_SEC = 10;  // Alle 10 s gebündelt flushen (max. 10 s Datenverlust)
constexpr uint32_t MIN_SD_FLUSH_INTERVAL_SEC = 10;

// Dateipfade auf der microSD-Karte (Mountpoint "/sdcard") und LittleFS ("/littlefs")
constexpr const char* SD_MOUNT_POINT = "/sdcard";
constexpr const char* SD_CONFIG_DIR = "/config";
constexpr const char* SD_SENSORS_FILE = "/config/sensors.json";
constexpr const char* SD_SETTINGS_FILE = "/config/settings.json";
constexpr const char* LFS_SENSORS_BACKUP = "/sensors_backup.json";
constexpr const char* LFS_SETTINGS_BACKUP = "/settings_backup.json";

constexpr const char* TS_DIR_RAW = "/ts/raw";
constexpr const char* TS_DIR_1M  = "/ts/1m";
constexpr const char* TS_DIR_1H  = "/ts/1h";
constexpr const char* TS_DIR_1D  = "/ts/1d";

// Netzwerk & Zeit
constexpr const char* DEFAULT_HOSTNAME = "tempuebersicht";
constexpr const char* DEFAULT_NTP_SERVER = "pool.ntp.org";
constexpr const char* DEFAULT_TZ_INFO = "CET-1CEST,M3.5.0/2,M10.5.0/3"; // Berlin/MEZ+MESZ
constexpr uint32_t SERIAL_BAUD_RATE = 115200;
