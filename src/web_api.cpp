// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert

#include "web_api.h"
#include "config.h"
#include "network_manager.h"
#include "sensor_manager.h"
#include "alarm_output.h"
#include "switch_inputs.h"
#include "time_series_store.h"

#include <ArduinoJson.h>
#include <LittleFS.h>
#include <Update.h>
#include "web_assets.h"

#ifndef FW_VERSION
#define FW_VERSION "dev"
#endif
#include <math.h>
#include <time.h>
#include <vector>

WebApi webApi;

static void parseSlotFilterArg(const String& arg, bool outFilter[MAX_SENSORS], bool& hasFilter) {
  hasFilter = false;
  if (arg.isEmpty()) return;
  for (size_t i = 0; i < MAX_SENSORS; i++) outFilter[i] = false;
  hasFilter = true;

  int start = 0;
  while (start < (int)arg.length()) {
    int comma = arg.indexOf(',', start);
    String token = (comma < 0) ? arg.substring(start) : arg.substring(start, comma);
    token.trim();
    if (!token.isEmpty()) {
      int slot = token.toInt();
      if (slot >= 0 && slot < (int)MAX_SENSORS) {
        outFilter[slot] = true;
      }
    }
    if (comma < 0) break;
    start = comma + 1;
  }
}

static TsTier parseTierArg(const String& t, uint32_t fromTs, uint32_t toTs, uint32_t nowUnix) {
  if (t == "raw") return TsTier::RAW;
  if (t == "1m") return TsTier::MIN1;
  if (t == "1h") return TsTier::HOUR1;
  if (t == "1d") return TsTier::DAY1;
  return timeSeriesStore.chooseBestTier(fromTs, toTs, nowUnix);
}

// Escaped einen String für die Ausgabe innerhalb eines JSON-Strings
static String jsonEscape(const String& in) {
  String out;
  out.reserve(in.length() + 8);
  for (unsigned i = 0; i < in.length(); i++) {
    char c = in[i];
    if (c == '"') out += "\\\"";
    else if (c == '\\') out += "\\\\";
    else if ((uint8_t)c < 0x20) {
      char esc[8];
      snprintf(esc, sizeof(esc), "\\u%04x", (unsigned)(uint8_t)c);
      out += esc;
    } else out += c;
  }
  return out;
}

// Escaped einen String für ein CSV-Feld in Anführungszeichen ("" statt ")
static String csvEscape(const String& in) {
  String out = in;
  out.replace("\"", "\"\"");
  out.replace("\r", " ");
  out.replace("\n", " ");
  return out;
}

static void formatIsoLocal(uint32_t ts, char* buf, size_t len) {
  time_t raw = (time_t)ts;
  struct tm tmLocal;
  localtime_r(&raw, &tmLocal);
  strftime(buf, len, "%Y-%m-%d %H:%M:%S", &tmLocal);
}

void WebApi::begin() {
  setupRoutes();
  _server.begin();
  Serial.println("[HTTP] Webserver gestartet auf Port 80");
}

void WebApi::loop() {
  _server.handleClient();
  if (_restartAtMs != 0 && (int32_t)(millis() - _restartAtMs) >= 0) {
    Serial.println("[SYS] Neustart auf Anforderung über Web-Oberfläche");
    Serial.flush();
    ESP.restart();
  }
}

// Web-Oberfläche ist gzip-komprimiert in die Firmware eingebettet (tools/embed_web.py)
bool WebApi::serveStaticFile(const String& reqPath) {
  String path = reqPath;
  if (path == "/" || path.isEmpty()) path = "/index.html";

  for (size_t i = 0; i < WEB_ASSET_COUNT; i++) {
    const WebAsset& a = WEB_ASSETS[i];
    if (path == a.path) {
      _server.sendHeader("Cache-Control", "no-cache");
      _server.sendHeader("Content-Encoding", "gzip");
      _server.send_P(200, a.contentType, (const char*)a.data, a.size);
      return true;
    }
  }
  return false;
}

