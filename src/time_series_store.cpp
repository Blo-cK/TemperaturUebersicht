// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert

#include "time_series_store.h"
#include "sensor_manager.h"
#include "json_file.h"

#include <LittleFS.h>
#include <SD_MMC.h>
#include <math.h>
#include <time.h>
#include <vector>
#include <algorithm>

TimeSeriesStore timeSeriesStore;

int16_t TimeSeriesStore::clampTempX100(float c) {
  float v = roundf(c * 100.0f);
  if (v < -32760.0f) v = -32760.0f;
  if (v > 32760.0f) v = 32760.0f;
  return (int16_t)v;
}

const char* TimeSeriesStore::tierName(TsTier tier) {
  switch (tier) {
    case TsTier::RAW: return "raw";
    case TsTier::MIN1: return "1m";
    case TsTier::HOUR1: return "1h";
    case TsTier::DAY1: return "1d";
    default: return "auto";
  }
}

bool TimeSeriesStore::begin() {
  if (!_ioMutex) {
    _ioMutex = xSemaphoreCreateMutex();
  }
  remountSd();
  loadSettings();
  _lastFlushMs = millis();
  _lastPruneMs = millis();
  return _sdMounted;
}

bool TimeSeriesStore::remountSd() {
  xSemaphoreTake(_ioMutex, portMAX_DELAY);
  if (_sdMounted) {
    SD_MMC.end();
    _sdMounted = false;
  }
  // 1-Bit SDMMC Modus mit konservativen 20 MHz (SDMMC_FREQ_DEFAULT) für maximale Stabilität & Schonung
  if (SD_MMC.begin(SD_MOUNT_POINT, true, false, SDMMC_FREQ_DEFAULT, 8)) {
    if (SD_MMC.cardType() != CARD_NONE) {
      _sdMounted = true;
      ensureDirectories();
      Serial.printf("[SD] microSD eingebunden (%llu MB gesamt, %llu MB belegt)\n",
                    SD_MMC.totalBytes() / (1024ULL * 1024ULL),
                    SD_MMC.usedBytes() / (1024ULL * 1024ULL));
    } else {
      SD_MMC.end();
    }
  }
  if (!_sdMounted) {
    Serial.println("[SD] Keine microSD-Karte erkannt (Live-Betrieb über RAM-Ringpuffer aktiv)");
  }
  sensorManager.setSdAvailable(_sdMounted);
  _spaceCacheValid = false;
  xSemaphoreGive(_ioMutex);
  return _sdMounted;
}

void TimeSeriesStore::ensureDirectories() {
  if (!_sdMounted) return;
  SD_MMC.mkdir(SD_CONFIG_DIR);
  SD_MMC.mkdir("/ts");
  SD_MMC.mkdir(TS_DIR_RAW);
  SD_MMC.mkdir(TS_DIR_1M);
  SD_MMC.mkdir(TS_DIR_1H);
  SD_MMC.mkdir(TS_DIR_1D);
}

void TimeSeriesStore::loadSettings() {
  JsonDocument doc;
  bool ok = false;

  if (_sdMounted) ok = jsonfile::load(SD_MMC, SD_SETTINGS_FILE, doc);
  if (!ok) {
    doc.clear();
    ok = jsonfile::load(LittleFS, LFS_SETTINGS_BACKUP, doc);
  }
  if (ok) {
    _settings.saveIntervalSec = doc["saveIntervalSec"] | DEFAULT_SAVE_INTERVAL_SEC;
    _settings.flushIntervalSec = doc["flushIntervalSec"] | DEFAULT_SD_FLUSH_INTERVAL_SEC;
    _settings.rawRetentionDays = doc["rawRetentionDays"] | DEFAULT_RAW_RETENTION_DAYS;
    _settings.min1RetentionDays = doc["min1RetentionDays"] | DEFAULT_MIN1_RETENTION_DAYS;
    _spikeCheckedUntil = doc["spikeCheckedUntil"] | 0UL;
  }

  if (_settings.saveIntervalSec < 2) _settings.saveIntervalSec = 2;
  if (_settings.flushIntervalSec < MIN_SD_FLUSH_INTERVAL_SEC) _settings.flushIntervalSec = MIN_SD_FLUSH_INTERVAL_SEC;
}

bool TimeSeriesStore::saveSettings() const {
  JsonDocument doc;
  doc["saveIntervalSec"] = _settings.saveIntervalSec;
  doc["flushIntervalSec"] = _settings.flushIntervalSec;
  doc["rawRetentionDays"] = _settings.rawRetentionDays;
  doc["min1RetentionDays"] = _settings.min1RetentionDays;
  doc["spikeCheckedUntil"] = _spikeCheckedUntil;

  bool ok = false;
  if (_sdMounted) {
    SD_MMC.mkdir(SD_CONFIG_DIR);
    ok = jsonfile::save(SD_MMC, SD_SETTINGS_FILE, doc, true);
  }
  ok = jsonfile::save(LittleFS, LFS_SETTINGS_BACKUP, doc, false) || ok;
  return ok;
}

bool TimeSeriesStore::updateSettings(const StorageSettings& newSettings) {
  xSemaphoreTake(_ioMutex, portMAX_DELAY);
  _settings = newSettings;
  if (_settings.saveIntervalSec < 2) _settings.saveIntervalSec = 2;
  if (_settings.saveIntervalSec > 3600) _settings.saveIntervalSec = 3600;
  if (_settings.flushIntervalSec < MIN_SD_FLUSH_INTERVAL_SEC) _settings.flushIntervalSec = MIN_SD_FLUSH_INTERVAL_SEC;
  if (_settings.flushIntervalSec > 3600) _settings.flushIntervalSec = 3600;
  bool ok = saveSettings();
  xSemaphoreGive(_ioMutex);
  return ok;
}

