// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert

#include "sensor_manager.h"

#include <LittleFS.h>
#include <SD_MMC.h>
#include <math.h>
#include <algorithm>
#include "OneWireNg_CurrentPlatform.h"
#include "drivers/DSTherm.h"
#include "utils/Placeholder.h"
#include "json_file.h"

SensorManager sensorManager;

static Placeholder<OneWireNg_CurrentPlatform> s_ow;
static bool s_owInitialized = false;

static const char* PALETTE[] = {
  "#3b82f6", "#10b981", "#f59e0b", "#ef4444",
  "#8b5cf6", "#06b6d4", "#ec4899", "#84cc16",
  "#f97316", "#14b8a6", "#6366f1", "#eab308"
};
static constexpr size_t PALETTE_LEN = sizeof(PALETTE) / sizeof(PALETTE[0]);

const char* SensorManager::defaultPaletteColor(size_t index) {
  return PALETTE[index % PALETTE_LEN];
}

String SensorManager::romToHex(const uint8_t rom[8]) {
  char buf[25];
  snprintf(buf, sizeof(buf), "%02X:%02X:%02X:%02X:%02X:%02X:%02X:%02X",
           rom[0], rom[1], rom[2], rom[3], rom[4], rom[5], rom[6], rom[7]);
  return String(buf);
}

bool SensorManager::hexToRom(const String& hex, uint8_t outRom[8]) {
  unsigned int b[8];
  if (sscanf(hex.c_str(), "%02x:%02x:%02x:%02x:%02x:%02x:%02x:%02x",
             &b[0], &b[1], &b[2], &b[3], &b[4], &b[5], &b[6], &b[7]) != 8) {
    return false;
  }
  for (int i = 0; i < 8; i++) outRom[i] = (uint8_t)b[i];
  return true;
}

void SensorManager::lock() const {
  if (_mutex) xSemaphoreTake(_mutex, portMAX_DELAY);
}

void SensorManager::unlock() const {
  if (_mutex) xSemaphoreGive(_mutex);
}

void SensorManager::begin(bool sdAvailable) {
  if (!_mutex) {
    _mutex = xSemaphoreCreateMutex();
  }
  _sdAvailable = sdAvailable;

  if (!s_owInitialized) {
    new (&s_ow) OneWireNg_CurrentPlatform(ONE_WIRE_BUS_PIN, false);
    DSTherm drv(s_ow);
#if (CONFIG_MAX_SEARCH_FILTERS > 0)
    drv.filterSupportedSlaves();
#endif
    s_owInitialized = true;
  }

  loadConfig();
}

String SensorManager::limitName(const String& name) {
  constexpr unsigned MAX_NAME_LEN = 64;
  if (name.length() <= MAX_NAME_LEN) return name;
  // Nicht mitten in einem UTF-8-Zeichen abschneiden
  unsigned cut = MAX_NAME_LEN;
  while (cut > 0 && (((uint8_t)name[cut]) & 0xC0) == 0x80) cut--;
  return name.substring(0, cut);
}

int SensorManager::findOrCreateSensorSlot(const uint8_t rom[8]) {
  for (size_t i = 0; i < MAX_SENSORS; i++) {
    if (_sensors[i].used && memcmp(_sensors[i].rom, rom, 8) == 0) {
      return (int)i;
    }
  }
  // Freien Slot vergeben: zuerst nie benutzte Slots, damit ein neuer Sensor nicht
  // die Messhistorie eines entfernten Sensors übernimmt. Erst wenn alle belegt sind,
  // wird ein Slot eines entfernten Sensors wiederverwendet.
  int freeSlot = -1;
  for (size_t i = 0; i < MAX_SENSORS; i++) {
    if (!_sensors[i].used && !_retired[i]) { freeSlot = (int)i; break; }
  }
  if (freeSlot < 0) {
    for (size_t i = 0; i < MAX_SENSORS; i++) {
      if (!_sensors[i].used) { freeSlot = (int)i; break; }
    }
  }
  if (freeSlot >= 0) {
    size_t i = (size_t)freeSlot;
    _retired[i] = false;
    {
      SensorInfo& s = _sensors[i];
      s = SensorInfo();
      s.used = true;
      s.slot = (uint16_t)i;
      memcpy(s.rom, rom, 8);
      s.addressHex = romToHex(rom);
      s.name = String("Sensor ") + String(i + 1);
      s.color = defaultPaletteColor(i);
      int16_t maxOrder = -1;
      for (size_t k = 0; k < MAX_SENSORS; k++) {
        if (k != i && _sensors[k].used && _sensors[k].sortOrder > maxOrder) maxOrder = _sensors[k].sortOrder;
      }
      s.sortOrder = maxOrder + 1;
      Serial.printf("[1-Wire] Neuer Sensor registriert -> Slot #%u (%s)\n",
                    (unsigned)i, s.addressHex.c_str());
      return (int)i;
    }
  }
  return -1;
}