void WebApi::setupRoutes() {
  _server.on("/api/state", HTTP_GET, [this]() { handleState(); });
  _server.on("/api/series", HTTP_GET, [this]() { handleSeries(); });
  _server.on("/api/stats", HTTP_GET, [this]() { handleStats(); });
  _server.on("/api/export", HTTP_GET, [this]() { handleExport(); });

  _server.on("/api/sensor", HTTP_POST, [this]() { handlePostSensor(); });
  _server.on("/api/group", HTTP_POST, [this]() { handlePostGroup(); });
  _server.on("/api/pair", HTTP_POST, [this]() { handlePostPair(); });
  _server.on("/api/storage", HTTP_POST, [this]() { handlePostStorage(); });
  _server.on("/api/network", HTTP_POST, [this]() { handlePostNetwork(); });
  _server.on("/api/system", HTTP_POST, [this]() { handlePostSystem(); });
  _server.on("/api/alarm", HTTP_POST, [this]() { handlePostAlarm(); });
  _server.on("/api/switch", HTTP_POST, [this]() {
    JsonDocument doc;
    if (deserializeJson(doc, _server.arg("plain"))) {
      _server.send(400, "application/json", "{\"ok\":false}");
      return;
    }
    int id = doc["id"] | -1;
    bool ok = id >= 0 && switchInputs.setConfig((size_t)id, doc["name"] | String(""), doc["color"] | String(""));
    _server.send(ok ? 200 : 400, "application/json",
                 ok ? "{\"ok\":true}" : "{\"ok\":false,\"error\":\"Name/Farbe ungültig oder unbekannter Schalter\"}");
  });
  _server.on("/api/switches", HTTP_GET, [this]() {
    uint32_t nowUnix = lanManager.getUnixTime();
    uint32_t toTs = _server.hasArg("to") ? (uint32_t)_server.arg("to").toInt() : nowUnix;
    uint32_t fromTs = _server.hasArg("from") ? (uint32_t)_server.arg("from").toInt()
                                             : (toTs > 3600UL ? toTs - 3600UL : 0);
    JsonDocument doc;
    doc["from"] = fromTs;
    doc["to"] = toTs;
    doc["now"] = nowUnix;
    switchInputs.historyToJson(fromTs, toTs, timeSeriesStore.isSdMounted(), doc.as<JsonObject>());
    String out;
    serializeJson(doc, out);
    _server.sendHeader("Cache-Control", "no-store");
    _server.send(200, "application/json; charset=utf-8", out);
  });
  _server.on("/api/alarms", HTTP_GET, [this]() {
    JsonDocument doc;
    alarmOutput.toJson(doc["summary"].to<JsonObject>());
    alarmOutput.eventsToJson(doc["events"].to<JsonArray>());
    doc["now"] = lanManager.getUnixTime();
    String out;
    serializeJson(doc, out);
    _server.sendHeader("Cache-Control", "no-store");
    _server.send(200, "application/json; charset=utf-8", out);
  });
  _server.on("/api/update", HTTP_POST,
             [this]() { handleUpdateDone(); },
             [this]() { handleUpdateUpload(); });

  _server.onNotFound([this]() {
    if (!serveStaticFile(_server.uri())) {
      // SPA-Fallback für Unterseiten-Links
      if (! _server.uri().startsWith("/api/") && serveStaticFile("/index.html")) {
        return;
      }
      _server.send(404, "application/json", "{\"error\":\"Not found\"}");
    }
  });
}

void WebApi::handleState() {
  // Automatischer Browser-Zeit-Fallback, falls ESP im isolierten Offline-LAN ohne NTP startet
  if (_server.hasArg("browserTs")) {
    uint32_t bTs = (uint32_t)_server.arg("browserTs").toInt();
    lanManager.setBrowserTime(bTs, false);
  }

  JsonDocument doc;
  JsonObject root = doc.to<JsonObject>();

  sensorManager.serializeSensorsAndGroups(root);
  lanManager.toJson(root["network"].to<JsonObject>());
  alarmOutput.toJson(root["alarm"].to<JsonObject>());
  switchInputs.toJson(root["inputs"].to<JsonArray>());
  timeSeriesStore.serializeStorageStatus(
    root["storage"].to<JsonObject>(),
    sensorManager.getSensorCount()
  );
  root["uptimeSec"] = millis() / 1000UL;
  root["firmware"] = FW_VERSION;

  String out;
  serializeJson(doc, out);
  _server.sendHeader("Cache-Control", "no-store");
  _server.send(200, "application/json; charset=utf-8", out);
}

