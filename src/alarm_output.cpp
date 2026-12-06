// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert

#include "alarm_output.h"
#include "config.h"
#include "json_file.h"
#include "time_series_store.h"

#include <LittleFS.h>
#include <SD_MMC.h>

AlarmOutput alarmOutput;

static constexpr size_t MAX_ALARM_EVENTS = 200;
// Fällt ein Sensor nur kurz unter die Grenze und gleich wieder darüber, wird das
// bestehende Ereignis fortgesetzt statt ein neues anzulegen (kein Flattern im Protokoll).
static constexpr uint32_t ALARM_MERGE_GAP_SEC = 60;
// Während ein Alarm läuft, höchstens jede Minute speichern (Spitzenwert/Dauer)
static constexpr uint32_t ALARM_SAVE_INTERVAL_MS = 60000;
static constexpr const char* SD_ALARM_FILE = "/config/alarms.json";
static constexpr const char* LFS_ALARM_FILE = "/alarms.json";

void AlarmOutput::lock() const {
  if (_mutex) xSemaphoreTake(_mutex, portMAX_DELAY);
}
void AlarmOutput::unlock() const {
  if (_mutex) xSemaphoreGive(_mutex);
}

void AlarmOutput::begin() {
  if (!_mutex) _mutex = xSemaphoreCreateMutex();
  pinMode(ALARM_LED_HIGH_PIN, OUTPUT);
  pinMode(ALARM_LED_LOW_PIN, OUTPUT);
  pinMode(ALARM_BUZZER_PIN, OUTPUT);
  digitalWrite(ALARM_LED_HIGH_PIN, LOW);
  digitalWrite(ALARM_LED_LOW_PIN, LOW);
  digitalWrite(ALARM_BUZZER_PIN, LOW);
  pinMode(ALARM_MUTE_BUTTON_PIN, INPUT);  // BUT1 hat einen Pull-up auf dem Board, gedrückt = LOW

  xTaskCreatePinnedToCore(taskEntry, "alarm_out", 2048, this, 1, nullptr, 0);
}

void AlarmOutput::loadLog() {
  JsonDocument doc;
  bool loaded = false;
  if (timeSeriesStore.isSdMounted()) loaded = jsonfile::load(SD_MMC, SD_ALARM_FILE, doc);
  if (!loaded) {
    doc.clear();
    loaded = jsonfile::load(LittleFS, LFS_ALARM_FILE, doc);
  }
  if (!loaded) return;

  lock();
  _events.clear();
  _nextEventId = doc["nextId"] | 1;
  for (JsonObject o : doc["events"].as<JsonArray>()) {
    if (_events.size() >= MAX_ALARM_EVENTS) break;
    AlarmEvent e;
    e.id = o["id"] | 0;
    if (e.id == 0) continue;
    e.slot = o["slot"] | 0;
    e.high = (o["type"] | String("h")) == "h";
    e.startTs = o["start"] | 0;
    e.endTs = o["end"] | 0;
    e.lastTs = o["last"] | e.startTs;
    e.thresholdC = o["thr"] | 0.0f;
    e.peakC = o["peak"] | 0.0f;
    e.acked = o["ack"] | false;
    e.name = o["name"] | String("?");
    if (e.id >= _nextEventId) _nextEventId = e.id + 1;
    _events.push_back(e);
  }
  recomputeLedsLocked();
  unlock();
  Serial.printf("[ALARM] Fehlerprotokoll geladen: %u Einträge\n", (unsigned)_events.size());
}

void AlarmOutput::saveLog() {
  JsonDocument doc;
  lock();
  doc["nextId"] = _nextEventId;
  JsonArray arr = doc["events"].to<JsonArray>();
  for (const AlarmEvent& e : _events) {
    JsonObject o = arr.add<JsonObject>();
    o["id"] = e.id;
    o["slot"] = e.slot;
    o["type"] = e.high ? "h" : "l";
    o["start"] = e.startTs;
    o["end"] = e.endTs;
    o["last"] = e.lastTs;
    o["thr"] = e.thresholdC;
    o["peak"] = e.peakC;
    o["ack"] = e.acked;
    o["name"] = e.name;
  }
  _lastSaveMs = millis();
  unlock();

  bool ok = false;
  if (timeSeriesStore.isSdMounted()) {
    SD_MMC.mkdir(SD_CONFIG_DIR);
    ok = jsonfile::save(SD_MMC, SD_ALARM_FILE, doc, false);
  }
  if (!ok) jsonfile::save(LittleFS, LFS_ALARM_FILE, doc, false);
}

