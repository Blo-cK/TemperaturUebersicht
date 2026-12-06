// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert

#include "network_manager.h"
#include "config.h"

#include <ETH.h>
#include <Network.h>
#include <ESPmDNS.h>
#include <Preferences.h>
#include <esp_sntp.h>
#include <sys/time.h>
#include <time.h>

LanManager lanManager;

static constexpr uint32_t MIN_VALID_UNIX_TIME = 1700000000UL; // ~Nov 2023

// Wird vom SNTP-Task aufgerufen; nur Flag setzen, Auswertung in LanManager::loop()
static volatile bool s_ntpSynced = false;
static void onNtpSync(struct timeval* tv) {
  (void)tv;
  s_ntpSynced = true;
}

static void onNetworkEvent(arduino_event_id_t event) {
  switch (event) {
    case ARDUINO_EVENT_ETH_START:
      Serial.println("[ETH] Ethernet-Controller gestartet");
      ETH.setHostname(lanManager.getSettings().hostname.c_str());
      break;
    case ARDUINO_EVENT_ETH_CONNECTED:
      Serial.printf("[ETH] LAN-Kabel verbunden (%u Mbit/s, %s)\n",
                    ETH.linkSpeed(), ETH.fullDuplex() ? "Full-Duplex" : "Half-Duplex");
      break;
    case ARDUINO_EVENT_ETH_GOT_IP:
      Serial.println("============================================================");
      Serial.printf(" [ETH] Bereit! Web-Dashboard: http://%s/\n", ETH.localIP().toString().c_str());
      Serial.printf(" [ETH] Hostname im LAN:       http://%s.local/\n",
                    lanManager.getSettings().hostname.c_str());
      Serial.println("============================================================");
      break;
    case ARDUINO_EVENT_ETH_DISCONNECTED:
      Serial.println("[ETH] LAN-Verbindung getrennt");
      break;
    case ARDUINO_EVENT_ETH_STOP:
      Serial.println("[ETH] Ethernet gestoppt");
      break;
    default:
      break;
  }
}

void LanManager::loadFromPrefs() {
  Preferences prefs;
  // Schreibbar öffnen, damit der Namespace beim ersten Start angelegt wird
  // (read-only meldet sonst "nvs_open failed: NOT_FOUND" im Boot-Log)
  if (prefs.begin("netcfg", false)) {
    // Nur vorhandene Schlüssel lesen (fehlende würden je eine Fehlermeldung loggen)
    auto getStr = [&](const char* key, const char* def) {
      return prefs.isKey(key) ? prefs.getString(key, def) : String(def);
    };
    _settings.useStaticIp = prefs.isKey("static") ? prefs.getBool("static", false) : false;
    _settings.staticIp = getStr("ip", "192.168.1.200");
    _settings.gateway = getStr("gw", "192.168.1.1");
    _settings.subnet = getStr("mask", "255.255.255.0");
    _settings.dns1 = getStr("dns", "192.168.1.1");
    _settings.hostname = getStr("host", DEFAULT_HOSTNAME);
    _settings.ntpServer = getStr("ntp", DEFAULT_NTP_SERVER);
    prefs.end();
  }
}

void LanManager::saveToPrefs() const {
  Preferences prefs;
  if (prefs.begin("netcfg", false)) {
    prefs.putBool("static", _settings.useStaticIp);
    prefs.putString("ip", _settings.staticIp);
    prefs.putString("gw", _settings.gateway);
    prefs.putString("mask", _settings.subnet);
    prefs.putString("dns", _settings.dns1);
    prefs.putString("host", _settings.hostname);
    prefs.putString("ntp", _settings.ntpServer);
    prefs.end();
  }
}

void LanManager::applyIpConfig() {
  if (_settings.useStaticIp) {
    IPAddress ip, gw, mask, dns;
    if (ip.fromString(_settings.staticIp) &&
        gw.fromString(_settings.gateway) &&
        mask.fromString(_settings.subnet)) {
      if (!dns.fromString(_settings.dns1)) {
        dns = gw;
      }
      ETH.config(ip, gw, mask, dns);
      Serial.printf("[ETH] Statische IP aktiviert: %s\n", _settings.staticIp.c_str());
    } else {
      Serial.println("[ETH] Ungültige statische IP-Konfiguration -> Fallback auf DHCP");
      ETH.config(INADDR_NONE, INADDR_NONE, INADDR_NONE, INADDR_NONE);
    }
  } else {
    ETH.config(INADDR_NONE, INADDR_NONE, INADDR_NONE, INADDR_NONE);
  }
}