String TimeSeriesStore::makeFilePath(TsTier tier, uint32_t ts) {
  time_t raw = (time_t)ts;
  struct tm tmUtc;
  gmtime_r(&raw, &tmUtc);
  char buf[48];
  switch (tier) {
    case TsTier::RAW:
      snprintf(buf, sizeof(buf), "%s/%04d-%02d-%02d.bin",
               TS_DIR_RAW, tmUtc.tm_year + 1900, tmUtc.tm_mon + 1, tmUtc.tm_mday);
      break;
    case TsTier::MIN1:
      snprintf(buf, sizeof(buf), "%s/%04d-%02d.bin",
               TS_DIR_1M, tmUtc.tm_year + 1900, tmUtc.tm_mon + 1);
      break;
    case TsTier::HOUR1:
      snprintf(buf, sizeof(buf), "%s/%04d.bin",
               TS_DIR_1H, tmUtc.tm_year + 1900);
      break;
    case TsTier::DAY1:
    default:
      snprintf(buf, sizeof(buf), "%s/archive.bin", TS_DIR_1D);
      break;
  }
  return String(buf);
}

void TimeSeriesStore::pushRawRecord(const TsRecord& r) {
  // Immer in den Live-Ringpuffer schreiben
  _liveRing[_liveHead] = r;
  _liveHead = (_liveHead + 1) % RAW_RAM_BUFFER_CAPACITY;
  if (_liveCount < RAW_RAM_BUFFER_CAPACITY) _liveCount++;

  if (!_sdMounted) return;

  _rawBuf[_rawCount++] = r;
  if (_rawCount >= RAW_RAM_BUFFER_CAPACITY) {
    flushBufferToFiles(_rawBuf, _rawCount, TsTier::RAW);
  }
}

void TimeSeriesStore::pushMin1Record(const TsRecord& r) {
  if (!_sdMounted) return;
  _min1Buf[_min1Count++] = r;
  if (_min1Count >= MIN1_BUF_CAP) {
    flushBufferToFiles(_min1Buf, _min1Count, TsTier::MIN1);
  }
}

void TimeSeriesStore::pushHour1Record(const TsRecord& r) {
  if (!_sdMounted) return;
  _hour1Buf[_hour1Count++] = r;
  if (_hour1Count >= HOUR1_BUF_CAP) {
    flushBufferToFiles(_hour1Buf, _hour1Count, TsTier::HOUR1);
  }
}

void TimeSeriesStore::pushDay1Record(const TsRecord& r) {
  if (!_sdMounted) return;
  _day1Buf[_day1Count++] = r;
  if (_day1Count >= DAY1_BUF_CAP) {
    flushBufferToFiles(_day1Buf, _day1Count, TsTier::DAY1);
  }
}

void TimeSeriesStore::feedAggregator(BucketAcc& acc, uint32_t bucketIdx, uint32_t bucketDurSec,
                                     uint16_t slot, float tempC, TsTier targetTier) {
  if (acc.active && acc.bucketIndex != bucketIdx) {
    if (acc.count > 0) {
      TsRecord out;
      out.ts = acc.bucketIndex * bucketDurSec;
      out.slot = slot;
      out.avgX100 = clampTempX100((float)(acc.sum / (double)acc.count));
      out.minX100 = clampTempX100(acc.minVal);
      out.maxX100 = clampTempX100(acc.maxVal);

      if (targetTier == TsTier::MIN1) pushMin1Record(out);
      else if (targetTier == TsTier::HOUR1) pushHour1Record(out);
      else if (targetTier == TsTier::DAY1) pushDay1Record(out);
    }
    acc = BucketAcc();
  }

  if (!acc.active) {
    acc.active = true;
    acc.bucketIndex = bucketIdx;
    acc.sum = tempC;
    acc.count = 1;
    acc.minVal = tempC;
    acc.maxVal = tempC;
  } else {
    acc.sum += tempC;
    acc.count++;
    if (tempC < acc.minVal) acc.minVal = tempC;
    if (tempC > acc.maxVal) acc.maxVal = tempC;
  }
}

void TimeSeriesStore::tick(uint32_t nowUnix) {
  // Wenn noch keine echte Uhrzeit per NTP/Browser vorhanden ist, überspringen wir SD-Persistenz,
  // oder nutzen Fallback-Uptime im Live-Ring erst sobald Zeit gültig ist
  if (nowUnix < 1700000000UL) return;

  if (_lastSampleUnix != 0 && nowUnix >= _lastSampleUnix &&
      (nowUnix - _lastSampleUnix) < _settings.saveIntervalSec) {
    return;
  }
  _lastSampleUnix = nowUnix;

  // Einmalig nach dem Start (sobald die Uhrzeit gültig ist): Mittelwerte aus Rohdaten wiederherstellen
  if (!_aggregatesRebuilt) {
    _aggregatesRebuilt = true;
    repairStoredSpikes(nowUnix);
    rebuildAggregatesFromRaw(nowUnix);
  }

  // Aktuelle Messwerte von allen aktiven Sensoren abholen
  struct Snap {
    uint16_t slot;
    float tempC;
  };
  Snap snaps[MAX_SENSORS];
  size_t snapCount = 0;

  sensorManager.lock();
  for (uint16_t s = 0; s < MAX_SENSORS; s++) {
    const SensorInfo* info = sensorManager.getSensorBySlot(s);
    if (info && info->online && !isnan(info->currentTempC)) {
      snaps[snapCount++] = { s, info->currentTempC };
    }
  }
  sensorManager.unlock();

  if (snapCount == 0) return;

  xSemaphoreTake(_ioMutex, portMAX_DELAY);
  uint32_t minIdx = nowUnix / 60UL;
  uint32_t hourIdx = nowUnix / 3600UL;
  uint32_t dayIdx = nowUnix / 86400UL;

  for (size_t i = 0; i < snapCount; i++) {
    uint16_t slot = snaps[i].slot;
    float t = snaps[i].tempC;
    int16_t tx100 = clampTempX100(t);

    TsRecord rawRec = { nowUnix, slot, tx100, tx100, tx100 };
    pushRawRecord(rawRec);

    feedAggregator(_acc1m[slot], minIdx, 60UL, slot, t, TsTier::MIN1);
    feedAggregator(_acc1h[slot], hourIdx, 3600UL, slot, t, TsTier::HOUR1);
    feedAggregator(_acc1d[slot], dayIdx, 86400UL, slot, t, TsTier::DAY1);
  }

  // Gebündelter SD-Flush erst nach Ablauf von flushIntervalSec (z.B. alle 5 Minuten)
  uint32_t nowMs = millis();
  if (_sdMounted && (nowMs - _lastFlushMs >= _settings.flushIntervalSec * 1000UL)) {
    flushBufferToFiles(_rawBuf, _rawCount, TsTier::RAW);
    flushBufferToFiles(_min1Buf, _min1Count, TsTier::MIN1);
    flushBufferToFiles(_hour1Buf, _hour1Count, TsTier::HOUR1);
    flushBufferToFiles(_day1Buf, _day1Count, TsTier::DAY1);
    _lastFlushMs = nowMs;
  }

  // Einmal pro Stunde alte Dateien gemäß Aufbewahrungsregeln aufräumen
  if (_sdMounted && (nowMs - _lastPruneMs >= 3600000UL)) {
    _lastPruneMs = nowMs;
    xSemaphoreGive(_ioMutex);
    pruneOldFiles(nowUnix);
    return;
  }

  xSemaphoreGive(_ioMutex);
}