// LED an, solange ein Alarm läuft oder ein beendeter Alarm noch nicht quittiert ist
void AlarmOutput::recomputeLedsLocked() {
  bool h = false, l = false;
  for (const AlarmEvent& e : _events) {
    if (e.endTs == 0 || !e.acked) {
      if (e.high) h = true; else l = true;
    }
  }
  _ledHigh = h;
  _ledLow = l;
}

void AlarmOutput::update(const std::vector<AlarmSample>& samples, uint32_t nowUnix) {
  bool changed = false;
  uint64_t mask = 0;
  bool anyHigh = false, anyLow = false;

  lock();
  std::vector<bool> stillActive(_events.size(), false);

  for (const AlarmSample& s : samples) {
    if (!s.high && !s.low) continue;
    if (s.slot < 64) mask |= (1ULL << s.slot);
    if (s.high) anyHigh = true; else anyLow = true;

    // Laufendes Ereignis oder ein gerade erst beendetes (noch nicht quittiertes) fortsetzen
    int idx = -1;
    for (size_t i = 0; i < _events.size(); i++) {
      const AlarmEvent& e = _events[i];
      if (e.slot != s.slot || e.high != s.high) continue;
      if (e.endTs == 0) { idx = (int)i; break; }
      if (!e.acked && nowUnix >= e.endTs && nowUnix - e.endTs <= ALARM_MERGE_GAP_SEC) idx = (int)i;
    }
    if (idx >= 0 && _events[idx].endTs != 0) {
      _events[idx].endTs = 0;
      changed = true;
    }
    if (idx < 0) {
      if (_events.size() >= MAX_ALARM_EVENTS) {
        // Ältesten quittierten Eintrag verwerfen, notfalls den ältesten überhaupt
        size_t drop = 0;
        for (size_t i = 0; i < _events.size(); i++) {
          if (_events[i].acked) { drop = i; break; }
        }
        _events.erase(_events.begin() + drop);
        stillActive.erase(stillActive.begin() + drop);
      }
      AlarmEvent e;
      e.id = _nextEventId++;
      e.slot = s.slot;
      e.high = s.high;
      e.startTs = nowUnix;
      e.thresholdC = s.thresholdC;
      e.peakC = s.tempC;
      e.name = s.name;
      _events.push_back(e);
      stillActive.push_back(false);
      idx = (int)_events.size() - 1;
      changed = true;
      Serial.printf("[ALARM] %s: %s (%.2f °C, Grenze %.1f °C)\n", s.name.c_str(),
                    s.high ? "zu warm" : "zu kalt", s.tempC, s.thresholdC);
    }

    AlarmEvent& e = _events[idx];
    stillActive[idx] = true;
    e.lastTs = nowUnix;
    e.name = s.name;
    if (s.high ? (s.tempC > e.peakC) : (s.tempC < e.peakC)) e.peakC = s.tempC;
  }

  // Ereignisse ohne aktuellen Alarm beenden (Ende = letzte Messung im Alarm)
  bool anyOpen = false;
  for (size_t i = 0; i < _events.size(); i++) {
    AlarmEvent& e = _events[i];
    if (e.endTs != 0) continue;
    if (stillActive[i]) { anyOpen = true; continue; }
    e.endTs = e.lastTs ? e.lastTs : nowUnix;
    changed = true;
    Serial.printf("[ALARM] %s: wieder im Normalbereich\n", e.name.c_str());
  }

  // Stummschaltung aufheben, wenn alle Alarme vorbei sind oder ein weiterer Sensor dazukommt
  if (mask == 0 || (mask & ~_lastMask) != 0) _muted = false;
  _lastMask = mask;
  _high = anyHigh;
  _low = anyLow;
  recomputeLedsLocked();
  const bool periodicSave = anyOpen && (millis() - _lastSaveMs >= ALARM_SAVE_INTERVAL_MS);
  unlock();

  if (changed || periodicSave) saveLog();
}

