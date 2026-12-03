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

  bool serveStaticFile(const String& path);

  WebServer _server{80};
  uint32_t _restartAtMs = 0; // geplanter Neustart (nach gesendeter Antwort)
};

extern WebApi webApi;