void TimeSeriesStore::rebuildAggregatesFromRaw(uint32_t nowUnix) {
  if (!_sdMounted) return;
  uint32_t startMs = millis();

  // Zeitfenster: Beginn des Vortags (UTC) bis jetzt – deckt auch einen Ausfall über Mitternacht ab
  const uint32_t fromTs = (nowUnix / 86400UL - 1UL) * 86400UL;

  // 1. Letzten bereits gespeicherten Mittelwert je Sensor und Stufe ermitteln
  std::vector<uint32_t> last1m(MAX_SENSORS, 0), last1h(MAX_SENSORS, 0), last1d(MAX_SENSORS, 0);
  streamRecords(TsTier::MIN1, fromTs, nowUnix, nullptr,
                [&](const TsRecord& r) { if (r.ts > last1m[r.slot]) last1m[r.slot] = r.ts; });
  streamRecords(TsTier::HOUR1, fromTs, nowUnix, nullptr,
                [&](const TsRecord& r) { if (r.ts > last1h[r.slot]) last1h[r.slot] = r.ts; });
  streamRecords(TsTier::DAY1, fromTs, nowUnix, nullptr,
                [&](const TsRecord& r) { if (r.ts > last1d[r.slot]) last1d[r.slot] = r.ts; });

  // 2. Rohdaten chronologisch neu aggregieren
  struct Acc { uint32_t idx = 0; double sum = 0; uint32_t cnt = 0; int16_t mn = 0, mx = 0; bool active = false; };
  struct SlotAcc { Acc m, h, d; };
  std::vector<SlotAcc> acc(MAX_SENSORS);
  size_t addedM = 0, addedH = 0, addedD = 0, rawCount = 0;

  // Abgeschlossenen Bucket schreiben, falls er nach dem letzten gespeicherten Wert liegt
  auto emit = [&](const Acc& a, uint32_t dur, uint16_t slot, uint32_t lastTs, TsTier tier) {
    uint32_t ts = a.idx * dur;
    if (!a.active || a.cnt == 0 || ts <= lastTs) return;
    TsRecord out = { ts, slot, (int16_t)lround(a.sum / (double)a.cnt), a.mn, a.mx };
    if (tier == TsTier::MIN1) { pushMin1Record(out); addedM++; }
    else if (tier == TsTier::HOUR1) { pushHour1Record(out); addedH++; }
    else { pushDay1Record(out); addedD++; }
  };
  auto feed = [&](Acc& a, uint32_t idx, uint32_t dur, const TsRecord& r, uint32_t lastTs, TsTier tier) {
    if (a.active && a.idx != idx) {
      emit(a, dur, r.slot, lastTs, tier);
      a = Acc();
    }
    if (!a.active) {
      a.active = true; a.idx = idx; a.sum = r.avgX100; a.cnt = 1; a.mn = r.minX100; a.mx = r.maxX100;
    } else {
      a.sum += r.avgX100; a.cnt++;
      if (r.minX100 < a.mn) a.mn = r.minX100;
      if (r.maxX100 > a.mx) a.mx = r.maxX100;
    }
  };

  // streamRecords hält den IO-Mutex während der Callbacks -> push*/flush sind hier sicher
  streamRecords(TsTier::RAW, fromTs, nowUnix, nullptr, [&](const TsRecord& r) {
    rawCount++;
    SlotAcc& sa = acc[r.slot];
    feed(sa.m, r.ts / 60UL, 60UL, r, last1m[r.slot], TsTier::MIN1);
    feed(sa.h, r.ts / 3600UL, 3600UL, r, last1h[r.slot], TsTier::HOUR1);
    feed(sa.d, r.ts / 86400UL, 86400UL, r, last1d[r.slot], TsTier::DAY1);
  });

  // 3. Offene Buckets: laufende in die Akkumulatoren übernehmen, abgeschlossene schreiben
  xSemaphoreTake(_ioMutex, portMAX_DELAY);
  const uint32_t curM = nowUnix / 60UL, curH = nowUnix / 3600UL, curD = nowUnix / 86400UL;
  auto seed = [](BucketAcc& dst, const Acc& a) {
    dst = BucketAcc();
    dst.active = true;
    dst.bucketIndex = a.idx;
    dst.sum = a.sum / 100.0;
    dst.count = a.cnt;
    dst.minVal = a.mn / 100.0f;
    dst.maxVal = a.mx / 100.0f;
  };
  for (uint16_t s = 0; s < MAX_SENSORS; s++) {
    const SlotAcc& sa = acc[s];
    if (sa.m.active) { if (sa.m.idx == curM) seed(_acc1m[s], sa.m); else emit(sa.m, 60UL, s, last1m[s], TsTier::MIN1); }
    if (sa.h.active) { if (sa.h.idx == curH) seed(_acc1h[s], sa.h); else emit(sa.h, 3600UL, s, last1h[s], TsTier::HOUR1); }
    if (sa.d.active) { if (sa.d.idx == curD) seed(_acc1d[s], sa.d); else emit(sa.d, 86400UL, s, last1d[s], TsTier::DAY1); }
  }
  flushBufferToFiles(_min1Buf, _min1Count, TsTier::MIN1);
  flushBufferToFiles(_hour1Buf, _hour1Count, TsTier::HOUR1);
  flushBufferToFiles(_day1Buf, _day1Count, TsTier::DAY1);
  xSemaphoreGive(_ioMutex);

  Serial.printf("[SD] Mittelwerte aus %u Rohwerten wiederhergestellt: +%u Min, +%u Std, +%u Tag (%lu ms)\n",
                (unsigned)rawCount, (unsigned)addedM, (unsigned)addedH, (unsigned)addedD,
                (unsigned long)(millis() - startMs));
}