void WebApi::handleSeries() {
  uint32_t nowUnix = lanManager.getUnixTime();
  uint32_t toTs = _server.hasArg("to") ? (uint32_t)_server.arg("to").toInt() : nowUnix;
  if (toTs == 0) toTs = nowUnix;
  uint32_t fromTs = _server.hasArg("from") ? (uint32_t)_server.arg("from").toInt()
                                           : (toTs > 3600UL ? toTs - 3600UL : 0);
  uint32_t maxPts = _server.hasArg("maxPts") ? (uint32_t)_server.arg("maxPts").toInt() : 360;
  if (maxPts < 30) maxPts = 30;
  if (maxPts > 1200) maxPts = 1200;

  bool slotFilter[MAX_SENSORS];
  bool hasFilter = false;
  parseSlotFilterArg(_server.arg("slots"), slotFilter, hasFilter);

  String tierStr = _server.arg("tier");
  TsTier chosenTier = parseTierArg(tierStr, fromTs, toTs, nowUnix);

  // Intelligenter Fallback für frisch gestartete Systeme:
  // Wenn auf einer groben Stufe (z.B. 1h/1d) noch fast keine abgeschlossenen Punkte existieren,
  // automatisch auf feinere Stufe (1m -> raw) heruntergehen, damit jeder Zeitraum-Button sofort Kurven zeigt!
  if (tierStr.isEmpty() || tierStr == "auto") {
    while (chosenTier != TsTier::RAW) {
      size_t probeCount = 0;
      timeSeriesStore.streamRecords(
        chosenTier, fromTs, toTs, hasFilter ? slotFilter : nullptr,
        [&](const TsRecord&) { probeCount++; }
      );
      if (probeCount >= 4) break;
      if (chosenTier == TsTier::DAY1) chosenTier = TsTier::HOUR1;
      else if (chosenTier == TsTier::HOUR1) chosenTier = TsTier::MIN1;
      else chosenTier = TsTier::RAW;
    }
  }

  uint32_t spanSec = (toTs > fromTs) ? (toTs - fromTs) : 1;
  uint32_t bucketSec = spanSec / maxPts;
  if (bucketSec < 1) bucketSec = 1;

  // Streaming-Antwort vorbereiten, um großen JSON-Baum im RAM zu vermeiden
  _server.setContentLength(CONTENT_LENGTH_UNKNOWN);
  _server.sendHeader("Cache-Control", "no-store");
  _server.send(200, "application/json; charset=utf-8", "");

  char hdr[196];
  snprintf(hdr, sizeof(hdr),
           "{\"from\":%lu,\"to\":%lu,\"tier\":\"%s\",\"bucketSec\":%lu,\"series\":{",
           (unsigned long)fromTs, (unsigned long)toTs,
           TimeSeriesStore::tierName(chosenTier), (unsigned long)bucketSec);
  _server.sendContent(hdr);

  // Wir sammeln pro aktivem Sensor kompakt im Streaming-Durchlauf?
  // Da Dateien alle Sensoren gemischt in Zeitreihenfolge enthalten, halten wir einen kleinen
  // Bucket-Zustand pro Sensor und puffern die Punkte in einer kompakten Chunks-Schleife pro Sensor,
  // ODER wir streamen ein flaches Array [slot, ts, avgX100, minX100, maxX100]!
  // Ein flaches Array pro Zeitbucket ist mit EINEM einzigen SD-Durchlauf 10x schneller und braucht <2 KB RAM!
  _server.sendContent("\"flat\":true},\"points\":[");

  struct SlotBucket {
    bool active = false;
    uint32_t bIdx = 0;
    uint32_t lastTs = 0;
    int64_t sumAvg = 0;
    uint32_t cnt = 0;
    int16_t minV = 32767;
    int16_t maxV = -32767;
  };
  std::vector<SlotBucket> buckets(MAX_SENSORS);

  String outBuf;
  outBuf.reserve(1536);
  bool firstPoint = true;

  auto flushOneBucket = [&](uint16_t slot, SlotBucket& b) {
    if (!b.active || b.cnt == 0) return;
    int16_t avgV = (int16_t)(b.sumAvg / (int64_t)b.cnt);
    char item[64];
    snprintf(item, sizeof(item), "%s[%u,%lu,%.2f,%.2f,%.2f]",
             firstPoint ? "" : ",",
             (unsigned)slot,
             (unsigned long)b.lastTs,
             avgV / 100.0f,
             b.minV / 100.0f,
             b.maxV / 100.0f);
    firstPoint = false;
    outBuf += item;
    if (outBuf.length() >= 1200) {
      _server.sendContent(outBuf);
      outBuf = "";
    }
    b = SlotBucket();
  };

  timeSeriesStore.streamRecords(
    chosenTier, fromTs, toTs, hasFilter ? slotFilter : nullptr,
    [&](const TsRecord& r) {
      uint32_t bIdx = (r.ts - fromTs) / bucketSec;
      SlotBucket& b = buckets[r.slot];
      if (b.active && b.bIdx != bIdx) {
        flushOneBucket(r.slot, b);
      }
      if (!b.active) {
        b.active = true;
        b.bIdx = bIdx;
        b.lastTs = r.ts;
        b.sumAvg = r.avgX100;
        b.cnt = 1;
        b.minV = r.minX100;
        b.maxV = r.maxX100;
      } else {
        b.lastTs = r.ts;
        b.sumAvg += r.avgX100;
        b.cnt++;
        if (r.minX100 < b.minV) b.minV = r.minX100;
        if (r.maxX100 > b.maxV) b.maxV = r.maxX100;
      }
    }
  );

  for (uint16_t s = 0; s < MAX_SENSORS; s++) {
    flushOneBucket(s, buckets[s]);
  }
  outBuf += "]}";
  _server.sendContent(outBuf);
  _server.sendContent("");
}