// Filtert Ausreißer, wie sie beim An- und Abstecken von Sensoren oder direkt nach dem
// Einschalten auftreten (z. B. 85,00 °C Power-On-Wert, kurze Störungen am Bus):
//  - Weicht ein Wert um mehr als SPIKE_MAX_STEP_C vom letzten gültigen ab, wird er erst
//    übernommen, wenn der nächste Messwert ihn bestätigt (echte, schnelle Änderung).
//  - Ohne aktuellen gültigen Wert (Neustart, Sensor neu angesteckt) müssen zwei
//    aufeinanderfolgende Messwerte übereinstimmen.
// Erwartet gehaltenen Mutex.
bool SensorManager::isPlausibleReading(SensorInfo& s, float tempC, uint32_t nowMs) {
  constexpr float SPIKE_MAX_STEP_C = 5.0f;  // max. Änderung zwischen zwei Messungen (~2,5 s)
  constexpr float CONFIRM_TOL_C = 2.0f;     // Toleranz für die Bestätigung durch den nächsten Wert
  constexpr uint8_t MAX_PENDING = 4;        // danach Wert trotzdem übernehmen (sehr schnelle Änderung)

  const bool hasBase = s.online && !isnan(s.currentTempC) && (nowMs - s.lastSeenMs) <= 15000UL;
  bool ok = (hasBase && fabsf(tempC - s.currentTempC) <= SPIKE_MAX_STEP_C) ||
            (!isnan(s.pendingTempC) && fabsf(tempC - s.pendingTempC) <= CONFIRM_TOL_C) ||
            (s.pendingCount >= MAX_PENDING);
  if (ok) {
    s.pendingTempC = NAN;
    s.pendingCount = 0;
  } else {
    s.pendingTempC = tempC;
    s.pendingCount++;
  }
  return ok;
}

