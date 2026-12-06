// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert

#pragma once
#include <Arduino.h>
#include <ArduinoJson.h>
#include <vector>

// Zustand eines Sensors für die Alarmauswertung (aus SensorManager::getAlarmSnapshot)
struct AlarmSample {
  uint16_t slot = 0;
  bool high = false;       // über Max-Grenze
  bool low = false;        // unter Min-Grenze
  float tempC = NAN;
  float thresholdC = NAN;  // überschrittene Grenze
  String name;
};

// Ein Alarm-Ereignis im Fehlerprotokoll (ein Sensor, eine Richtung, ein zusammenhängender Zeitraum)
struct AlarmEvent {
  uint32_t id = 0;
  uint16_t slot = 0;
  bool high = true;        // true = zu warm, false = zu kalt
  uint32_t startTs = 0;    // Unix-Zeit Beginn
  uint32_t endTs = 0;      // Unix-Zeit Ende, 0 = läuft noch
  uint32_t lastTs = 0;     // letzte Messung im Alarm
  float thresholdC = 0;
  float peakC = 0;         // höchster (zu warm) bzw. tiefster (zu kalt) Wert
  bool acked = false;      // per "Fehler zurücksetzen" quittiert
  String name;
};

// Steuert die Alarm-LEDs (zu heiß / zu kalt), den gemeinsamen Pieper und das Fehlerprotokoll.
//  - Pieper: nur solange ein Alarm wirklich ansteht (stummschaltbar per Web oder Taster BUT1).
//  - LEDs: bleiben nach einem Alarm an, bis der Fehler auf der Fehlerseite zurückgesetzt wird.
class AlarmOutput {
public:
  void begin();     // Pins & Task, so früh wie möglich
  void loadLog();   // Fehlerprotokoll laden (nach dem Einbinden der SD-Karte)
  void update(const std::vector<AlarmSample>& samples, uint32_t nowUnix);  // aus dem Sensor-Task
  void mute();
  void startTest();
  size_t acknowledge(uint32_t eventId);  // 0 = alle beendeten Fehler; Rückgabe: Anzahl
  size_t clearAcknowledged();
  void toJson(JsonObject o) const;        // Kurzstatus für /api/state
  void eventsToJson(JsonArray arr) const; // komplettes Protokoll, neueste zuerst

private:
  static void taskEntry(void* self);
  void run();
  void lock() const;
  void unlock() const;
  void recomputeLedsLocked();
  void saveLog();

  volatile bool _high = false;     // Alarm steht gerade an
  volatile bool _low = false;
  volatile bool _ledHigh = false;  // LED an (aktiv oder noch nicht quittiert)
  volatile bool _ledLow = false;
  volatile bool _muted = false;
  volatile uint32_t _testUntilMs = 0;
  uint64_t _lastMask = 0;

  std::vector<AlarmEvent> _events;
  uint32_t _nextEventId = 1;
  uint32_t _lastSaveMs = 0;
  mutable SemaphoreHandle_t _mutex = nullptr;
};

extern AlarmOutput alarmOutput;