void WebApi::handleStats() {
  uint32_t nowUnix = lanManager.getUnixTime();
  uint32_t toTs = _server.hasArg("to") ? (uint32_t)_server.arg("to").toInt() : nowUnix;
  if (toTs == 0) toTs = nowUnix;
  uint32_t fromTs = _server.hasArg("from") ? (uint32_t)_server.arg("from").toInt()
                                           : (toTs > 86400UL ? toTs - 86400UL : 0);

  TsTier chosenTier = parseTierArg(_server.arg("tier"), fromTs, toTs, nowUnix);
  if (!_server.hasArg("tier") || _server.arg("tier") == "auto") {
    while (chosenTier != TsTier::RAW) {
      size_t probe = 0;
      timeSeriesStore.streamRecords(chosenTier, fromTs, toTs, nullptr,
                                    [&](const TsRecord&) { probe++; });
      if (probe >= 2) break;
      if (chosenTier == TsTier::DAY1) chosenTier = TsTier::HOUR1;
      else if (chosenTier == TsTier::HOUR1) chosenTier = TsTier::MIN1;
      else chosenTier = TsTier::RAW;
    }
  }

  struct StatAcc {
    uint32_t count = 0;
    double sum = 0.0;
    int16_t minX100 = 32767;
    uint32_t minTs = 0;
    int16_t maxX100 = -32767;
    uint32_t maxTs = 0;
    int16_t firstX100 = 0;
    uint32_t firstTs = 0;
    int16_t lastX100 = 0;
    uint32_t lastTs = 0;
  };
  std::vector<StatAcc> stats(MAX_SENSORS);

  timeSeriesStore.streamRecords(
    chosenTier, fromTs, toTs, nullptr,
    [&](const TsRecord& r) {
      StatAcc& st = stats[r.slot];
      if (st.count == 0) {
        st.firstX100 = r.avgX100;
        st.firstTs = r.ts;
      }
      st.count++;
      st.sum += (double)r.avgX100 / 100.0;
      if (r.minX100 < st.minX100) {
        st.minX100 = r.minX100;
        st.minTs = r.ts;
      }
      if (r.maxX100 > st.maxX100) {
        st.maxX100 = r.maxX100;
        st.maxTs = r.ts;
      }
      st.lastX100 = r.avgX100;
      st.lastTs = r.ts;
    }
  );

  JsonDocument doc;
  doc["from"] = fromTs;
  doc["to"] = toTs;
  doc["tier"] = TimeSeriesStore::tierName(chosenTier);
  JsonArray arr = doc["sensorStats"].to<JsonArray>();

  for (uint16_t s = 0; s < MAX_SENSORS; s++) {
    const StatAcc& st = stats[s];
    if (st.count == 0) continue;
    JsonObject o = arr.add<JsonObject>();
    o["slot"] = s;
    o["count"] = st.count;
    double avg = st.sum / (double)st.count;
    double minC = st.minX100 / 100.0;
    double maxC = st.maxX100 / 100.0;
    double deltaTotal = (st.lastX100 - st.firstX100) / 100.0;
    double dtHours = (st.lastTs > st.firstTs) ? ((st.lastTs - st.firstTs) / 3600.0) : 0.0;
    double ratePerHour = (dtHours >= 0.05) ? (deltaTotal / dtHours) : 0.0;

    o["avgC"] = serialized(String(avg, 2));
    o["minC"] = serialized(String(minC, 2));
    o["minTs"] = st.minTs;
    o["maxC"] = serialized(String(maxC, 2));
    o["maxTs"] = st.maxTs;
    o["spreadC"] = serialized(String(maxC - minC, 2));
    o["deltaTotalC"] = serialized(String(deltaTotal, 2));
    o["trendPerHourC"] = serialized(String(ratePerHour, 2));
  }

  String out;
  serializeJson(doc, out);
  _server.sendHeader("Cache-Control", "no-store");
  _server.send(200, "application/json; charset=utf-8", out);
}