bool TimeSeriesStore::flushBufferToFiles(TsRecord* buf, size_t& count, TsTier tier) {
  if (!_sdMounted || count == 0) {
    count = 0;
    return false;
  }

  // Da Records chronologisch im Puffer liegen, gehören fast immer alle zur selben Datei.
  // Falls ein Tages-/Monatswechsel mitten im Puffer liegt, schreiben wir zusammenhängende Runs in einem Stück!
  bool allOk = true;
  size_t idx = 0;
  while (idx < count) {
    String path = makeFilePath(tier, buf[idx].ts);
    size_t runEnd = idx + 1;
    while (runEnd < count && makeFilePath(tier, buf[runEnd].ts) == path) {
      runEnd++;
    }

    size_t runLen = runEnd - idx;
    size_t byteLen = runLen * sizeof(TsRecord);

    File f = SD_MMC.open(path.c_str(), FILE_APPEND);
    if (!f) {
      ensureDirectories();
      f = SD_MMC.open(path.c_str(), FILE_APPEND);
    }
    if (f) {
      size_t written = f.write((const uint8_t*)(&buf[idx]), byteLen);
      f.close();
      if (written == byteLen) {
        _totalFlushes++;
        _totalBytesWritten += written;
      } else {
        allOk = false;
      }
    } else {
      allOk = false;
      Serial.printf("[SD] Schreibfehler auf %s\n", path.c_str());
    }
    idx = runEnd;
  }

  count = 0;
  return allOk;
}

bool TimeSeriesStore::flushToSd() {
  xSemaphoreTake(_ioMutex, portMAX_DELAY);
  if (!_sdMounted) {
    xSemaphoreGive(_ioMutex);
    return false;
  }
  bool ok = true;
  if (_rawCount > 0) ok &= flushBufferToFiles(_rawBuf, _rawCount, TsTier::RAW);
  if (_min1Count > 0) ok &= flushBufferToFiles(_min1Buf, _min1Count, TsTier::MIN1);
  if (_hour1Count > 0) ok &= flushBufferToFiles(_hour1Buf, _hour1Count, TsTier::HOUR1);
  if (_day1Count > 0) ok &= flushBufferToFiles(_day1Buf, _day1Count, TsTier::DAY1);
  _lastFlushMs = millis();
  _spaceCacheValid = false;
  xSemaphoreGive(_ioMutex);
  return ok;
}

static uint32_t parseDateStartUnix(int year, int month, int day) {
  struct tm t = {};
  t.tm_year = year - 1900;
  t.tm_mon = month - 1;
  t.tm_mday = day;
  // Einfache UTC-Näherung (für Aufbewahrungstage auf +/- 1 Tag exakt)
  // Tage seit 1970-01-01:
  int y = year;
  int m = month;
  y -= (m <= 2);
  const int era = (y >= 0 ? y : y - 399) / 400;
  const unsigned yoe = (unsigned)(y - era * 400);
  const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + day - 1;
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  long days = era * 146097L + (long)doe - 719468L;
  return (days > 0) ? (uint32_t)days * 86400UL : 0;
}

void TimeSeriesStore::pruneOldFiles(uint32_t nowUnix) {
  if (!_sdMounted || nowUnix < 1700000000UL) return;

  xSemaphoreTake(_ioMutex, portMAX_DELAY);

  // 1. Rohdaten-Tagesdateien (/ts/raw/YYYY-MM-DD.bin)
  if (_settings.rawRetentionDays > 0) {
    uint32_t cutoff = nowUnix - (_settings.rawRetentionDays * 86400UL);
    File dir = SD_MMC.open(TS_DIR_RAW);
    if (dir && dir.isDirectory()) {
      std::vector<String> toDelete;
      File entry = dir.openNextFile();
      while (entry) {
        String name = entry.name();
        entry.close();
        int slash = name.lastIndexOf('/');
        if (slash >= 0) name = name.substring(slash + 1);
        int y = 0, m = 0, d = 0;
        if (sscanf(name.c_str(), "%4d-%2d-%2d.bin", &y, &m, &d) == 3) {
          uint32_t fileEndTs = parseDateStartUnix(y, m, d) + 86400UL;
          if (fileEndTs < cutoff) {
            toDelete.push_back(String(TS_DIR_RAW) + "/" + name);
          }
        }
        entry = dir.openNextFile();
      }
      dir.close();
      for (const String& p : toDelete) {
        SD_MMC.remove(p.c_str());
        Serial.printf("[SD-Prune] Alte Rohdatei entfernt: %s\n", p.c_str());
      }
    }
  }

  // 2. Minuten-Monatsdateien (/ts/1m/YYYY-MM.bin)
  if (_settings.min1RetentionDays > 0) {
    uint32_t cutoff = nowUnix - (_settings.min1RetentionDays * 86400UL);
    File dir = SD_MMC.open(TS_DIR_1M);
    if (dir && dir.isDirectory()) {
      std::vector<String> toDelete;
      File entry = dir.openNextFile();
      while (entry) {
        String name = entry.name();
        entry.close();
        int slash = name.lastIndexOf('/');
        if (slash >= 0) name = name.substring(slash + 1);
        int y = 0, m = 0;
        if (sscanf(name.c_str(), "%4d-%2d.bin", &y, &m) == 2) {
          int nextY = (m == 12) ? (y + 1) : y;
          int nextM = (m == 12) ? 1 : (m + 1);
          uint32_t fileEndTs = parseDateStartUnix(nextY, nextM, 1);
          if (fileEndTs < cutoff) {
            toDelete.push_back(String(TS_DIR_1M) + "/" + name);
          }
        }
        entry = dir.openNextFile();
      }
      dir.close();
      for (const String& p : toDelete) {
        SD_MMC.remove(p.c_str());
        Serial.printf("[SD-Prune] Alte Monatsdatei entfernt: %s\n", p.c_str());
      }
    }
  }

  // Stunden- und Tagesdateien werden nie gelöscht (dauerhaftes Langzeitarchiv)

  _spaceCacheValid = false;

  xSemaphoreGive(_ioMutex);
}

