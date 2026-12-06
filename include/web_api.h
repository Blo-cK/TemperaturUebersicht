// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert

#pragma once
#include <Arduino.h>
#include <WebServer.h>

class WebApi {
public:
  void begin();
  void loop();

private:
  void setupRoutes();

  void handleState();
  void handleSeries();
  void handleStats();
  void handleExport();

  void handlePostSensor();
  void handlePostGroup();
  void handlePostPair();
  void handlePostStorage();
  void handlePostNetwork();
  void handlePostSystem();
  void handlePostAlarm();
  void handleUpdateUpload();
  void handleUpdateDone();

  bool serveStaticFile(const String& path);

  WebServer _server{80};
  uint32_t _restartAtMs = 0; // geplanter Neustart (nach gesendeter Antwort)
  String _updateError;       // Fehler beim laufenden Firmware-Update (leer = ok)
  bool _updateFirstChunk = false;
};

extern WebApi webApi;