void WebApi::handleExport() {
  String fmt = _server.arg("format");
  if (fmt.isEmpty()) fmt = "csv_de";

  uint32_t nowUnix = lanManager.getUnixTime();
  uint32_t toTs = _server.hasArg("to") ? (uint32_t)_server.arg("to").toInt() : nowUnix;
  if (toTs == 0) toTs = nowUnix;
  uint32_t fromTs = _server.hasArg("from") ? (uint32_t)_server.arg("from").toInt() : 0;

  bool slotFilter[MAX_SENSORS];
  bool hasFilter = false;
  parseSlotFilterArg(_server.arg("slots"), slotFilter, hasFilter);

  TsTier chosenTier = parseTierArg(_server.arg("tier"), fromTs, toTs, nowUnix);

  // Sensor-Namen vorab puffern (passend escaped für das gewählte Format)
  const bool jsonFormat = (fmt == "json");
  String slotNames[MAX_SENSORS];
  String slotHex[MAX_SENSORS];
  sensorManager.lock();
  for (uint16_t i = 0; i < MAX_SENSORS; i++) {
    const SensorInfo* info = sensorManager.getSensorBySlot(i);
    if (info) {
      slotNames[i] = jsonFormat ? jsonEscape(info->name) : csvEscape(info->name);
      slotHex[i] = info->addressHex;
    }
  }
  sensorManager.unlock();

  _server.setContentLength(CONTENT_LENGTH_UNKNOWN);

  if (fmt == "json") {
    _server.sendHeader("Content-Disposition", "attachment; filename=\"temp_export.json\"");
    _server.send(200, "application/json; charset=utf-8", "");

    String buf;
    buf.reserve(1536);
    buf = "{\"tier\":\"";
    buf += TimeSeriesStore::tierName(chosenTier);
    buf += "\",\"from\":";
    buf += String(fromTs);
    buf += ",\"to\":";
    buf += String(toTs);
    buf += ",\"records\":[";

    bool first = true;
    timeSeriesStore.streamRecords(
      chosenTier, fromTs, toTs, hasFilter ? slotFilter : nullptr,
      [&](const TsRecord& r) {
        char dt[24];
        formatIsoLocal(r.ts, dt, sizeof(dt));
        char row[512];
        snprintf(row, sizeof(row),
                 "%s{\"ts\":%lu,\"datetime\":\"%s\",\"slot\":%u,\"id\":\"%s\",\"name\":\"%s\",\"avg\":%.2f,\"min\":%.2f,\"max\":%.2f}",
                 first ? "" : ",",
                 (unsigned long)r.ts, dt, (unsigned)r.slot,
                 slotHex[r.slot].c_str(), slotNames[r.slot].c_str(),
                 r.avgX100 / 100.0f, r.minX100 / 100.0f, r.maxX100 / 100.0f);
        first = false;
        buf += row;
        if (buf.length() >= 1200) {
          _server.sendContent(buf);
          buf = "";
        }
      }
    );
    buf += "]}";
    _server.sendContent(buf);
    _server.sendContent("");
    return;
  }

  // CSV Standard (",", ".") oder CSV Excel Deutsch (";", "," + UTF-8 BOM)
  bool germanExcel = (fmt == "csv_de");
  _server.sendHeader("Content-Disposition",
                     germanExcel ? "attachment; filename=\"temp_export_excel_de.csv\""
                                 : "attachment; filename=\"temp_export.csv\"");
  _server.send(200, "text/csv; charset=utf-8", "");

  String buf;
  buf.reserve(1536);
  if (germanExcel) {
    buf += "\xEF\xBB\xBF"; // UTF-8 BOM für Excel
    buf += "Zeitstempel_Unix;Datum_Uhrzeit;Sensor_Slot;Sensor_ID;Sensor_Name;Mittelwert_C;Minimum_C;Maximum_C\r\n";
  } else {
    buf += "timestamp_unix,datetime_local,sensor_slot,sensor_id,sensor_name,avg_c,min_c,max_c\r\n";
  }

  timeSeriesStore.streamRecords(
    chosenTier, fromTs, toTs, hasFilter ? slotFilter : nullptr,
    [&](const TsRecord& r) {
      char dt[24];
      formatIsoLocal(r.ts, dt, sizeof(dt));
      char avgS[16], minS[16], maxS[16];
      snprintf(avgS, sizeof(avgS), "%.2f", r.avgX100 / 100.0f);
      snprintf(minS, sizeof(minS), "%.2f", r.minX100 / 100.0f);
      snprintf(maxS, sizeof(maxS), "%.2f", r.maxX100 / 100.0f);

      if (germanExcel) {
        for (char* p = avgS; *p; ++p) if (*p == '.') *p = ',';
        for (char* p = minS; *p; ++p) if (*p == '.') *p = ',';
        for (char* p = maxS; *p; ++p) if (*p == '.') *p = ',';
        // Dezimalwerte in Anführungszeichen: sonst zerlegt ein Import, bei dem zusätzlich
        // das Komma als Trennzeichen aktiv ist (z. B. LibreOffice-Dialog), "21,81" in zwei Spalten.
        // Excel und LibreOffice lesen die Werte trotzdem als Zahlen ein.
        char line[512];
        snprintf(line, sizeof(line), "%lu;%s;%u;%s;\"%s\";\"%s\";\"%s\";\"%s\"\r\n",
                 (unsigned long)r.ts, dt, (unsigned)r.slot,
                 slotHex[r.slot].c_str(), slotNames[r.slot].c_str(),
                 avgS, minS, maxS);
        buf += line;
      } else {
        char line[512];
        snprintf(line, sizeof(line), "%lu,%s,%u,%s,\"%s\",%s,%s,%s\r\n",
                 (unsigned long)r.ts, dt, (unsigned)r.slot,
                 slotHex[r.slot].c_str(), slotNames[r.slot].c_str(),
                 avgS, minS, maxS);
        buf += line;
      }

      if (buf.length() >= 1200) {
        _server.sendContent(buf);
        buf = "";
      }
    }
  );

  if (!buf.isEmpty()) _server.sendContent(buf);
  _server.sendContent("");
}