void SensorManager::pollSensors() {
  if (!s_owInitialized) return;

  DSTherm drv(s_ow);
  // Temperaturwandlung auf allen Sensoren parallel anstoßen (~750 ms außerhalb des Mutex!)
  drv.convertTempAll(DSTherm::MAX_CONV_TIME, false);

  struct RawReading {
    uint8_t rom[8];
    float tempC;
    bool valid;
  };
  RawReading found[MAX_SENSORS];
  size_t foundCount = 0;

  Placeholder<DSTherm::Scratchpad> scrpd;
  size_t crcErrors = 0, outOfRange = 0;
  for (const auto& id : *s_ow) {
    if (foundCount >= MAX_SENSORS) break;
    if (!DSTherm::getFamilyName(id)) continue;

    memcpy(found[foundCount].rom, id, 8);
    found[foundCount].valid = false;
    found[foundCount].tempC = NAN;

    if (drv.readScratchpad(id, scrpd) == OneWireNg::EC_SUCCESS) {
      float t = (float)scrpd->getTemp2() / 16.0f;
      // Messbereich des DS18B20: −55 … +125 °C
      if (t >= -55.0f && t <= 125.0f) {
        found[foundCount].tempC = t;
        found[foundCount].valid = true;
      } else {
        outOfRange++;
      }
    } else {
      crcErrors++;
    }
    foundCount++;
  }

  uint32_t nowMs = millis();
  bool newSensorAdded = false;
  _busFound = foundCount;
  _busCrcErrors = crcErrors;
  _busOutOfRange = outOfRange;

  lock();
  // Zuerst merken, wer in diesem Zyklus gesehen wurde
  bool seenSlot[MAX_SENSORS] = {false};

  for (size_t k = 0; k < foundCount; k++) {
    size_t prevUsed = getSensorCount();
    int slot = findOrCreateSensorSlot(found[k].rom);
    if (slot < 0) continue;
    if (getSensorCount() > prevUsed) {
      newSensorAdded = true;
    }

    SensorInfo& s = _sensors[slot];
    seenSlot[slot] = true;
    if (found[k].valid) {
      float calibrated = found[k].tempC + s.offsetC;
      const bool hadValue = s.online;
      if (!isPlausibleReading(s, calibrated, nowMs)) {
        _busRejected++;
        // Erster Wert nach Start/Anstecken wartet nur auf Bestätigung – kein Ausreißer
        if (hadValue) Serial.printf("[1-Wire] Slot #%u: unplausiblen Messwert %.2f °C verworfen\n",
                      (unsigned)slot, calibrated);
      } else {
        s.online = true;
        s.currentTempC = calibrated;
        s.lastSeenMs = nowMs;

        // Ringpuffer für Erwärmungs-Indikator & Kurzzeittrend aktualisieren
        s.recentTemps[s.recentHead] = calibrated;
        s.recentMs[s.recentHead] = nowMs;
        s.recentHead = (s.recentHead + 1) % 8;
        if (s.recentCount < 8) s.recentCount++;

        if (s.recentCount >= 2) {
          uint8_t oldestIdx = (s.recentCount < 8) ? 0 : s.recentHead;
          uint32_t dtMs = nowMs - s.recentMs[oldestIdx];
          float dTemp = calibrated - s.recentTemps[oldestIdx];
          s.delta15sC = dTemp;
          if (dtMs >= 2000) {
            float rawRatePerHour = dTemp * (3600000.0f / (float)dtMs);
            // Sanft glätten (EMA)
            s.trendPerHourC = 0.35f * rawRatePerHour + 0.65f * s.trendPerHourC;
          }
        }
      }
    }
  }

  // Sensoren als offline markieren, wenn > 10 Sekunden kein gültiger Messwert kam
  // (auch wenn der Sensor am Bus noch antwortet, aber nur fehlerhafte Werte liefert)
  for (size_t i = 0; i < MAX_SENSORS; i++) {
    if (_sensors[i].used && _sensors[i].online) {
      if (nowMs - _sensors[i].lastSeenMs > 10000) {
        _sensors[i].online = false;
        if (seenSlot[i]) {
          Serial.printf("[1-Wire] Slot #%u liefert keine gültigen Messwerte mehr\n", (unsigned)i);
        }
      }
    }
  }
  unlock();

  if (newSensorAdded) {
    saveConfig();
  }
}

size_t SensorManager::getSensorCount() const {
  size_t c = 0;
  for (size_t i = 0; i < MAX_SENSORS; i++) {
    if (_sensors[i].used) c++;
  }
  return c;
}

const SensorInfo* SensorManager::getSensorBySlot(uint16_t slot) const {
  if (slot >= MAX_SENSORS || !_sensors[slot].used) return nullptr;
  return &_sensors[slot];
}

int SensorManager::findSlotByHex(const String& hex) const {
  for (size_t i = 0; i < MAX_SENSORS; i++) {
    if (_sensors[i].used && _sensors[i].addressHex.equalsIgnoreCase(hex)) {
      return (int)i;
    }
  }
  return -1;
}

