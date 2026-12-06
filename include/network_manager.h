// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert

#pragma once
#include <Arduino.h>
#include <ArduinoJson.h>

struct NetworkSettings {
  bool useStaticIp = false;
  String staticIp = "192.168.1.200";
  String gateway = "192.168.1.1";
  String subnet = "255.255.255.0";
  String dns1 = "192.168.1.1";
  String hostname = "tempuebersicht";
  String ntpServer = "pool.ntp.org";
};

class LanManager {
public:
  void begin();
  void loop();

  bool isLinkUp() const;
  bool hasIp() const;
  String getIpString() const;
  String getMacString() const;
  uint16_t getLinkSpeedMbps() const;
  bool isFullDuplex() const;

  // Uhrzeit-Management (NTP + Browser-Fallback für Offline-LAN)
  bool isTimeValid() const;
  uint32_t getUnixTime() const;
  String getTimeSource() const;
  void setBrowserTime(uint32_t unixEpochSec, bool force = false);

  const NetworkSettings& getSettings() const { return _settings; }
  bool updateSettings(const NetworkSettings& newSettings, bool applyNow = false);
  void toJson(JsonObject obj) const;

private:
  void loadFromPrefs();
  void saveToPrefs() const;
  void applyIpConfig();

  NetworkSettings _settings;
  String _timeSource = "ungesetzt";
  bool _mdnsStarted = false;
};

extern LanManager lanManager;
