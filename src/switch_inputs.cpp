// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert

#include "switch_inputs.h"
#include <LittleFS.h>
#include <SD_MMC.h>
#include "json_file.h"

SwitchInputs switchInputs;

static constexpr uint32_t SWITCH_DEBOUNCE_MS = 40;
static constexpr const char* SD_SWITCH_CFG = "/config/switches.json";
static constexpr const char* LFS_SWITCH_CFG = "/switches.json";
static constexpr unsigned SWITCH_NAME_MAX = 64;

void SwitchInputs::lock() const {
  if (_mutex) xSemaphoreTake(_mutex, portMAX_DELAY);
}
void SwitchInputs::unlock() const {
  if (_mutex) xSemaphoreGive(_mutex);
}

void SwitchInputs::begin() {
  if (!_mutex) _mutex = xSemaphoreCreateMutex();
  for (size_t i = 0; i < SWITCH_COUNT; i++) {
    _names[i] = SWITCH_DEFAULT_NAMES[i];
    _colors[i] = SWITCH_DEFAULT_COLORS[i];
  }
  for (size_t i = 0; i < SWITCH_COUNT; i++) {
    pinMode(SWITCH_PINS[i], INPUT_PULLUP);
  }
  delay(5);
  for (size_t i = 0; i < SWITCH_COUNT; i++) {
    _state[i] = digitalRead(SWITCH_PINS[i]) == LOW;
  }
  xTaskCreatePinnedToCore(taskEntry, "switch_in", 2048, this, 1, nullptr, 0);
}

void SwitchInputs::loadConfig() {
  JsonDocument doc;
  bool loaded = SD_MMC.cardType() != CARD_NONE && jsonfile::load(SD_MMC, SD_SWITCH_CFG, doc);
  if (!loaded) {
    doc.clear();
    loaded = jsonfile::load(LittleFS, LFS_SWITCH_CFG, doc);
  }
  if (!loaded) return;
  lock();
  JsonArray names = doc["names"].as<JsonArray>();
  for (size_t i = 0; i < SWITCH_COUNT && i < names.size(); i++) {
    String n = names[i] | String("");
    n.trim();
    if (!n.isEmpty()) _names[i] = n;
  }
  JsonArray colors = doc["colors"].as<JsonArray>();
  for (size_t i = 0; i < SWITCH_COUNT && i < colors.size(); i++) {
    String c = colors[i] | String("");
    if (c.length() == 7 && c[0] == '#') _colors[i] = c;
  }
  unlock();
}

bool SwitchInputs::saveConfig() {
  JsonDocument doc;
  lock();
  JsonArray names = doc["names"].to<JsonArray>();
  for (size_t i = 0; i < SWITCH_COUNT; i++) names.add(_names[i]);
  JsonArray colors = doc["colors"].to<JsonArray>();
  for (size_t i = 0; i < SWITCH_COUNT; i++) colors.add(_colors[i]);
  unlock();
  bool ok = false;
  if (SD_MMC.cardType() != CARD_NONE) {
    SD_MMC.mkdir("/config");
    ok = jsonfile::save(SD_MMC, SD_SWITCH_CFG, doc, true);
  }
  // Backup im internen Speicher, wie bei der Sensor-Konfiguration
  ok = jsonfile::save(LittleFS, LFS_SWITCH_CFG, doc, false) || ok;
  return ok;
}

bool SwitchInputs::setConfig(size_t idx, const String& rawName, const String& color) {
  if (idx >= SWITCH_COUNT) return false;
  String name = rawName;
  name.trim();
  const bool colorValid = color.length() == 7 && color[0] == '#';
  if (name.isEmpty() && !colorValid) return false;
  if (name.length() > SWITCH_NAME_MAX) {
    unsigned cut = SWITCH_NAME_MAX;
    while (cut > 0 && (((uint8_t)name[cut]) & 0xC0) == 0x80) cut--;  // UTF-8 nicht zerschneiden
    name = name.substring(0, cut);
  }
  lock();
  if (!name.isEmpty()) _names[idx] = name;
  if (colorValid) _colors[idx] = color;
  unlock();
  return saveConfig();
}

String SwitchInputs::getColor(size_t idx) const {
  if (idx >= SWITCH_COUNT) return String();
  lock();
  String c = _colors[idx];
  unlock();
  return c;
}

String SwitchInputs::getName(size_t idx) const {
  if (idx >= SWITCH_COUNT) return String();
  lock();
  String n = _names[idx];
  unlock();
  return n;
}

void SwitchInputs::taskEntry(void* self) {
  static_cast<SwitchInputs*>(self)->run();
}