bool SensorManager::updateSensorMeta(uint16_t slot,
                                     const String& name,
                                     const String& color,
                                     float offsetC,
                                     bool hasMinWarn, float minWarnC,
                                     bool hasMaxWarn, float maxWarnC,
                                     bool hidden,
                                     const uint16_t* groupIds, uint8_t groupCount) {
  lock();
  if (slot >= MAX_SENSORS || !_sensors[slot].used) {
    unlock();
    return false;
  }
  SensorInfo& s = _sensors[slot];
  if (!name.isEmpty()) s.name = limitName(name);
  if (!color.isEmpty()) s.color = color;
  s.offsetC = offsetC;
  s.hasMinWarn = hasMinWarn;
  s.minWarnC = minWarnC;
  s.hasMaxWarn = hasMaxWarn;
  s.maxWarnC = maxWarnC;
  s.hidden = hidden;

  s.groupCount = 0;
  for (uint8_t i = 0; i < groupCount && s.groupCount < MAX_GROUPS_PER_SENSOR; i++) {
    // Prüfen, ob Gruppe existiert
    uint16_t gid = groupIds[i];
    bool exists = false;
    for (size_t g = 0; g < MAX_GROUPS; g++) {
      if (_groups[g].used && _groups[g].id == gid) { exists = true; break; }
    }
    if (exists) {
      s.groupIds[s.groupCount++] = gid;
    }
  }
  unlock();
  return saveConfig();
}

bool SensorManager::deleteOfflineSensor(uint16_t slot) {
  lock();
  if (slot >= MAX_SENSORS || !_sensors[slot].used || _sensors[slot].online) {
    unlock();
    return false;
  }
  _sensors[slot] = SensorInfo();
  _retired[slot] = true;
  // ΔT-Paare mit diesem Sensor sind ohne ihn sinnlos
  for (size_t i = 0; i < MAX_PAIRS; i++) {
    const PairInfo& pr = _pairs[i];
    if (pr.used && ((pr.kindA == PairKind::SENSOR && pr.slotA == slot) ||
                    (pr.kindB == PairKind::SENSOR && pr.slotB == slot))) {
      _pairs[i] = PairInfo();
    }
  }
  unlock();
  return saveConfig();
}

int SensorManager::createOrUpdateGroup(int existingId, const String& rawName, const String& color, int16_t sortOrder) {
  if (rawName.isEmpty()) return -1;
  const String name = limitName(rawName);
  int resultId = -1;

  lock();
  if (existingId > 0) {
    for (size_t i = 0; i < MAX_GROUPS; i++) {
      if (_groups[i].used && _groups[i].id == (uint16_t)existingId) {
        _groups[i].name = name;
        if (!color.isEmpty()) _groups[i].color = color;
        if (sortOrder >= 0) _groups[i].sortOrder = sortOrder;
        resultId = existingId;
        break;
      }
    }
  } else {
    if (sortOrder < 0) {
      int16_t maxOrder = -1;
      for (size_t i = 0; i < MAX_GROUPS; i++) {
        if (_groups[i].used && _groups[i].sortOrder > maxOrder) maxOrder = _groups[i].sortOrder;
      }
      sortOrder = maxOrder + 1;
    }
    for (size_t i = 0; i < MAX_GROUPS; i++) {
      if (!_groups[i].used) {
        _groups[i].used = true;
        _groups[i].id = _nextGroupId++;
        _groups[i].name = name;
        _groups[i].color = color.isEmpty() ? String(defaultPaletteColor(i + 3)) : color;
        _groups[i].sortOrder = sortOrder;
        resultId = (int)_groups[i].id;
        break;
      }
    }
  }
  unlock();

  if (resultId > 0) saveConfig();
  return resultId;
}

bool SensorManager::reorderSensors(const uint16_t* slots, size_t count) {
  lock();
  // Bisherige Reihenfolge als Fallback für nicht genannte Sensoren
  uint16_t order[MAX_SENSORS];
  size_t n = 0;
  for (size_t i = 0; i < MAX_SENSORS; i++) if (_sensors[i].used) order[n++] = (uint16_t)i;
  std::sort(order, order + n, [this](uint16_t a, uint16_t b) {
    if (_sensors[a].sortOrder != _sensors[b].sortOrder) return _sensors[a].sortOrder < _sensors[b].sortOrder;
    return a < b;
  });

  bool assigned[MAX_SENSORS] = {false};
  int16_t pos = 0;
  for (size_t k = 0; k < count; k++) {
    uint16_t slot = slots[k];
    if (slot >= MAX_SENSORS || !_sensors[slot].used || assigned[slot]) continue;
    _sensors[slot].sortOrder = pos++;
    assigned[slot] = true;
  }
  for (size_t k = 0; k < n; k++) {
    if (!assigned[order[k]]) _sensors[order[k]].sortOrder = pos++;
  }
  unlock();
  return saveConfig();
}