void WebApi::handlePostSensor() {
  JsonDocument doc;
  if (deserializeJson(doc, _server.arg("plain"))) {
    _server.send(400, "application/json", "{\"ok\":false,\"error\":\"Ungültiges JSON\"}");
    return;
  }

  String action = doc["action"] | "save";
  uint16_t slot = doc["slot"] | 65535;

  if (action == "reorder") {
    uint16_t slots[MAX_SENSORS];
    size_t n = 0;
    for (JsonVariant v : doc["order"].as<JsonArray>()) {
      if (n >= MAX_SENSORS) break;
      slots[n++] = v.as<uint16_t>();
    }
    bool ok = sensorManager.reorderSensors(slots, n);
    _server.send(200, "application/json", ok ? "{\"ok\":true}" : "{\"ok\":true,\"note\":\"Nicht gespeichert\"}");
    return;
  }

  if (action == "delete") {
    bool ok = sensorManager.deleteOfflineSensor(slot);
    _server.send(ok ? 200 : 400, "application/json",
                 ok ? "{\"ok\":true}" : "{\"ok\":false,\"error\":\"Nur inaktive Sensoren löschbar\"}");
    return;
  }

  String name = doc["name"] | "";
  String color = doc["color"] | "";
  float offsetC = doc["offsetC"] | 0.0f;
  bool hasMinWarn = doc["hasMinWarn"] | false;
  float minWarnC = doc["minWarnC"] | 5.0f;
  bool hasMaxWarn = doc["hasMaxWarn"] | false;
  float maxWarnC = doc["maxWarnC"] | 70.0f;
  bool hidden = doc["hidden"] | false;

  uint16_t gids[MAX_GROUPS_PER_SENSOR];
  uint8_t gCount = 0;
  JsonArray arr = doc["groupIds"].as<JsonArray>();
  for (JsonVariant v : arr) {
    if (gCount >= MAX_GROUPS_PER_SENSOR) break;
    gids[gCount++] = v.as<uint16_t>();
  }

  bool ok = sensorManager.updateSensorMeta(
    slot, name, color, offsetC,
    hasMinWarn, minWarnC, hasMaxWarn, maxWarnC,
    hidden, gids, gCount
  );
  _server.send(ok ? 200 : 400, "application/json", ok ? "{\"ok\":true}" : "{\"ok\":false}");
}

void WebApi::handlePostGroup() {
  JsonDocument doc;
  if (deserializeJson(doc, _server.arg("plain"))) {
    _server.send(400, "application/json", "{\"ok\":false}");
    return;
  }

  String action = doc["action"] | "save";
  if (action == "delete") {
    uint16_t id = doc["id"] | 0;
    bool ok = sensorManager.deleteGroup(id);
    _server.send(ok ? 200 : 400, "application/json", ok ? "{\"ok\":true}" : "{\"ok\":false}");
    return;
  }
  if (action == "reorder") {
    uint16_t ids[MAX_GROUPS];
    size_t n = 0;
    for (JsonVariant v : doc["order"].as<JsonArray>()) {
      if (n >= MAX_GROUPS) break;
      ids[n++] = v.as<uint16_t>();
    }
    bool ok = sensorManager.reorderGroups(ids, n);
    _server.send(200, "application/json", ok ? "{\"ok\":true}" : "{\"ok\":true,\"note\":\"Nicht gespeichert\"}");
    return;
  }

  int id = doc["id"] | 0;
  String name = doc["name"] | "";
  String color = doc["color"] | "";
  int16_t sortOrder = doc["sortOrder"] | (int16_t)-1;  // fehlt: Reihenfolge beibehalten

  int savedId = sensorManager.createOrUpdateGroup(id, name, color, sortOrder);
  if (savedId > 0) {
    _server.send(200, "application/json", String("{\"ok\":true,\"id\":") + String(savedId) + "}");
  } else {
    _server.send(400, "application/json", "{\"ok\":false,\"error\":\"Max. Gruppen erreicht oder Name leer\"}");
  }
}