TsTier TimeSeriesStore::chooseBestTier(uint32_t fromTs, uint32_t toTs, uint32_t nowUnix) const {
  if (toTs <= fromTs) return TsTier::RAW;
  uint32_t span = toTs - fromTs;
  uint32_t ageOfStart = (nowUnix > fromTs) ? (nowUnix - fromTs) : 0;

  // Wenn Zeitraum im Rohdatenfenster liegt und <= 12 Stunden umfasst -> RAW
  bool rawCovers = (_settings.rawRetentionDays == 0) ||
                   (ageOfStart <= _settings.rawRetentionDays * 86400UL);
  if (rawCovers && span <= 12UL * 3600UL) {
    return TsTier::RAW;
  }

  bool min1Covers = (_settings.min1RetentionDays == 0) ||
                    (ageOfStart <= _settings.min1RetentionDays * 86400UL);
  if (min1Covers && span <= 14UL * 86400UL) {
    return TsTier::MIN1;
  }

  // Stundenwerte sind immer vollständig vorhanden
  if (span <= 366UL * 86400UL) {
    return TsTier::HOUR1;
  }

  return TsTier::DAY1;
}

void TimeSeriesStore::streamRecords(TsTier tier,
                                    uint32_t fromTs,
                                    uint32_t toTs,
                                    const bool* slotFilter,
                                    std::function<void(const TsRecord&)> onRecord) const {
  xSemaphoreTake(_ioMutex, portMAX_DELAY);

  uint32_t lastEmittedTs = 0;

  auto emitIfMatch = [&](const TsRecord& r) {
    if (r.ts < fromTs || r.ts > toTs) return;
    if (r.slot >= MAX_SENSORS) return;
    if (slotFilter && !slotFilter[r.slot]) return;
    if (r.ts > lastEmittedTs) lastEmittedTs = r.ts;
    onRecord(r);
  };

  if (_sdMounted) {
    const char* dirPath = TS_DIR_RAW;
    if (tier == TsTier::MIN1) dirPath = TS_DIR_1M;
    else if (tier == TsTier::HOUR1) dirPath = TS_DIR_1H;
    else if (tier == TsTier::DAY1) dirPath = TS_DIR_1D;

    std::vector<String> files;
    File dir = SD_MMC.open(dirPath);
    if (dir && dir.isDirectory()) {
      File entry = dir.openNextFile();
      while (entry) {
        String name = entry.name();
        entry.close();
        int slash = name.lastIndexOf('/');
        if (slash >= 0) name = name.substring(slash + 1);
        if (name.endsWith(".bin")) {
          // Schneller Datums-Vorfilter anhand des Dateinamens
          bool relevant = true;
          if (tier == TsTier::RAW) {
            int y = 0, m = 0, d = 0;
            if (sscanf(name.c_str(), "%4d-%2d-%2d.bin", &y, &m, &d) == 3) {
              uint32_t fs = parseDateStartUnix(y, m, d);
              uint32_t fe = fs + 86400UL;
              if (fe < fromTs || fs > toTs) relevant = false;
            }
          } else if (tier == TsTier::MIN1) {
            int y = 0, m = 0;
            if (sscanf(name.c_str(), "%4d-%2d.bin", &y, &m) == 2) {
              uint32_t fs = parseDateStartUnix(y, m, 1);
              int ny = (m == 12) ? y + 1 : y;
              int nm = (m == 12) ? 1 : m + 1;
              uint32_t fe = parseDateStartUnix(ny, nm, 1);
              if (fe < fromTs || fs > toTs) relevant = false;
            }
          } else if (tier == TsTier::HOUR1) {
            int y = 0;
            if (sscanf(name.c_str(), "%4d.bin", &y) == 1) {
              uint32_t fs = parseDateStartUnix(y, 1, 1);
              uint32_t fe = parseDateStartUnix(y + 1, 1, 1);
              if (fe < fromTs || fs > toTs) relevant = false;
            }
          }
          if (relevant) {
            files.push_back(String(dirPath) + "/" + name);
          }
        }
        entry = dir.openNextFile();
      }
      dir.close();
    }

    std::sort(files.begin(), files.end());

    // Chunked Read (170 Records = 2040 Byte pro Lesezugriff -> schnell & RAM-sparend)
    TsRecord chunk[170];
    for (const String& fp : files) {
      File f = SD_MMC.open(fp.c_str(), FILE_READ);
      if (!f) continue;
      while (f.available() >= (int)sizeof(TsRecord)) {
        size_t bytesRead = f.read((uint8_t*)chunk, sizeof(chunk));
        size_t n = bytesRead / sizeof(TsRecord);
        for (size_t i = 0; i < n; i++) {
          emitIfMatch(chunk[i]);
        }
      }
      f.close();
    }

    // Noch ungeschriebene RAM-Puffer derselben Stufe nahtlos anhängen!
    if (tier == TsTier::RAW) {
      for (size_t i = 0; i < _rawCount; i++) emitIfMatch(_rawBuf[i]);
    } else if (tier == TsTier::MIN1) {
      for (size_t i = 0; i < _min1Count; i++) emitIfMatch(_min1Buf[i]);
      // Falls bis "Jetzt" abgefragt wird, auch aktuellen laufenden Minuten-Akkumulator anhängen
      for (uint16_t s = 0; s < MAX_SENSORS; s++) {
        if (_acc1m[s].active && _acc1m[s].count > 0) {
          uint32_t ts = _acc1m[s].bucketIndex * 60UL;
          if (ts > lastEmittedTs) {
            TsRecord cur = {
              ts, s,
              clampTempX100((float)(_acc1m[s].sum / (double)_acc1m[s].count)),
              clampTempX100(_acc1m[s].minVal),
              clampTempX100(_acc1m[s].maxVal)
            };
            emitIfMatch(cur);
          }
        }
      }
    } else if (tier == TsTier::HOUR1) {
      for (size_t i = 0; i < _hour1Count; i++) emitIfMatch(_hour1Buf[i]);
      for (uint16_t s = 0; s < MAX_SENSORS; s++) {
        if (_acc1h[s].active && _acc1h[s].count > 0) {
          uint32_t ts = _acc1h[s].bucketIndex * 3600UL;
          if (ts > lastEmittedTs) {
            TsRecord cur = {
              ts, s,
              clampTempX100((float)(_acc1h[s].sum / (double)_acc1h[s].count)),
              clampTempX100(_acc1h[s].minVal),
              clampTempX100(_acc1h[s].maxVal)
            };
            emitIfMatch(cur);
          }
        }
      }
    } else if (tier == TsTier::DAY1) {
      for (size_t i = 0; i < _day1Count; i++) emitIfMatch(_day1Buf[i]);
    }
  } else {
    // Fallback ohne SD-Karte: Live-Ringpuffer aus dem RAM ausgeben
    size_t start = (_liveCount < RAW_RAM_BUFFER_CAPACITY) ? 0 : _liveHead;
    for (size_t i = 0; i < _liveCount; i++) {
      size_t idx = (start + i) % RAW_RAM_BUFFER_CAPACITY;
      emitIfMatch(_liveRing[idx]);
    }
  }

  xSemaphoreGive(_ioMutex);
}