void AlarmOutput::mute() {
  if (_high || _low) _muted = true;
  _testUntilMs = 0;
}

void AlarmOutput::startTest() {
  _testUntilMs = millis() + ALARM_TEST_DURATION_MS;
  if (_testUntilMs == 0) _testUntilMs = 1;
}

size_t AlarmOutput::acknowledge(uint32_t eventId) {
  size_t n = 0;
  lock();
  for (AlarmEvent& e : _events) {
    if (e.acked || e.endTs == 0) continue;  // laufende Alarme erst nach ihrem Ende
    if (eventId != 0 && e.id != eventId) continue;
    e.acked = true;
    n++;
  }
  recomputeLedsLocked();
  unlock();
  if (n) saveLog();
  return n;
}

size_t AlarmOutput::clearAcknowledged() {
  size_t n = 0;
  lock();
  for (size_t i = _events.size(); i-- > 0;) {
    if (_events[i].acked) {
      _events.erase(_events.begin() + i);
      n++;
    }
  }
  unlock();
  if (n) saveLog();
  return n;
}

void AlarmOutput::toJson(JsonObject o) const {
  o["high"] = (bool)_high;
  o["low"] = (bool)_low;
  o["ledHigh"] = (bool)_ledHigh;
  o["ledLow"] = (bool)_ledLow;
  o["muted"] = (bool)_muted;
  o["buzzing"] = (_high || _low) && !_muted;
  size_t open = 0, unacked = 0;
  lock();
  for (const AlarmEvent& e : _events) {
    if (e.endTs == 0) open++;
    else if (!e.acked) unacked++;
  }
  unlock();
  o["active"] = open;
  o["unacked"] = unacked;
}

void AlarmOutput::eventsToJson(JsonArray arr) const {
  lock();
  for (size_t i = _events.size(); i-- > 0;) {
    const AlarmEvent& e = _events[i];
    JsonObject o = arr.add<JsonObject>();
    o["id"] = e.id;
    o["slot"] = e.slot;
    o["name"] = e.name;
    o["type"] = e.high ? "high" : "low";
    o["start"] = e.startTs;
    o["end"] = e.endTs;
    o["last"] = e.lastTs;
    o["thresholdC"] = serialized(String(e.thresholdC, 2));
    o["peakC"] = serialized(String(e.peakC, 2));
    o["acked"] = e.acked;
  }
  unlock();
}

void AlarmOutput::taskEntry(void* self) {
  static_cast<AlarmOutput*>(self)->run();
}

void AlarmOutput::run() {
  // Stumm-Taster (BUT1 bzw. externer Taster parallel an GPIO34):
  // mindestens 50 ms gedrückt (LOW) = stummschalten
  static constexpr uint32_t BUTTON_DEBOUNCE_MS = 50;
  uint32_t pressedSince = 0;
  bool handled = false;
  for (;;) {
    const uint32_t now = millis();

    if (digitalRead(ALARM_MUTE_BUTTON_PIN) == LOW) {
      if (pressedSince == 0) pressedSince = now ? now : 1;
      if (!handled && now - pressedSince >= BUTTON_DEBOUNCE_MS) {
        handled = true;
        mute();
        Serial.println("[ALARM] Pieper per Taster stummgeschaltet");
      }
    } else {
      pressedSince = 0;
      handled = false;
    }

    const bool testing = _testUntilMs != 0 && (int32_t)(_testUntilMs - now) > 0;
    if (_testUntilMs != 0 && !testing) _testUntilMs = 0;

    const bool ledHigh = testing || _ledHigh;
    const bool ledLow = testing || _ledLow;
    const bool buzzerWanted = testing || ((_high || _low) && !_muted);
    // Doppelpiep einmal pro Sekunde: 150 ms an, 100 ms aus, 150 ms an, Rest Pause
    const uint32_t phase = now % 1000;
    const bool beepNow = phase < 150 || (phase >= 250 && phase < 400);

    digitalWrite(ALARM_LED_HIGH_PIN, ledHigh ? HIGH : LOW);
    digitalWrite(ALARM_LED_LOW_PIN, ledLow ? HIGH : LOW);
    digitalWrite(ALARM_BUZZER_PIN, (buzzerWanted && beepNow) ? HIGH : LOW);

    vTaskDelay(pdMS_TO_TICKS(25));
  }
}