bool SensorManager::reorderGroups(const uint16_t* ids, size_t count) {
  lock();
  size_t order[MAX_GROUPS];
  size_t n = 0;
  for (size_t i = 0; i < MAX_GROUPS; i++) if (_groups[i].used) order[n++] = i;
  std::sort(order, order + n, [this](size_t a, size_t b) {
    if (_groups[a].sortOrder != _groups[b].sortOrder) return _groups[a].sortOrder < _groups[b].sortOrder;
    return _groups[a].id < _groups[b].id;
  });

  bool assigned[MAX_GROUPS] = {false};
  int16_t pos = 0;
  for (size_t k = 0; k < count; k++) {
    for (size_t i = 0; i < MAX_GROUPS; i++) {
      if (_groups[i].used && _groups[i].id == ids[k] && !assigned[i]) {
        _groups[i].sortOrder = pos++;
        assigned[i] = true;
        break;
      }
    }
  }
  for (size_t k = 0; k < n; k++) {
    if (!assigned[order[k]]) _groups[order[k]].sortOrder = pos++;
  }
  unlock();
  return saveConfig();
}

bool SensorManager::pairOperandExists(PairKind kind, uint16_t id) const {
  if (kind == PairKind::SENSOR) return id < MAX_SENSORS && _sensors[id].used;
  for (size_t g = 0; g < MAX_GROUPS; g++) {
    if (_groups[g].used && _groups[g].id == id) return true;
  }
  return false;
}

int SensorManager::createOrUpdatePair(int existingId, const String& rawName,
                                      PairKind kindA, uint16_t slotA,
                                      PairKind kindB, uint16_t slotB, const String& color) {
  if (rawName.isEmpty() || (kindA == kindB && slotA == slotB)) return -1;
  const String name = limitName(rawName);
  int resultId = -1;

  lock();
  if (!pairOperandExists(kindA, slotA) || !pairOperandExists(kindB, slotB)) {
    unlock();
    return -1;
  }
  PairInfo* target = nullptr;
  if (existingId > 0) {
    for (size_t i = 0; i < MAX_PAIRS; i++) {
      if (_pairs[i].used && _pairs[i].id == (uint16_t)existingId) { target = &_pairs[i]; break; }
    }
  } else {
    for (size_t i = 0; i < MAX_PAIRS; i++) {
      if (!_pairs[i].used) {
        target = &_pairs[i];
        target->used = true;
        target->id = _nextPairId++;
        target->color = defaultPaletteColor(i + 5);
        break;
      }
    }
  }
  if (target) {
    target->name = name;
    target->kindA = kindA;
    target->slotA = slotA;
    target->kindB = kindB;
    target->slotB = slotB;
    if (!color.isEmpty()) target->color = color;
    resultId = (int)target->id;
  }
  unlock();

  if (resultId > 0) saveConfig();
  return resultId;
}

bool SensorManager::deletePair(uint16_t pairId) {
  bool removed = false;
  lock();
  for (size_t i = 0; i < MAX_PAIRS; i++) {
    if (_pairs[i].used && _pairs[i].id == pairId) {
      _pairs[i] = PairInfo();
      removed = true;
      break;
    }
  }
  unlock();
  if (removed) saveConfig();
  return removed;
}