void TimeSeriesStore::serializeStorageStatus(JsonObject out, size_t activeSensorCount) const {
  xSemaphoreTake(_ioMutex, portMAX_DELAY);

  if (_sdMounted && (!_spaceCacheValid || millis() - _cachedSpaceMs >= 60000UL)) {
    _cachedTotalBytes = SD_MMC.totalBytes();
    _cachedUsedBytes = SD_MMC.usedBytes();
    _cachedSpaceMs = millis();
    _spaceCacheValid = true;
  }
  uint64_t totalB = _sdMounted ? _cachedTotalBytes : 0ULL;
  uint64_t usedB = _sdMounted ? _cachedUsedBytes : 0ULL;
  uint64_t freeB = (totalB > usedB) ? (totalB - usedB) : 0ULL;

  out["sdMounted"] = _sdMounted;
  out["totalBytes"] = totalB;
  out["usedBytes"] = usedB;
  out["freeBytes"] = freeB;
  out["bufferedRecords"] = _rawCount + _min1Count + _hour1Count + _day1Count;
  out["totalFlushes"] = _totalFlushes;
  out["totalBytesWrittenSession"] = _totalBytesWritten;
  uint32_t elapsedSec = (millis() - _lastFlushMs) / 1000UL;
  out["nextFlushInSec"] = (elapsedSec < _settings.flushIntervalSec)
                            ? (_settings.flushIntervalSec - elapsedSec) : 0;

  JsonObject cfg = out["settings"].to<JsonObject>();
  cfg["saveIntervalSec"] = _settings.saveIntervalSec;
  cfg["flushIntervalSec"] = _settings.flushIntervalSec;
  cfg["rawRetentionDays"] = _settings.rawRetentionDays;
  cfg["min1RetentionDays"] = _settings.min1RetentionDays;

  // Speicherreichweiten-Rechnung (mit 15% FAT32-Cluster-Overhead)
  size_t nSens = (activeSensorCount > 0) ? activeSensorCount : 1;
  double recSize = 12.0 * 1.15;
  double ptsPerDayRaw = 86400.0 / (double)_settings.saveIntervalSec;

  double plateauBytes = 0.0;
  double yearlyGrowthBytes = 0.0;

  if (_settings.rawRetentionDays > 0) {
    plateauBytes += (double)nSens * ptsPerDayRaw * (double)_settings.rawRetentionDays * recSize;
  } else {
    yearlyGrowthBytes += (double)nSens * ptsPerDayRaw * 365.25 * recSize;
  }

  if (_settings.min1RetentionDays > 0) {
    plateauBytes += (double)nSens * 1440.0 * (double)_settings.min1RetentionDays * recSize;
  } else {
    yearlyGrowthBytes += (double)nSens * 1440.0 * 365.25 * recSize;
  }

  // Stunden- und Tageswerte wachsen dauerhaft
  yearlyGrowthBytes += (double)nSens * 24.0 * 365.25 * recSize;
  yearlyGrowthBytes += (double)nSens * 1.0 * 365.25 * recSize;

  double usableFree = (_sdMounted ? (double)freeB : (30.0 * 1024.0 * 1024.0 * 1024.0)) * 0.92;
  double remainingAfterPlateau = usableFree - plateauBytes;
  double estYears = 999.0;
  if (remainingAfterPlateau <= 0) {
    double dailyTotal = ((double)nSens * ptsPerDayRaw * recSize);
    estYears = (usableFree / (dailyTotal > 1.0 ? dailyTotal : 1.0)) / 365.25;
  } else if (yearlyGrowthBytes > 1.0) {
    estYears = remainingAfterPlateau / yearlyGrowthBytes;
    if (estYears > 999.0) estYears = 999.0;
  }

  JsonObject est = out["estimate"].to<JsonObject>();
  est["sensorCountBasis"] = nSens;
  est["plateauMB"] = serialized(String(plateauBytes / (1024.0 * 1024.0), 2));
  est["yearlyGrowthMB"] = serialized(String(yearlyGrowthBytes / (1024.0 * 1024.0), 2));
  est["estimatedYears"] = serialized(String(estYears, 1));
  est["flushesPerDay"] = 86400UL / _settings.flushIntervalSec;

  xSemaphoreGive(_ioMutex);
}

// ============================================================================
// Ausreißer in gespeicherten Rohdaten entfernen
// ============================================================================
namespace {
// Grenzwerte der Erkennung (Temperaturen * 100)
constexpr int SPIKE_JUMP_X100 = 500;    // Ausreißer weicht > 5 K von den Nachbarwerten ab
constexpr int SPIKE_STABLE_X100 = 200;  // Nachbarwerte untereinander max. 2 K auseinander
constexpr int SPIKE_LEVEL_X100 = 300;   // Wert vor und nach dem Ausreißer max. 3 K auseinander
constexpr int16_t POWER_ON_X100 = 8500; // DS18B20-Einschaltwert 85,00 °C
constexpr int16_t MIN_VALID_X100 = -6000;
constexpr int16_t MAX_VALID_X100 = 13000;
constexpr uint32_t SPIKE_GAP_SEC = 60;  // größere Lücke = neuer Messabschnitt
constexpr uint8_t SPIKE_MAX_RUN = 3;    // max. Anzahl aufeinanderfolgender Ausreißer
constexpr uint8_t SPIKE_WIN = SPIKE_MAX_RUN + 3;

struct SpikeSample {
  uint32_t ts;
  int16_t v;
  uint16_t slot;
  uint16_t file;
  uint32_t rec;
};

struct SpikeWindow {
  SpikeSample s[SPIKE_WIN];
  uint8_t n = 0;
  uint16_t segLen = 0;
  bool segStartInWin = true;  // s[0] ist der erste Wert des Messabschnitts
  bool any = false;
  uint32_t lastTs = 0;
};

struct AggFix {
  TsTier tier;
  uint16_t slot;
  uint32_t start;
  uint32_t dur;
  double sum;
  uint32_t cnt;
  int16_t mn;
  int16_t mx;
};

inline int devX100(int16_t a, int16_t b) { return abs((int)a - (int)b); }
}  // namespace