void LanManager::begin() {
  loadFromPrefs();
  Network.onEvent(onNetworkEvent);

  if (!ETH.begin()) {
    Serial.println("[ETH] FEHLER beim Initialisieren des LAN8720/LAN8710A PHY!");
  } else {
    ETH.setHostname(_settings.hostname.c_str());
    applyIpConfig();
  }

  // Zeitzone & NTP konfigurieren (läuft automatisch im Hintergrund sobald LAN/Internet da ist)
  sntp_set_time_sync_notification_cb(onNtpSync);
  configTzTime(DEFAULT_TZ_INFO, _settings.ntpServer.c_str(), "time.cloudflare.com");
}

void LanManager::loop() {
  if (hasIp() && !_mdnsStarted) {
    if (MDNS.begin(_settings.hostname.c_str())) {
      MDNS.addService("http", "tcp", 80);
      _mdnsStarted = true;
    }
  } else if (!hasIp() && _mdnsStarted) {
    MDNS.end();
    _mdnsStarted = false;
  }

  // Erfolgreiche NTP-Synchronisation übernimmt die Zeitquelle, auch nach Browser-Fallback
  if (s_ntpSynced) {
    s_ntpSynced = false;
    if (_timeSource != "NTP") {
      _timeSource = "NTP";
      Serial.println("[TIME] Systemzeit per NTP synchronisiert");
    }
  }
}

bool LanManager::isLinkUp() const {
  return ETH.linkUp();
}

bool LanManager::hasIp() const {
  return ETH.hasIP();
}

String LanManager::getIpString() const {
  return ETH.hasIP() ? ETH.localIP().toString() : String("0.0.0.0");
}

String LanManager::getMacString() const {
  return ETH.macAddress();
}

uint16_t LanManager::getLinkSpeedMbps() const {
  return ETH.linkUp() ? ETH.linkSpeed() : 0;
}

bool LanManager::isFullDuplex() const {
  return ETH.linkUp() && ETH.fullDuplex();
}

bool LanManager::isTimeValid() const {
  return getUnixTime() >= MIN_VALID_UNIX_TIME;
}

uint32_t LanManager::getUnixTime() const {
  time_t nowSec = time(nullptr);
  return (nowSec > 0) ? (uint32_t)nowSec : 0;
}

String LanManager::getTimeSource() const {
  return _timeSource;
}

void LanManager::setBrowserTime(uint32_t unixEpochSec, bool force) {
  if (unixEpochSec < MIN_VALID_UNIX_TIME) return;
  if (!isTimeValid() || force) {
    struct timeval tv;
    tv.tv_sec = (time_t)unixEpochSec;
    tv.tv_usec = 0;
    settimeofday(&tv, nullptr);
    setenv("TZ", DEFAULT_TZ_INFO, 1);
    tzset();
    _timeSource = force ? "Browser (manuell)" : "Browser (Auto-Fallback)";
    Serial.printf("[TIME] Systemzeit gesetzt auf %lu (%s)\n",
                  (unsigned long)unixEpochSec, _timeSource.c_str());
  }
}

bool LanManager::updateSettings(const NetworkSettings& newSettings, bool applyNow) {
  String oldHostname = _settings.hostname;
  _settings = newSettings;
  if (_settings.hostname.isEmpty()) _settings.hostname = DEFAULT_HOSTNAME;
  if (_settings.ntpServer.isEmpty()) _settings.ntpServer = DEFAULT_NTP_SERVER;
  saveToPrefs();

  configTzTime(DEFAULT_TZ_INFO, _settings.ntpServer.c_str(), "time.cloudflare.com");
  if (applyNow) {
    ETH.setHostname(_settings.hostname.c_str());
    applyIpConfig();
  }
  // mDNS mit neuem Namen neu starten (loop() startet es automatisch wieder)
  if (_settings.hostname != oldHostname && _mdnsStarted) {
    MDNS.end();
    _mdnsStarted = false;
  }
  return true;
}

void LanManager::toJson(JsonObject obj) const {
  obj["linkUp"] = isLinkUp();
  obj["hasIp"] = hasIp();
  obj["ip"] = getIpString();
  obj["gateway"] = ETH.hasIP() ? ETH.gatewayIP().toString() : _settings.gateway;
  obj["subnet"] = ETH.hasIP() ? ETH.subnetMask().toString() : _settings.subnet;
  obj["dns1"] = ETH.hasIP() ? ETH.dnsIP(0).toString() : _settings.dns1;
  obj["mac"] = getMacString();
  obj["speedMbps"] = getLinkSpeedMbps();
  obj["fullDuplex"] = isFullDuplex();

  obj["useStaticIp"] = _settings.useStaticIp;
  obj["staticIp"] = _settings.staticIp;
  obj["staticGateway"] = _settings.gateway;
  obj["staticSubnet"] = _settings.subnet;
  obj["staticDns1"] = _settings.dns1;
  obj["hostname"] = _settings.hostname;
  obj["ntpServer"] = _settings.ntpServer;

  obj["timeValid"] = isTimeValid();
  obj["unixTime"] = getUnixTime();
  obj["timeSource"] = _timeSource;
}