bool SensorManager::deleteGroup(uint16_t groupId) {
  bool removed = false;
  lock();
  for (size_t i = 0; i < MAX_GROUPS; i++) {
    if (_groups[i].used && _groups[i].id == groupId) {
      _groups[i] = GroupInfo();
      removed = true;
      break;
    }
  }
  if (removed) {
    // Referenz aus allen Sensoren bereinigen
    for (size_t s = 0; s < MAX_SENSORS; s++) {
      if (!_sensors[s].used) continue;
      uint8_t writeIdx = 0;
      for (uint8_t k = 0; k < _sensors[s].groupCount; k++) {
        if (_sensors[s].groupIds[k] != groupId) {
          _sensors[s].groupIds[writeIdx++] = _sensors[s].groupIds[k];
        }
      }
      _sensors[s].groupCount = writeIdx;
    }
    // ΔT-Paare mit diesem Gruppen-Mittelwert entfernen
    for (size_t i = 0; i < MAX_PAIRS; i++) {
      const PairInfo& pr = _pairs[i];
      if (pr.used && ((pr.kindA == PairKind::GROUP && pr.slotA == groupId) ||
                      (pr.kindB == PairKind::GROUP && pr.slotB == groupId))) {
        _pairs[i] = PairInfo();
      }
    }
  }
  unlock();
  if (removed) saveConfig();
  return removed;
}

const char* SensorManager::getAlertState(const SensorInfo& s) const {
  if (!s.online || isnan(s.currentTempC)) return "offline";
  if (s.hasMaxWarn && s.currentTempC > s.maxWarnC) return "high";
  if (s.hasMinWarn && s.currentTempC < s.minWarnC) return "low";
  return "ok";
}

void SensorManager::getAlarmSnapshot(std::vector<AlarmSample>& out) const {
  out.clear();
  lock();
  for (size_t i = 0; i < MAX_SENSORS; i++) {
    const SensorInfo& s = _sensors[i];
    if (!s.used || s.hidden) continue;  // wie das Warnbanner der Weboberfläche
    const char* st = getAlertState(s);
    AlarmSample a;
    a.slot = (uint16_t)i;
    a.high = strcmp(st, "high") == 0;
    a.low = strcmp(st, "low") == 0;
    a.tempC = s.currentTempC;
    a.thresholdC = a.high ? s.maxWarnC : s.minWarnC;
    if (a.high || a.low) a.name = s.name;
    out.push_back(a);
  }
  unlock();
}

void SensorManager::serializeSensorsAndGroups(JsonObject root) const {
  lock();
  JsonArray groupsArr = root["groups"].to<JsonArray>();
  for (size_t i = 0; i < MAX_GROUPS; i++) {
    if (!_groups[i].used) continue;
    JsonObject g = groupsArr.add<JsonObject>();
    g["id"] = _groups[i].id;
    g["name"] = _groups[i].name;
    g["color"] = _groups[i].color;
    g["sortOrder"] = _groups[i].sortOrder;
  }

  JsonArray pairsArr = root["pairs"].to<JsonArray>();
  for (size_t i = 0; i < MAX_PAIRS; i++) {
    if (!_pairs[i].used) continue;
    JsonObject p = pairsArr.add<JsonObject>();
    p["id"] = _pairs[i].id;
    p["name"] = _pairs[i].name;
    p["kindA"] = pairKindName(_pairs[i].kindA);
    p["slotA"] = _pairs[i].slotA;
    p["kindB"] = pairKindName(_pairs[i].kindB);
    p["slotB"] = _pairs[i].slotB;
    p["color"] = _pairs[i].color;
  }

  JsonArray sensorsArr = root["sensors"].to<JsonArray>();
  for (size_t i = 0; i < MAX_SENSORS; i++) {
    if (!_sensors[i].used) continue;
    const SensorInfo& s = _sensors[i];
    JsonObject o = sensorsArr.add<JsonObject>();
    o["slot"] = s.slot;
    o["id"] = s.addressHex;
    o["name"] = s.name;
    o["color"] = s.color;
    o["sortOrder"] = s.sortOrder;
    o["offsetC"] = serialized(String(s.offsetC, 2));
    o["online"] = s.online;
    if (!isnan(s.currentTempC)) {
      o["tempC"] = serialized(String(s.currentTempC, 2));
    } else {
      o["tempC"] = nullptr;
    }
    o["delta15sC"] = serialized(String(s.delta15sC, 2));
    o["warming"] = (s.online && s.delta15sC >= 0.45f);
    o["trendPerHourC"] = serialized(String(s.trendPerHourC, 2));
    o["hasMinWarn"] = s.hasMinWarn;
    o["minWarnC"] = s.minWarnC;
    o["hasMaxWarn"] = s.hasMaxWarn;
    o["maxWarnC"] = s.maxWarnC;
    o["hidden"] = s.hidden;
    o["alert"] = getAlertState(s);

    JsonArray gids = o["groupIds"].to<JsonArray>();
    for (uint8_t k = 0; k < s.groupCount; k++) {
      gids.add(s.groupIds[k]);
    }
  }
  unlock();
}