void TimeSeriesStore::repairStoredSpikes(uint32_t nowUnix) {
  if (!_sdMounted) return;
  const uint32_t startMs = millis();
  xSemaphoreTake(_ioMutex, portMAX_DELAY);

  // 1. Rohdateien ab dem zuletzt geprüften Tag (mit einem Tag Überlappung)
  const uint32_t fromDay = (_spikeCheckedUntil >= 86400UL)
                             ? (_spikeCheckedUntil / 86400UL - 1UL) * 86400UL : 0;
  std::vector<String> files;
  File dir = SD_MMC.open(TS_DIR_RAW);
  if (dir && dir.isDirectory()) {
    File entry = dir.openNextFile();
    while (entry) {
      String name = entry.name();
      entry.close();
      int slash = name.lastIndexOf('/');
      if (slash >= 0) name = name.substring(slash + 1);
      int y = 0, m = 0, d = 0;
      if (sscanf(name.c_str(), "%4d-%2d-%2d.bin", &y, &m, &d) == 3 &&
          parseDateStartUnix(y, m, d) >= fromDay) {
        files.push_back(String(TS_DIR_RAW) + "/" + name);
      }
      entry = dir.openNextFile();
    }
    dir.close();
  }
  std::sort(files.begin(), files.end());

  // 2. Je Sensor chronologisch durchlaufen und Ausreißer erkennen
  std::vector<SpikeWindow> win(MAX_SENSORS);
  std::vector<SpikeSample> deleted;
  size_t scanned = 0;

  auto drop = [&](SpikeWindow& w, uint8_t from, uint8_t count) {
    for (uint8_t i = 0; i < count; i++) deleted.push_back(w.s[from + i]);
    for (uint8_t i = from + count; i < w.n; i++) w.s[i - count] = w.s[i];
    w.n -= count;
  };

  // Ausreißer zwischen zwei passenden Werten bzw. direkt am Anfang eines Messabschnitts
  auto checkRuns = [&](SpikeWindow& w) {
    if (w.n < 3) return;
    const int16_t b1 = w.s[w.n - 2].v;
    const int16_t b2 = w.s[w.n - 1].v;
    if (devX100(b1, b2) > SPIKE_STABLE_X100) return;
    for (uint8_t k = 1; k <= SPIKE_MAX_RUN && w.n >= k + 2; k++) {
      const uint8_t runStart = w.n - 2 - k;
      const bool hasPrev = runStart > 0;
      if (!hasPrev && (!w.segStartInWin || b1 == POWER_ON_X100 || b2 == POWER_ON_X100)) break;
      const int16_t p = hasPrev ? w.s[runStart - 1].v : 0;
      if (hasPrev && devX100(p, b1) > SPIKE_LEVEL_X100) continue;
      bool allOut = true;
      for (uint8_t i = runStart; i < runStart + k && allOut; i++) {
        if (devX100(w.s[i].v, b1) <= SPIKE_JUMP_X100) allOut = false;
        if (hasPrev && devX100(w.s[i].v, p) <= SPIKE_JUMP_X100) allOut = false;
      }
      if (allOut) {
        drop(w, runStart, k);
        return;
      }
    }
  };

  // Ausreißer am Ende eines Messabschnitts (z. B. beim Abstecken) und
  // kurze Abschnitte, die nur aus dem Einschaltwert 85,00 °C bestehen
  auto finishSegment = [&](SpikeWindow& w) {
    for (uint8_t k = 1; k <= SPIKE_MAX_RUN && w.n >= k + 2; k++) {
      const int16_t q1 = w.s[w.n - k - 2].v;
      const int16_t q2 = w.s[w.n - k - 1].v;
      if (devX100(q1, q2) > SPIKE_STABLE_X100) continue;
      bool allOut = true;
      for (uint8_t i = w.n - k; i < w.n && allOut; i++) {
        if (devX100(w.s[i].v, q2) <= SPIKE_JUMP_X100) allOut = false;
      }
      if (allOut) {
        drop(w, w.n - k, k);
        break;
      }
    }
    if (w.segStartInWin && w.segLen <= SPIKE_MAX_RUN && w.n > 0) {
      bool allPowerOn = true;
      for (uint8_t i = 0; i < w.n; i++) {
        if (w.s[i].v != POWER_ON_X100) allPowerOn = false;
      }
      if (allPowerOn) drop(w, 0, w.n);
    }
    w.n = 0;
    w.segLen = 0;
    w.segStartInWin = true;
  };

  auto feed = [&](const SpikeSample& x) {
    if (x.v < MIN_VALID_X100 || x.v > MAX_VALID_X100) {  // außerhalb jedes möglichen Messbereichs
      deleted.push_back(x);
      return;
    }
    SpikeWindow& w = win[x.slot];
    if (w.any && (x.ts <= w.lastTs || x.ts - w.lastTs > SPIKE_GAP_SEC)) finishSegment(w);
    w.any = true;
    w.lastTs = x.ts;
    if (w.n == SPIKE_WIN) {
      for (uint8_t i = 1; i < w.n; i++) w.s[i - 1] = w.s[i];
      w.n--;
      w.segStartInWin = false;
    }
    w.s[w.n++] = x;
    w.segLen++;
    checkRuns(w);
  };

  std::vector<TsRecord> chunk(170);
  for (size_t fi = 0; fi < files.size(); fi++) {
    File f = SD_MMC.open(files[fi].c_str(), FILE_READ);
    if (!f) continue;
    uint32_t rec = 0;
    while (f.available() >= (int)sizeof(TsRecord)) {
      size_t n = f.read((uint8_t*)chunk.data(), chunk.size() * sizeof(TsRecord)) / sizeof(TsRecord);
      if (n == 0) break;
      for (size_t i = 0; i < n; i++, rec++) {
        const TsRecord& r = chunk[i];
        if (r.slot >= MAX_SENSORS) continue;  // bereits gelöscht
        scanned++;
        feed({ r.ts, r.avgX100, r.slot, (uint16_t)fi, rec });
      }
    }
    f.close();
  }
  for (auto& w : win) {
    if (w.any) finishSegment(w);
  }

  // 3. Ausreißer in den Rohdateien als gelöscht markieren (ungültiger Slot -> wird beim Lesen übersprungen)
  const uint16_t DELETED_SLOT = 0xFFFF;
  std::sort(deleted.begin(), deleted.end(), [](const SpikeSample& a, const SpikeSample& b) {
    return a.file != b.file ? a.file < b.file : a.rec < b.rec;
  });
  for (size_t i = 0; i < deleted.size();) {
    const uint16_t fi = deleted[i].file;
    File f = SD_MMC.open(files[fi].c_str(), "r+");
    for (; i < deleted.size() && deleted[i].file == fi; i++) {
      const SpikeSample& d = deleted[i];
      Serial.printf("[SD] Ausreißer gelöscht: Slot #%u, %.2f °C (ts %lu)\n",
                    (unsigned)d.slot, d.v / 100.0f, (unsigned long)d.ts);
      if (f && f.seek((size_t)d.rec * sizeof(TsRecord) + offsetof(TsRecord, slot))) {
        f.write((const uint8_t*)&DELETED_SLOT, sizeof(DELETED_SLOT));
      }
    }
    if (f) f.close();
  }

  // 4. Betroffene Minuten-, Stunden- und Tageswerte aus den bereinigten Rohdaten neu berechnen
  std::vector<AggFix> fixes;
  auto addFix = [&](TsTier tier, uint16_t slot, uint32_t ts, uint32_t dur) {
    const uint32_t start = ts / dur * dur;
    for (const auto& fx : fixes) {
      if (fx.tier == tier && fx.slot == slot && fx.start == start) return;
    }
    fixes.push_back({ tier, slot, start, dur, 0.0, 0, 0, 0 });
  };
  for (const auto& d : deleted) {
    addFix(TsTier::MIN1, d.slot, d.ts, 60UL);
    addFix(TsTier::HOUR1, d.slot, d.ts, 3600UL);
    addFix(TsTier::DAY1, d.slot, d.ts, 86400UL);
  }

  std::vector<uint32_t> days;
  for (const auto& fx : fixes) {
    const uint32_t day = fx.start / 86400UL;
    if (std::find(days.begin(), days.end(), day) == days.end()) days.push_back(day);
  }
  for (uint32_t day : days) {
    File f = SD_MMC.open(makeFilePath(TsTier::RAW, day * 86400UL).c_str(), FILE_READ);
    if (!f) continue;
    while (f.available() >= (int)sizeof(TsRecord)) {
      size_t n = f.read((uint8_t*)chunk.data(), chunk.size() * sizeof(TsRecord)) / sizeof(TsRecord);
      if (n == 0) break;
      for (size_t i = 0; i < n; i++) {
        const TsRecord& r = chunk[i];
        if (r.slot >= MAX_SENSORS) continue;
        for (auto& fx : fixes) {
          if (fx.slot != r.slot || r.ts < fx.start || r.ts >= fx.start + fx.dur) continue;
          if (fx.cnt == 0) { fx.mn = r.minX100; fx.mx = r.maxX100; }
          if (r.minX100 < fx.mn) fx.mn = r.minX100;
          if (r.maxX100 > fx.mx) fx.mx = r.maxX100;
          fx.sum += r.avgX100;
          fx.cnt++;
        }
      }
    }
    f.close();
  }

  size_t fixedAgg = 0;
  std::vector<bool> done(fixes.size(), false);
  for (size_t a = 0; a < fixes.size(); a++) {
    if (done[a]) continue;
    const String path = makeFilePath(fixes[a].tier, fixes[a].start);
    // Alle Korrekturen derselben Datei gemeinsam erledigen
    std::vector<size_t> group;
    for (size_t b = a; b < fixes.size(); b++) {
      if (!done[b] && fixes[b].tier == fixes[a].tier && makeFilePath(fixes[b].tier, fixes[b].start) == path) {
        group.push_back(b);
        done[b] = true;
      }
    }
    File f = SD_MMC.open(path.c_str(), FILE_READ);
    if (!f) continue;
    std::vector<std::pair<uint32_t, size_t>> hits;  // Record-Nr. -> Korrektur
    uint32_t rec = 0;
    while (f.available() >= (int)sizeof(TsRecord)) {
      size_t n = f.read((uint8_t*)chunk.data(), chunk.size() * sizeof(TsRecord)) / sizeof(TsRecord);
      if (n == 0) break;
      for (size_t i = 0; i < n; i++, rec++) {
        for (size_t g : group) {
          if (chunk[i].slot == fixes[g].slot && chunk[i].ts == fixes[g].start) hits.push_back({ rec, g });
        }
      }
    }
    f.close();
    if (hits.empty()) continue;
    f = SD_MMC.open(path.c_str(), "r+");
    if (!f) continue;
    for (const auto& h : hits) {
      const AggFix& fx = fixes[h.second];
      TsRecord out = { fx.start, fx.slot, 0, 0, 0 };
      if (fx.cnt > 0) {
        out.avgX100 = (int16_t)lround(fx.sum / (double)fx.cnt);
        out.minX100 = fx.mn;
        out.maxX100 = fx.mx;
      } else {
        out.slot = DELETED_SLOT;  // keine gültigen Rohwerte mehr in diesem Zeitraum
      }
      if (f.seek((size_t)h.first * sizeof(TsRecord))) {
        f.write((const uint8_t*)&out, sizeof(out));
        fixedAgg++;
      }
    }
    f.close();
  }

  _spikeCheckedUntil = nowUnix;
  saveSettings();
  xSemaphoreGive(_ioMutex);

  Serial.printf("[SD] Ausreißer-Prüfung: %u Rohwerte geprüft, %u gelöscht, %u Mittelwerte korrigiert (%lu ms)\n",
                (unsigned)scanned, (unsigned)deleted.size(), (unsigned)fixedAgg,
                (unsigned long)(millis() - startMs));
}
