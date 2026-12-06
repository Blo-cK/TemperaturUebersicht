// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert

#pragma once
#include <Arduino.h>
#include <ArduinoJson.h>
#include <Print.h>
#include <functional>
#include "config.h"

struct __attribute__((packed)) TsRecord {
  uint32_t ts;      // Unix-Sekunden (UTC)
  uint16_t slot;    // Sensor-Slot (0..MAX_SENSORS-1)
  int16_t avgX100;  // Mittelwert * 100 (0,01 °C Auflösung)
  int16_t minX100;  // Minimum * 100
  int16_t maxX100;  // Maximum * 100
};
static_assert(sizeof(TsRecord) == 12, "TsRecord muss exakt 12 Byte groß sein");

enum class TsTier : uint8_t {
  RAW = 0,
  MIN1 = 1,
  HOUR1 = 2,
  DAY1 = 3,
  AUTO = 255
};

struct StorageSettings {
  uint32_t saveIntervalSec = DEFAULT_SAVE_INTERVAL_SEC;       // Default: 10 s
  uint32_t flushIntervalSec = DEFAULT_SD_FLUSH_INTERVAL_SEC;  // Default: 300 s (5 Min) für SD-Schonung
  uint32_t rawRetentionDays = DEFAULT_RAW_RETENTION_DAYS;     // Default: 7 Tage
  uint32_t min1RetentionDays = DEFAULT_MIN1_RETENTION_DAYS;   // Default: 90 Tage
  // Stunden- und Tageswerte werden immer unbegrenzt aufbewahrt
};

class TimeSeriesStore {
public:
  bool begin();
  bool remountSd();
  bool isSdMounted() const { return _sdMounted; }

  // Periodischer Aufruf aus dem Mess-Task (prüft Speicherintervall, aggregiert im RAM & flusht schonend)
  void tick(uint32_t nowUnix);

  // Erzwingt sofortiges Schreiben aller ungesicherten RAM-Puffer auf die SD-Karte
  bool flushToSd();

  // Löscht veraltete Dateien gemäß eingestellten Aufbewahrungsschwellwerten
  void pruneOldFiles(uint32_t nowUnix);

  const StorageSettings& getSettings() const { return _settings; }
  bool updateSettings(const StorageSettings& newSettings);

  // Status + Speicherreichweiten-Schätzung als JSON
  void serializeStorageStatus(JsonObject out, size_t activeSensorCount) const;

  // Wählt automatisch die sinnvollste Datenstufe für einen Zeitraum
  TsTier chooseBestTier(uint32_t fromTs, uint32_t toTs, uint32_t nowUnix) const;
  static const char* tierName(TsTier tier);

  // Streamt alle passenden Records (SD + ungeschriebener RAM-Puffer!) chronologisch an Callback
  void streamRecords(TsTier tier,
                     uint32_t fromTs,
                     uint32_t toTs,
                     const bool* slotFilter, // nullptr = alle Slots
                     std::function<void(const TsRecord&)> onRecord) const;

private:
  struct BucketAcc {
    uint32_t bucketIndex = 0;
    double sum = 0.0;
    uint32_t count = 0;
    float minVal = 0.0f;
    float maxVal = 0.0f;
    bool active = false;
  };

  // Nach einem Neustart: fehlende Minuten-/Stunden-/Tageswerte aus den Rohdaten der SD-Karte
  // nachtragen und die laufenden Mittelwert-Akkumulatoren wiederherstellen
  void rebuildAggregatesFromRaw(uint32_t nowUnix);
  bool _aggregatesRebuilt = false;

  // Nach einem Neustart: unplausible Ausreißer (z. B. 85 °C Power-On-Wert, Störungen beim
  // Anstecken von Sensoren) in den Rohdaten löschen und betroffene Mittelwerte neu berechnen
  void repairStoredSpikes(uint32_t nowUnix);
  uint32_t _spikeCheckedUntil = 0;  // bis hierhin wurden die Rohdaten bereits geprüft

  void loadSettings();
  bool saveSettings() const;
  void ensureDirectories();

  void pushRawRecord(const TsRecord& r);
  void pushMin1Record(const TsRecord& r);
  void pushHour1Record(const TsRecord& r);
  void pushDay1Record(const TsRecord& r);

  void feedAggregator(BucketAcc& acc, uint32_t bucketIdx, uint32_t bucketStartTs,
                      uint16_t slot, float tempC, TsTier targetTier);

  bool flushBufferToFiles(TsRecord* buf, size_t& count, TsTier tier);
  static String makeFilePath(TsTier tier, uint32_t ts);
  static int16_t clampTempX100(float c);

  bool _sdMounted = false;
  StorageSettings _settings;

  uint32_t _lastSampleUnix = 0;
  uint32_t _lastFlushMs = 0;
  uint32_t _lastPruneMs = 0;
  uint32_t _totalFlushes = 0;
  uint64_t _totalBytesWritten = 0;

  // Wenn SD nicht gesteckt ist, arbeitet _rawRing als Live-RAM-Historie
  static constexpr size_t MIN1_BUF_CAP = 128;
  static constexpr size_t HOUR1_BUF_CAP = 64;
  static constexpr size_t DAY1_BUF_CAP = 32;

  // Geschriebene / noch nicht auf SD geflushte Records
  TsRecord _rawBuf[RAW_RAM_BUFFER_CAPACITY];
  size_t _rawCount = 0;

  // Zusätzlicher RAM-Ringpuffer für die letzten ~512 Rohpunkte (für pfeilschnelle Live-Charts auch ohne SD!)
  TsRecord _liveRing[RAW_RAM_BUFFER_CAPACITY];
  size_t _liveHead = 0;
  size_t _liveCount = 0;

  TsRecord _min1Buf[MIN1_BUF_CAP];
  size_t _min1Count = 0;

  TsRecord _hour1Buf[HOUR1_BUF_CAP];
  size_t _hour1Count = 0;

  TsRecord _day1Buf[DAY1_BUF_CAP];
  size_t _day1Count = 0;

  BucketAcc _acc1m[MAX_SENSORS];
  BucketAcc _acc1h[MAX_SENSORS];
  BucketAcc _acc1d[MAX_SENSORS];

  mutable SemaphoreHandle_t _ioMutex = nullptr;

  // SD-Belegung zwischenspeichern: usedBytes() kann auf großen FAT32-Karten langsam sein
  mutable uint64_t _cachedTotalBytes = 0;
  mutable uint64_t _cachedUsedBytes = 0;
  mutable uint32_t _cachedSpaceMs = 0;
  mutable bool _spaceCacheValid = false;
};

extern TimeSeriesStore timeSeriesStore;