void WebApi::handlePostPair() {
  JsonDocument doc;
  if (deserializeJson(doc, _server.arg("plain"))) {
    _server.send(400, "application/json", "{\"ok\":false}");
    return;
  }

  String action = doc["action"] | "save";
  if (action == "delete") {
    uint16_t id = doc["id"] | 0;
    bool ok = sensorManager.deletePair(id);
    _server.send(ok ? 200 : 400, "application/json", ok ? "{\"ok\":true}" : "{\"ok\":false}");
    return;
  }

  int id = doc["id"] | 0;
  String name = doc["name"] | "";
  uint16_t slotA = doc["slotA"] | 65535;
  uint16_t slotB = doc["slotB"] | 65535;
  String color = doc["color"] | "";

  PairKind kindA = SensorManager::parsePairKind(doc["kindA"] | String("s"));
  PairKind kindB = SensorManager::parsePairKind(doc["kindB"] | String("s"));
  int savedId = sensorManager.createOrUpdatePair(id, name, kindA, slotA, kindB, slotB, color);
  if (savedId > 0) {
    _server.send(200, "application/json", String("{\"ok\":true,\"id\":") + String(savedId) + "}");
  } else {
    _server.send(400, "application/json",
                 "{\"ok\":false,\"error\":\"Name leer, zweimal dasselbe gewählt, unbekannter Sensor/Gruppe oder max. Anzahl erreicht\"}");
  }
}

void WebApi::handlePostStorage() {
  JsonDocument doc;
  if (deserializeJson(doc, _server.arg("plain"))) {
    _server.send(400, "application/json", "{\"ok\":false}");
    return;
  }

  String action = doc["action"] | "save";
  if (action == "flush") {
    bool ok = timeSeriesStore.flushToSd();
    _server.send(200, "application/json", ok ? "{\"ok\":true}" : "{\"ok\":false,\"error\":\"Keine SD-Karte aktiv\"}");
    return;
  }
  if (action == "remount") {
    bool ok = timeSeriesStore.remountSd();
    _server.send(200, "application/json", ok ? "{\"ok\":true,\"sdMounted\":true}" : "{\"ok\":false,\"sdMounted\":false}");
    return;
  }
  if (action == "prune") {
    timeSeriesStore.pruneOldFiles(lanManager.getUnixTime());
    _server.send(200, "application/json", "{\"ok\":true}");
    return;
  }

  StorageSettings s = timeSeriesStore.getSettings();
  if (!doc["saveIntervalSec"].isNull()) s.saveIntervalSec = doc["saveIntervalSec"];
  if (!doc["flushIntervalSec"].isNull()) s.flushIntervalSec = doc["flushIntervalSec"];
  if (!doc["rawRetentionDays"].isNull()) s.rawRetentionDays = doc["rawRetentionDays"];
  if (!doc["min1RetentionDays"].isNull()) s.min1RetentionDays = doc["min1RetentionDays"];

  bool ok = timeSeriesStore.updateSettings(s);
  timeSeriesStore.pruneOldFiles(lanManager.getUnixTime());
  _server.send(200, "application/json", ok ? "{\"ok\":true}" : "{\"ok\":true,\"note\":\"Nur im RAM aktiv\"}");
}

void WebApi::handlePostSystem() {
  JsonDocument doc;
  if (deserializeJson(doc, _server.arg("plain"))) {
    _server.send(400, "application/json", "{\"ok\":false}");
    return;
  }
  String action = doc["action"] | "";
  if (action == "restart") {
    // Ungesicherte Messwerte vor dem Neustart auf die SD-Karte schreiben
    bool flushed = timeSeriesStore.flushToSd();
    _server.send(200, "application/json",
                 flushed ? "{\"ok\":true,\"flushed\":true}" : "{\"ok\":true,\"flushed\":false}");
    _restartAtMs = millis() + 500;  // Antwort noch zustellen lassen
    return;
  }
  _server.send(400, "application/json", "{\"ok\":false,\"error\":\"Unbekannte Aktion\"}");
}

