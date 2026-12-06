// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert

#include <Arduino.h>
#include <LittleFS.h>
#include "config.h"
#include "alarm_output.h"
#include "switch_inputs.h"
#include "network_manager.h"
#include "sensor_manager.h"
#include "time_series_store.h"
#include "web_api.h"

// Eigener Hintergrund-Task für die 1-Wire-Messung (~750 ms Konversionszeit),
// damit der Webserver auf Core 1 jederzeit ohne Verzögerung in <15 ms antwortet.
static void sensorWorkerTask(void* param) {
  (void)param;
  uint32_t lastPrintMs = 0;

  for (;;) {
    uint32_t cycleStart = millis();
    sensorManager.pollSensors();

    static std::vector<AlarmSample> alarmSamples;
    sensorManager.getAlarmSnapshot(alarmSamples);
    alarmOutput.update(alarmSamples, lanManager.getUnixTime());
    switchInputs.flush(lanManager.getUnixTime(), timeSeriesStore.isSdMounted());

    uint32_t nowUnix = lanManager.getUnixTime();
    timeSeriesStore.tick(nowUnix);

    // Alle 10 Sekunden kompakte Statuszeile auf Serial ausgeben
    if (millis() - lastPrintMs >= 10000UL) {
      lastPrintMs = millis();
      sensorManager.lock();
      size_t total = sensorManager.getSensorCount();
      Serial.printf("[Status] IP: %s | SD: %s | Sensoren: %u",
                    lanManager.getIpString().c_str(),
                    timeSeriesStore.isSdMounted() ? "OK" : "keine",
                    (unsigned)total);
      for (uint16_t i = 0; i < MAX_SENSORS; i++) {
        const SensorInfo* s = sensorManager.getSensorBySlot(i);
        if (s && s->online && !isnan(s->currentTempC)) {
          Serial.printf(" | %s: %.2f°C", s->name.c_str(), s->currentTempC);
        }
      }
      Serial.printf(" | Bus: %u gefunden, %u CRC-Fehler, %u ausserhalb, %u verworfen",
                    (unsigned)sensorManager._busFound, (unsigned)sensorManager._busCrcErrors,
                    (unsigned)sensorManager._busOutOfRange, (unsigned)sensorManager._busRejected);
      sensorManager._busRejected = 0;
      Serial.println();
      sensorManager.unlock();
    }

    uint32_t elapsed = millis() - cycleStart;
    uint32_t waitMs = (elapsed < LIVE_POLL_INTERVAL_MS) ? (LIVE_POLL_INTERVAL_MS - elapsed) : 100;
    vTaskDelay(pdMS_TO_TICKS(waitMs));
  }
}

void setup() {
  Serial.begin(SERIAL_BAUD_RATE);
  delay(500);

  Serial.println("\n============================================================");
  Serial.println(" TempÜbersicht – Olimex ESP32-POE-ISO Datenlogger & Web-App");
  Serial.println("============================================================");

  alarmOutput.begin();  // Ausgänge sofort definiert auf LOW setzen
  switchInputs.begin();

  if (!LittleFS.begin(true)) {
    Serial.println("[LFS] FEHLER beim Mounten von LittleFS!");
  } else {
    Serial.printf("[LFS] LittleFS bereit (%u KB belegt / %u KB gesamt)\n",
                  (unsigned)(LittleFS.usedBytes() / 1024),
                  (unsigned)(LittleFS.totalBytes() / 1024));
  }

  bool sdOk = timeSeriesStore.begin();
  sensorManager.begin(sdOk);
  alarmOutput.loadLog();
  switchInputs.loadConfig();
  lanManager.begin();
  webApi.begin();

  // Hintergrund-Task für Sensor-Polling & SD-Pufferung starten
  xTaskCreatePinnedToCore(
    sensorWorkerTask,
    "sensor_worker",
    8192,
    nullptr,
    1,
    nullptr,
    0
  );
}

void loop() {
  lanManager.loop();
  webApi.loop();
  delay(2);
}