bool SensorManager::saveConfig() {
  JsonDocument doc;
  lock();
  doc["nextGroupId"] = _nextGroupId;

  JsonArray gArr = doc["groups"].to<JsonArray>();
  for (size_t i = 0; i < MAX_GROUPS; i++) {
    if (!_groups[i].used) continue;
    JsonObject g = gArr.add<JsonObject>();
    g["id"] = _groups[i].id;
    g["name"] = _groups[i].name;
    g["color"] = _groups[i].color;
    g["sortOrder"] = _groups[i].sortOrder;
  }

  doc["nextPairId"] = _nextPairId;
  JsonArray pArr = doc["pairs"].to<JsonArray>();
  for (size_t i = 0; i < MAX_PAIRS; i++) {
    if (!_pairs[i].used) continue;
    JsonObject p = pArr.add<JsonObject>();
    p["id"] = _pairs[i].id;
    p["name"] = _pairs[i].name;
    p["kindA"] = pairKindName(_pairs[i].kindA);
    p["slotA"] = _pairs[i].slotA;
    p["kindB"] = pairKindName(_pairs[i].kindB);
    p["slotB"] = _pairs[i].slotB;
    p["color"] = _pairs[i].color;
  }

  JsonArray rArr = doc["retiredSlots"].to<JsonArray>();
  for (size_t i = 0; i < MAX_SENSORS; i++) {
    if (_retired[i] && !_sensors[i].used) rArr.add((uint16_t)i);
  }

  JsonArray sArr = doc["sensors"].to<JsonArray>();
  for (size_t i = 0; i < MAX_SENSORS; i++) {
    if (!_sensors[i].used) continue;
    const SensorInfo& s = _sensors[i];
    JsonObject o = sArr.add<JsonObject>();
    o["slot"] = s.slot;
    o["id"] = s.addressHex;
    o["name"] = s.name;
    o["color"] = s.color;
    o["offsetC"] = s.offsetC;
    o["sortOrder"] = s.sortOrder;
    o["hasMinWarn"] = s.hasMinWarn;
    o["minWarnC"] = s.minWarnC;
    o["hasMaxWarn"] = s.hasMaxWarn;
    o["maxWarnC"] = s.maxWarnC;
    o["hidden"] = s.hidden;
    JsonArray gids = o["groupIds"].to<JsonArray>();
    for (uint8_t k = 0; k < s.groupCount; k++) gids.add(s.groupIds[k]);
  }
  unlock();

  bool ok = false;
  if (_sdAvailable) {
    SD_MMC.mkdir(SD_CONFIG_DIR);
    ok = jsonfile::save(SD_MMC, SD_SENSORS_FILE, doc, true);
  }
  // Backup im internen LittleFS halten, falls SD-Karte mal gewechselt wird
  ok = jsonfile::save(LittleFS, LFS_SENSORS_BACKUP, doc, false) || ok;
  return ok;
}