void WebApi::handlePostAlarm() {
  JsonDocument doc;
  if (deserializeJson(doc, _server.arg("plain"))) {
    _server.send(400, "application/json", "{\"ok\":false}");
    return;
  }
  String action = doc["action"] | "";
  if (action == "mute") {
    alarmOutput.mute();
  } else if (action == "ack") {
    size_t n = alarmOutput.acknowledge(doc["id"] | 0);
    _server.send(200, "application/json", String("{\"ok\":true,\"count\":") + n + "}");
    return;
  } else if (action == "clear") {
    size_t n = alarmOutput.clearAcknowledged();
    _server.send(200, "application/json", String("{\"ok\":true,\"count\":") + n + "}");
    return;
  } else if (action == "test") {
    alarmOutput.startTest();
  } else {
    _server.send(400, "application/json", "{\"ok\":false,\"error\":\"Unbekannte Aktion\"}");
    return;
  }
  _server.send(200, "application/json", "{\"ok\":true}");
}

// Firmware-Update über die Web-Oberfläche (Datei "...-update.bin")
void WebApi::handleUpdateUpload() {
  HTTPUpload& up = _server.upload();
  if (up.status == UPLOAD_FILE_START) {
    _updateError = "";
    _updateFirstChunk = true;
    Serial.printf("[OTA] Update gestartet: %s\n", up.filename.c_str());
    timeSeriesStore.flushToSd();  // ungesicherte Messwerte vorher sichern
    if (!Update.begin(UPDATE_SIZE_UNKNOWN, U_FLASH)) {
      _updateError = String("Update konnte nicht gestartet werden: ") + Update.errorString();
    }
  } else if (up.status == UPLOAD_FILE_WRITE) {
    if (!_updateError.isEmpty()) return;
    if (_updateFirstChunk) {
      _updateFirstChunk = false;
      // Firmware-Abbilder beginnen mit 0xE9. Die "komplett"-Datei (für die Erstinstallation)
      // beginnt mit 0xFF-Füllbytes und darf hier nicht verwendet werden.
      if (up.currentSize == 0 || up.buf[0] != 0xE9) {
        _updateError = "Das ist keine gültige Update-Datei. Bitte die Datei verwenden, "
                       "deren Name auf \"-update.bin\" endet (nicht \"-komplett.bin\").";
        Update.abort();
        return;
      }
    }
    if (Update.write(up.buf, up.currentSize) != up.currentSize) {
      _updateError = String("Schreibfehler: ") + Update.errorString();
      Update.abort();
    }
  } else if (up.status == UPLOAD_FILE_END) {
    if (!_updateError.isEmpty()) return;
    if (!Update.end(true)) {
      _updateError = String("Update unvollständig oder beschädigt: ") + Update.errorString();
    } else {
      Serial.printf("[OTA] Update erfolgreich (%u Byte)\n", (unsigned)up.totalSize);
    }
  } else if (up.status == UPLOAD_FILE_ABORTED) {
    Update.abort();
    _updateError = "Upload abgebrochen.";
  }
}

void WebApi::handleUpdateDone() {
  if (!_updateError.isEmpty() || !Update.isFinished()) {
    String msg = _updateError.isEmpty() ? String("Keine Datei empfangen.") : _updateError;
    Serial.printf("[OTA] Fehler: %s\n", msg.c_str());
    _server.send(400, "application/json; charset=utf-8",
                 String("{\"ok\":false,\"error\":\"") + jsonEscape(msg) + "\"}");
    return;
  }
  timeSeriesStore.flushToSd();
  _server.send(200, "application/json", "{\"ok\":true}");
  _restartAtMs = millis() + 800;  // Antwort zustellen, dann mit neuer Firmware starten
}

void WebApi::handlePostNetwork() {
  JsonDocument doc;
  if (deserializeJson(doc, _server.arg("plain"))) {
    _server.send(400, "application/json", "{\"ok\":false}");
    return;
  }

  String action = doc["action"] | "save";
  if (action == "sync_time") {
    uint32_t ts = doc["unixTime"] | 0;
    lanManager.setBrowserTime(ts, true);
    _server.send(200, "application/json", "{\"ok\":true}");
    return;
  }

  NetworkSettings ns = lanManager.getSettings();
  if (!doc["useStaticIp"].isNull()) ns.useStaticIp = doc["useStaticIp"];
  if (!doc["staticIp"].isNull()) ns.staticIp = doc["staticIp"].as<String>();
  if (!doc["gateway"].isNull()) ns.gateway = doc["gateway"].as<String>();
  if (!doc["subnet"].isNull()) ns.subnet = doc["subnet"].as<String>();
  if (!doc["dns1"].isNull()) ns.dns1 = doc["dns1"].as<String>();
  if (!doc["hostname"].isNull()) ns.hostname = doc["hostname"].as<String>();
  if (!doc["ntpServer"].isNull()) ns.ntpServer = doc["ntpServer"].as<String>();

  lanManager.updateSettings(ns, true);
  _server.send(200, "application/json", "{\"ok\":true}");
}
