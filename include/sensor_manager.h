// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert

#pragma once
#include <Arduino.h>
#include <ArduinoJson.h>
#include <FS.h>
#include "config.h"
#include "alarm_output.h"
#include <vector>

struct GroupInfo {
  bool used = false;
  uint16_t id = 0;
  String name;
  String color;
  int16_t sortOrder = 0;
};

// Temperaturdifferenz ΔT = A − B. A und B sind jeweils ein Sensor oder ein Gruppen-Mittelwert.
enum class PairKind : uint8_t { SENSOR = 0, GROUP = 1 };

struct PairInfo {
  bool used = false;
  uint16_t id = 0;
  String name;
  PairKind kindA = PairKind::SENSOR;
  uint16_t slotA = 0;   // Sensor-Slot oder Gruppen-ID (je nach kindA)
  PairKind kindB = PairKind::SENSOR;
  uint16_t slotB = 0;   // Sensor-Slot oder Gruppen-ID (je nach kindB)
  String color;
};

struct SensorInfo {
  bool used = false;
  uint16_t slot = 0;       // Stabile Kurz-ID (0..MAX_SENSORS-1) für 12-Byte Binärdaten
  uint8_t rom[8] = {0};    // Eindeutige 64-Bit 1-Wire Hardware-Adresse
  String addressHex;       // z.B. "28:FF:64:1E:..."
  String name;             // Frei wählbarer Anzeigename
  String color;            // Hex-Farbe "#3b82f6"
  float offsetC = 0.0f;    // Kalibrier-Offset
  int16_t sortOrder = 0;   // Anzeigereihenfolge (kleiner = weiter vorn)

  // Mehrfach-Gruppen / Tags
  uint16_t groupIds[MAX_GROUPS_PER_SENSOR] = {0};
  uint8_t groupCount = 0;

  // Optionale Warn-Grenzwerte
  bool hasMinWarn = false;
  float minWarnC = 5.0f;
  bool hasMaxWarn = false;
  float maxWarnC = 70.0f;
  bool hidden = false;

  // Laufzeit-Messwerte (nur im RAM)
  bool online = false;
  float currentTempC = NAN;
  uint32_t lastSeenMs = 0;

  // Kurzzeit-Historie im RAM für Fingerwärme-Erkennung & Trend
  float recentTemps[8] = {NAN, NAN, NAN, NAN, NAN, NAN, NAN, NAN};
  uint32_t recentMs[8] = {0};
  uint8_t recentHead = 0;
  uint8_t recentCount = 0;
  float delta15sC = 0.0f;     // Änderung über ~15s (zum schnellen Identifizieren per Finger)
  float trendPerHourC = 0.0f; // Geschätzter Trend in °C/Std.

  // Plausibilitätsfilter: ein Sprung wird erst übernommen, wenn der nächste Messwert ihn bestätigt
  float pendingTempC = NAN;
  uint8_t pendingCount = 0;
};

class SensorManager {
public:
  void begin(bool sdAvailable);
  void setSdAvailable(bool sdAvailable) { _sdAvailable = sdAvailable; }

  // Führt einen kompletten 1-Wire-Bus-Scan + Temperaturmessung durch (~750 ms)
  void pollSensors();

  void lock() const;
  void unlock() const;

  size_t getSensorCount() const;
  const SensorInfo* getSensorBySlot(uint16_t slot) const;
  int findSlotByHex(const String& hex) const;

  // Sensor-Metadaten aktualisieren & speichern
  bool updateSensorMeta(uint16_t slot,
                        const String& name,
                        const String& color,
                        float offsetC,
                        bool hasMinWarn, float minWarnC,
                        bool hasMaxWarn, float maxWarnC,
                        bool hidden,
                        const uint16_t* groupIds, uint8_t groupCount);
  bool deleteOfflineSensor(uint16_t slot);

  // Gruppen CRUD
  // sortOrder < 0: bei neuer Gruppe ans Ende, bei bestehender Gruppe unverändert lassen
  int createOrUpdateGroup(int existingId, const String& name, const String& color, int16_t sortOrder = -1);
  bool deleteGroup(uint16_t groupId);

  // Reihenfolge setzen (Drag & Drop): Liste von Sensor-Slots bzw. Gruppen-IDs, vorderste zuerst.
  // Nicht genannte Einträge werden hinten angehängt (in bisheriger Reihenfolge).
  bool reorderSensors(const uint16_t* slots, size_t count);
  bool reorderGroups(const uint16_t* ids, size_t count);

  // ΔT-Paare CRUD (Rückgabe: ID oder -1 bei Fehler)
  int createOrUpdatePair(int existingId, const String& name,
                         PairKind kindA, uint16_t idA, PairKind kindB, uint16_t idB, const String& color);
  static PairKind parsePairKind(const String& s) { return s == "g" ? PairKind::GROUP : PairKind::SENSOR; }
  static const char* pairKindName(PairKind k) { return k == PairKind::GROUP ? "g" : "s"; }
  bool deletePair(uint16_t pairId);

  // Alarmzustand aller sichtbaren Sensoren (für LEDs, Pieper & Fehlerprotokoll)
  void getAlarmSnapshot(std::vector<AlarmSample>& out) const;

  // JSON-Serialisierung (für /api/state und /api/sensors)
  void serializeSensorsAndGroups(JsonObject root) const;

  bool saveConfig();
  bool loadConfig();

private:
  int findOrCreateSensorSlot(const uint8_t rom[8]);
  static bool isPlausibleReading(SensorInfo& s, float tempC, uint32_t nowMs);
  static String romToHex(const uint8_t rom[8]);
  static bool hexToRom(const String& hex, uint8_t outRom[8]);
  static const char* defaultPaletteColor(size_t index);
  static String limitName(const String& name);
  const char* getAlertState(const SensorInfo& s) const;
  bool pairOperandExists(PairKind kind, uint16_t id) const; // erwartet gehaltenen Mutex

  SensorInfo _sensors[MAX_SENSORS];
  // Slots entfernter Sensoren: haben noch Messhistorie auf der SD-Karte und werden
  // erst wiederverwendet, wenn kein unbenutzter Slot mehr frei ist.
  bool _retired[MAX_SENSORS] = {false};
  GroupInfo _groups[MAX_GROUPS];
  uint16_t _nextGroupId = 1;
  PairInfo _pairs[MAX_PAIRS];
  uint16_t _nextPairId = 1;
  bool _sdAvailable = false;
public:
  // Bus-Diagnose des letzten Messzyklus (für die Statuszeile)
  volatile size_t _busFound = 0, _busCrcErrors = 0, _busOutOfRange = 0, _busRejected = 0;
private:
  mutable SemaphoreHandle_t _mutex = nullptr;
};

extern SensorManager sensorManager;