void SwitchInputs::run() {
  bool candidate[SWITCH_COUNT];
  uint32_t since[SWITCH_COUNT];
  for (size_t i = 0; i < SWITCH_COUNT; i++) { candidate[i] = _state[i]; since[i] = millis(); }

  for (;;) {
    const uint32_t now = millis();
    for (size_t i = 0; i < SWITCH_COUNT; i++) {
      const bool on = digitalRead(SWITCH_PINS[i]) == LOW;
      if (on != candidate[i]) { candidate[i] = on; since[i] = now; continue; }
      // Entprellen: neuer Zustand muss SWITCH_DEBOUNCE_MS stabil anliegen
      if (on != _state[i] && now - since[i] >= SWITCH_DEBOUNCE_MS) {
        _state[i] = on;
        lock();
        if (_pendingCount < PENDING_MAX) _pending[_pendingCount++] = {now, (uint8_t)i, on};
        unlock();
        Serial.printf("[SCHALTER] %s: %s\n", getName(i).c_str(), on ? "EIN" : "AUS");
      }
    }
    vTaskDelay(pdMS_TO_TICKS(10));
  }
}

void SwitchInputs::flush(uint32_t nowUnix, bool sdMounted) {
  if (nowUnix < 1000000000UL) return;  // Uhrzeit noch nicht gesetzt: Änderungen aufheben

  Record recs[PENDING_MAX + SWITCH_COUNT];
  size_t n = 0;
  const uint32_t nowMs = millis();

  lock();
  if (!_bootRecorded) {
    // Nach dem Start den aktuellen Zustand festhalten (Zeit, in der das Gerät aus war, ist unbekannt)
    for (size_t i = 0; i < SWITCH_COUNT; i++) {
      recs[n++] = {nowUnix, (uint8_t)i, (uint8_t)(_state[i] ? 1 : 0), RECORD_MARKER};
    }
    _pendingCount = 0;
    _bootRecorded = true;
  }
  for (size_t k = 0; k < _pendingCount; k++) {
    const uint32_t ageSec = (nowMs - _pending[k].ms) / 1000;
    recs[n++] = {nowUnix - ageSec, _pending[k].idx, (uint8_t)(_pending[k].on ? 1 : 0), RECORD_MARKER};
  }
  _pendingCount = 0;
  for (size_t k = 0; k < n; k++) {
    _ram[_ramHead] = recs[k];
    _ramHead = (_ramHead + 1) % RAM_HISTORY;
    if (_ramCount < RAM_HISTORY) _ramCount++;
  }
  unlock();

  if (n == 0 || !sdMounted) return;
  File f = SD_MMC.open(SD_SWITCH_LOG, FILE_APPEND);
  if (!f) {
    SD_MMC.mkdir("/ts");
    f = SD_MMC.open(SD_SWITCH_LOG, FILE_APPEND);
  }
  if (f) {
    f.write(reinterpret_cast<const uint8_t*>(recs), n * sizeof(Record));
    f.close();
  }
}

void SwitchInputs::toJson(JsonArray arr) const {
  for (size_t i = 0; i < SWITCH_COUNT; i++) {
    JsonObject o = arr.add<JsonObject>();
    o["id"] = i;
    o["name"] = getName(i);
    o["color"] = getColor(i);
    o["on"] = (bool)_state[i];
  }
}

void SwitchInputs::historyToJson(uint32_t fromTs, uint32_t toTs, bool sdMounted, JsonObject out) const {
  static constexpr size_t MAX_CHANGES = 1500;  // je Schalter, schützt den RAM
  int initial[SWITCH_COUNT];
  for (size_t i = 0; i < SWITCH_COUNT; i++) initial[i] = -1;  // -1 = unbekannt
  JsonArray lists[SWITCH_COUNT];
  size_t counts[SWITCH_COUNT] = {0};

  JsonArray arr = out["switches"].to<JsonArray>();
  for (size_t i = 0; i < SWITCH_COUNT; i++) {
    JsonObject o = arr.add<JsonObject>();
    o["id"] = i;
    o["name"] = getName(i);
    o["color"] = getColor(i);
    o["on"] = (bool)_state[i];
    lists[i] = o["changes"].to<JsonArray>();
  }

  auto consume = [&](const Record& r) {
    if (r.marker != RECORD_MARKER || r.idx >= SWITCH_COUNT) return;
    if (r.ts < fromTs) { initial[r.idx] = r.on; return; }
    if (r.ts > toTs || counts[r.idx] >= MAX_CHANGES) return;
    JsonArray c = lists[r.idx].add<JsonArray>();
    c.add(r.ts);
    c.add(r.on);
    counts[r.idx]++;
  };

  bool fromSd = false;
  if (sdMounted) {
    File f = SD_MMC.open(SD_SWITCH_LOG, FILE_READ);
    if (f) {
      fromSd = true;
      Record buf[64];
      for (;;) {
        size_t got = f.read(reinterpret_cast<uint8_t*>(buf), sizeof(buf));
        size_t cnt = got / sizeof(Record);
        for (size_t k = 0; k < cnt; k++) consume(buf[k]);
        if (got < sizeof(buf)) break;
      }
      f.close();
    }
  }
  if (!fromSd) {
    lock();
    const size_t start = (_ramHead + RAM_HISTORY - _ramCount) % RAM_HISTORY;
    for (size_t k = 0; k < _ramCount; k++) consume(_ram[(start + k) % RAM_HISTORY]);
    unlock();
  }

  for (size_t i = 0; i < SWITCH_COUNT; i++) {
    if (initial[i] < 0) arr[i]["initial"] = nullptr;
    else arr[i]["initial"] = (bool)initial[i];
  }
}
