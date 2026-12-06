// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert

#pragma once
#include <Arduino.h>
#include <ArduinoJson.h>
#include "config.h"

// Digitale Schalter-Eingänge mit Verlauf: jede Zustandsänderung wird mit Zeitstempel
// auf der SD-Karte protokolliert (8 Byte je Änderung), damit der Übersichtsgraph
// den Ein/Aus-Verlauf für beliebige Zeiträume anzeigen kann.
class SwitchInputs {
public:
  void begin();
  void loadConfig();  // Namen laden (nach dem Einbinden der SD-Karte)
  // Name und/oder Farbe ändern (leerer Wert = unverändert lassen)
  bool setConfig(size_t idx, const String& name, const String& color);
  String getName(size_t idx) const;
  String getColor(size_t idx) const;
  // Aus dem Sensor-Task: gesammelte Änderungen mit Unix-Zeit versehen und speichern
  void flush(uint32_t nowUnix, bool sdMounted);
  void toJson(JsonArray arr) const;  // aktueller Zustand für /api/state
  // Verlauf im Zeitraum: je Schalter Anfangszustand bei "from" und alle Änderungen
  void historyToJson(uint32_t fromTs, uint32_t toTs, bool sdMounted, JsonObject out) const;

private:
  struct Change { uint32_t ms; uint8_t idx; bool on; };
  struct Record { uint32_t ts; uint8_t idx; uint8_t on; uint16_t marker; };
  static constexpr uint16_t RECORD_MARKER = 0x5A17;
  static constexpr size_t PENDING_MAX = 64;
  static constexpr size_t RAM_HISTORY = 400;  // Verlauf ohne SD-Karte

  static void taskEntry(void* self);
  void run();
  void lock() const;
  void unlock() const;
  bool saveConfig();

  volatile bool _state[SWITCH_COUNT] = {false};
  Change _pending[PENDING_MAX];
  size_t _pendingCount = 0;
  bool _bootRecorded = false;
  String _names[SWITCH_COUNT];
  String _colors[SWITCH_COUNT];

  Record _ram[RAM_HISTORY];
  size_t _ramHead = 0;
  size_t _ramCount = 0;

  mutable SemaphoreHandle_t _mutex = nullptr;
};

extern SwitchInputs switchInputs;