bool SensorManager::loadConfig() {
  JsonDocument doc;
  bool loaded = false;

  if (_sdAvailable) loaded = jsonfile::load(SD_MMC, SD_SENSORS_FILE, doc);
  if (!loaded) {
    doc.clear();
    loaded = jsonfile::load(LittleFS, LFS_SENSORS_BACKUP, doc);
  }
  if (!loaded) return false;

  lock();
  _nextGroupId = doc["nextGroupId"] | 1;

  for (size_t i = 0; i < MAX_GROUPS; i++) _groups[i] = GroupInfo();
  JsonArray gArr = doc["groups"].as<JsonArray>();
  size_t gi = 0;
  for (JsonObject g : gArr) {
    if (gi >= MAX_GROUPS) break;
    uint16_t id = g["id"] | 0;
    if (id == 0) continue;
    _groups[gi].used = true;
    _groups[gi].id = id;
    _groups[gi].name = g["name"] | String("Gruppe");
    _groups[gi].color = g["color"] | String(defaultPaletteColor(gi));
    _groups[gi].sortOrder = g["sortOrder"] | 0;
    if (id >= _nextGroupId) _nextGroupId = id + 1;
    gi++;
  }

  _nextPairId = doc["nextPairId"] | 1;
  for (size_t i = 0; i < MAX_PAIRS; i++) _pairs[i] = PairInfo();
  size_t pi = 0;
  for (JsonObject p : doc["pairs"].as<JsonArray>()) {
    if (pi >= MAX_PAIRS) break;
    uint16_t id = p["id"] | 0;
    uint16_t a = p["slotA"] | 65535;
    uint16_t b = p["slotB"] | 65535;
    PairKind ka = parsePairKind(p["kindA"] | String("s"));
    PairKind kb = parsePairKind(p["kindB"] | String("s"));
    if (id == 0 || a == 65535 || b == 65535) continue;
    _pairs[pi].kindA = ka;
    _pairs[pi].kindB = kb;
    _pairs[pi].used = true;
    _pairs[pi].id = id;
    _pairs[pi].name = p["name"] | String("ΔT");
    _pairs[pi].slotA = a;
    _pairs[pi].slotB = b;
    _pairs[pi].color = p["color"] | String(defaultPaletteColor(pi + 5));
    if (id >= _nextPairId) _nextPairId = id + 1;
    pi++;
  }

  for (size_t i = 0; i < MAX_SENSORS; i++) {
    _sensors[i] = SensorInfo();
    _retired[i] = false;
  }
  for (JsonVariant v : doc["retiredSlots"].as<JsonArray>()) {
    uint16_t r = v.as<uint16_t>();
    if (r < MAX_SENSORS) _retired[r] = true;
  }
  JsonArray sArr = doc["sensors"].as<JsonArray>();
  for (JsonObject o : sArr) {
    uint16_t slot = o["slot"] | 65535;
    String hex = o["id"] | String("");
    uint8_t rom[8];
    if (slot >= MAX_SENSORS || !hexToRom(hex, rom)) continue;

    SensorInfo& s = _sensors[slot];
    s.used = true;
    s.slot = slot;
    memcpy(s.rom, rom, 8);
    s.addressHex = romToHex(rom);
    String fallbackName("Sensor ");
    fallbackName += String(slot + 1);
    s.name = o["name"] | fallbackName;
    s.color = o["color"] | String(defaultPaletteColor(slot));
    s.offsetC = o["offsetC"] | 0.0f;
    s.sortOrder = o["sortOrder"] | (int16_t)slot;  // ältere Konfiguration: nach Slot
    s.hasMinWarn = o["hasMinWarn"] | false;
    s.minWarnC = o["minWarnC"] | 5.0f;
    s.hasMaxWarn = o["hasMaxWarn"] | false;
    s.maxWarnC = o["maxWarnC"] | 70.0f;
    s.hidden = o["hidden"] | false;

    s.groupCount = 0;
    JsonArray gids = o["groupIds"].as<JsonArray>();
    for (JsonVariant v : gids) {
      if (s.groupCount >= MAX_GROUPS_PER_SENSOR) break;
      s.groupIds[s.groupCount++] = v.as<uint16_t>();
    }
  }
  unlock();
  Serial.printf("[CFG] %u Sensoren und %u Gruppen geladen\n",
                (unsigned)getSensorCount(), (unsigned)gi);
  return true;
}
