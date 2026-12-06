// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert

#pragma once
#include <Arduino.h>
#include <ArduinoJson.h>
#include <FS.h>

// ============================================================================
// Stromausfallsicheres Speichern/Laden von JSON-Konfigurationsdateien.
//
// Speichern: neue Datei "<pfad>.tmp" komplett schreiben, alte Datei nach
// "<pfad>.bak" umbenennen, dann ".tmp" an den eigentlichen Pfad umbenennen.
// Fällt der Strom zu irgendeinem Zeitpunkt aus, existiert immer mindestens
// eine vollständige Version (Original, .tmp oder .bak).
//
// Laden: .tmp -> Original -> .bak, die erste fehlerfrei lesbare Datei gewinnt.
// Eine vollständig lesbare .tmp-Datei ist immer die neueste Version (sie existiert
// nur, wenn der Strom zwischen Schreiben und Umbenennen ausgefallen ist).
// ============================================================================

namespace jsonfile {

inline bool tryRead(fs::FS& fs, const String& path, JsonDocument& doc) {
  if (!fs.exists(path)) return false;
  File f = fs.open(path, FILE_READ);
  if (!f) return false;
  DeserializationError err = deserializeJson(doc, f);
  f.close();
  return !err;
}

inline bool load(fs::FS& fs, const char* path, JsonDocument& doc) {
  const String p(path);
  return tryRead(fs, p + ".tmp", doc) || tryRead(fs, p, doc) || tryRead(fs, p + ".bak", doc);
}

inline bool save(fs::FS& fs, const char* path, const JsonDocument& doc, bool pretty) {
  const String p(path);
  const String tmp = p + ".tmp";
  const String bak = p + ".bak";

  File f = fs.open(tmp, FILE_WRITE);
  if (!f) return false;
  size_t expected = pretty ? measureJsonPretty(doc) : measureJson(doc);
  size_t written = pretty ? serializeJsonPretty(doc, f) : serializeJson(doc, f);
  f.flush();
  f.close();
  if (written != expected || written == 0) {
    fs.remove(tmp);
    return false;
  }

  // Altes Original als Backup behalten, dann neue Datei an seinen Platz
  if (fs.exists(p)) {
    if (fs.exists(bak)) fs.remove(bak);
    if (!fs.rename(p, bak)) {
      // Umbenennen nicht möglich: Original direkt ersetzen (tmp bleibt als Fallback)
      fs.remove(p);
    }
  }
  return fs.rename(tmp, p);
}

}  // namespace jsonfile
