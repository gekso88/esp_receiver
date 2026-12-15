#include <Arduino.h>
#include <ArduinoJson.h>
#include <ArduinoMqttClient.h>
#include <EEPROM.h>
#include <ESP8266WebServer.h>
#include <ESP8266WiFi.h>
#include <LittleFS.h>
#include <RCSwitch.h>
#include <Ticker.h>
#include <WiFiManager.h>
#include "WebPage.h"
extern "C" {
#include <user_interface.h>
}

// SYN480R DATA -> D5 (GPIO14); optional Wi-Fi reset button D7 -> GND.
constexpr uint8_t RADIO_PIN = 14, WIFI_BUTTON_PIN = 13;
// Keep 32 EEPROM slots so existing saved settings remain readable.
constexpr size_t MAX_SENSORS = 32;
constexpr size_t SENSOR_LIMIT = 20;
constexpr size_t SENSOR_NAME_SIZE = 25;
constexpr unsigned long RADIO_BURST_MS = 1500;
constexpr unsigned long WIFI_RETRY_MS = 15000;
constexpr uint8_t WIFI_MAX_ATTEMPTS = 5;
constexpr uint8_t WIFI_PRIMARY_ATTEMPTS = 3;
constexpr size_t WIFI_PROFILE_LIMIT = 5;
constexpr int32_t WIFI_UNSEEN_RSSI = -128;
constexpr unsigned LED_TICK_MS = 125;
constexpr unsigned long LOOP_WATCHDOG_TIMEOUT_MS = 30000;
constexpr uint8_t MAX_PENDING_LED_FLASHES = 8;
constexpr unsigned long SENSOR_OFFLINE_MS = 30000;
constexpr unsigned long CLIMATE_OFFLINE_MS = 180000;
constexpr unsigned long CLIMATE_READING_TIMEOUT_MS = 75000;
constexpr unsigned HA_STATE_EXPIRY_SECONDS = 60;
constexpr const char *GATEWAY_OFFLINE = "00";
enum class SensorHealth : uint8_t { Waiting, Ok, RadioOffline, RadioUnknown, NoReading, SensorNotResponding };
enum class LedMode : uint8_t { Off, Activity, FastBlink };
struct SensorLabels {
  char displayName[37] = {};
  char alertText[53] = {};
};
struct Sensor {
  uint8_t id = 0;
  char name[SENSOR_NAME_SIZE] = {};
  SensorLabels labels;
  bool enabled = true, pending = false, online = false, water = false, legacy = false;
  bool climate = false, hasReading = false, dhtFailed = false;
  bool statusPending = false, climateReadingPending = false;
  uint8_t climateParts = 0;
  int16_t temperature10 = 0;
  int16_t stagedTemperature10 = 0;
  uint16_t humidity10 = 0;
  uint16_t stagedHumidity10 = 0;
  bool configured = false;
  bool discoveryPending = false;
  uint16_t batteryMv = 0;
  unsigned long lastSeen = 0;
  unsigned long firstSeen = 0, lastReading = 0;
  SensorHealth health = SensorHealth::Waiting;
  uint32_t bursts = 0, frames = 0;
};
Sensor sensors[MAX_SENSORS];
size_t sensorCount = 0;
RCSwitch radio;
ESP8266WebServer server(80);
WiFiManager wifiManager;
WiFiClient transport;
MqttClient mqtt(transport);
Ticker statusLed;
Ticker loopWatchdog;
volatile unsigned long lastLoopCompletedAt = 0;
volatile LedMode ledMode = LedMode::Off;
volatile uint8_t pendingLedFlashes = 0;
char mqttHost[65] = {}, mqttUser[65] = {}, mqttPassword[129] = {};
uint16_t mqttPort = 1883;
bool mqttEnabled = false, storageReady = false, webStarted = false, routesRegistered = false;
bool mqttRestart = false, portalActive = false, wifiResetPending = false;
bool wifiConfigured = false, wifiRecovering = false;
bool wifiScanning = false, wifiScanned = false;
uint8_t wifiAttempts = 0;
int8_t wifiTarget = -1, wifiRecoveryPrimary = -1;
unsigned long wifiScanStartedAt = 0;
unsigned long wifiLastAttempt = 0, nextMqttAttempt = 0, lastPacketAt = 0;
WiFiEventHandler wifiDisconnectHandler;
uint8_t wifiLastDisconnectReason = 0;
unsigned long radioLastLevelChangeAt = 0;
uint32_t radioSampleChanges = 0;
bool lastRadioLevel = false;
uint32_t validFrames = 0, invalidFrames = 0, ignoredSensors = 0;
uint32_t publishedEvents = 0, publishFailures = 0;
int lastMqttError = 0;
String mqttBase;

const char *healthName(SensorHealth health) {
  switch (health) {
    case SensorHealth::Ok: return "ok";
    case SensorHealth::RadioOffline: return "radio_offline";
    case SensorHealth::RadioUnknown: return "radio_unknown";
    case SensorHealth::NoReading: return "no_reading";
    case SensorHealth::SensorNotResponding: return "sensor_not_responding";
    default: return "waiting";
  }
}

const char *healthCode(SensorHealth health) {
  switch (health) {
    case SensorHealth::RadioOffline: return "00";
    case SensorHealth::Ok: return "01";
    case SensorHealth::SensorNotResponding: return "02";
    case SensorHealth::NoReading: return "03";
    case SensorHealth::RadioUnknown: return "04";
    default: return "05";
  }
}

void updateHealth(Sensor &sensor, unsigned long now) {
  SensorHealth next = SensorHealth::Waiting;
  if (sensor.frames && !sensor.online) {
    next = sensor.legacy ? SensorHealth::RadioUnknown : SensorHealth::RadioOffline;
  } else if (sensor.online) {
    if (sensor.climate && sensor.dhtFailed) next = SensorHealth::SensorNotResponding;
    else if (sensor.hasReading && (!sensor.climate || now - sensor.lastReading <= CLIMATE_READING_TIMEOUT_MS))
      next = SensorHealth::Ok;
    else if (sensor.climate && now - (sensor.hasReading ? sensor.lastReading : sensor.firstSeen) > CLIMATE_READING_TIMEOUT_MS)
      next = SensorHealth::NoReading;
  }
  if (sensor.health == next) return;
  sensor.health = next;
  if (sensor.enabled) sensor.statusPending = sensor.pending = true;
}

void fillSensorHealth(JsonObject item, const Sensor &sensor, unsigned long now) {
  if (sensor.legacy && !sensor.online) item["online"] = nullptr;
  else item["online"] = sensor.online;
  item["sensor_status"] = healthName(sensor.health);
  item["status_code"] = healthCode(sensor.health);
  item["readings_fresh"] = sensor.health == SensorHealth::Ok;
  if (sensor.hasReading) item["reading_age_ms"] = now - sensor.lastReading;
  else item["reading_age_ms"] = nullptr;
}

void fillLastReadings(JsonObject item, const Sensor &sensor) {
  if (sensor.hasReading && !sensor.climate) item["water"] = sensor.water;
  else item["water"] = nullptr;
  if (sensor.hasReading && sensor.climate) {
    item["temperature_c"] = sensor.temperature10 / 10.0f;
    item["humidity_percent"] = sensor.humidity10 / 10.0f;
  } else {
    item["temperature_c"] = nullptr;
    item["humidity_percent"] = nullptr;
  }
}

// Shared over-the-air format with water_lake_sens: 3 marker bits, 8 ID bits,
// 8 battery units (20 mV), 1 water bit and a CRC-4 of the upper 20 bits.
uint8_t packetCrc(uint32_t body) {
  uint8_t crc = 0;
  for (int8_t bit = 19; bit >= 0; --bit) {
    const bool feedback = ((crc >> 3) & 1) ^ ((body >> bit) & 1);
    crc = ((crc << 1) & 0x0f) ^ (feedback ? 0x03 : 0);
  }
  return crc;
}

uint8_t climateCrc(uint32_t body) {
  uint8_t crc = 0;
  for (int8_t bit = 27; bit >= 0; --bit) {
    const bool feedback = ((crc >> 3) ^ (body >> bit)) & 1;
    crc = ((crc << 1) & 0x0f) ^ (feedback ? 0x03 : 0);
  }
  return crc;
}

int batteryPercent(uint16_t mv) {
  if (!mv) return -1;
  if (mv <= 2000) return 0;
  if (mv >= 3000) return 100;
  return (mv - 2000 + 5) / 10;
}

Sensor *findSensor(uint8_t id) {
  for (size_t i = 0; i < sensorCount; ++i) if (sensors[i].id == id) return &sensors[i];
  return nullptr;
}

constexpr uint32_t SETTINGS_MAGIC = 0x574c5301;
constexpr uint32_t SENSOR_NAMES_MAGIC = 0x574c4e01;
struct StoredSensor {
  uint8_t id;
  uint8_t enabled;
};
struct StoredSettings {
  uint32_t magic;
  uint16_t port;
  uint8_t enabled;
  char host[sizeof(mqttHost)];
  char user[sizeof(mqttUser)];
  char password[sizeof(mqttPassword)];
  StoredSensor sensors[MAX_SENSORS];
  uint8_t reserved[2];
  uint32_t checksum;
  // Optional extension after the original EEPROM record.
  uint32_t namesMagic;
  char sensorNames[MAX_SENSORS][SENSOR_NAME_SIZE];
};
constexpr uint32_t SENSOR_LABELS_MAGIC = 0x574c5401;
constexpr size_t SENSOR_LABELS_OFFSET = sizeof(StoredSettings) + sizeof(SENSOR_LABELS_MAGIC);
constexpr size_t EEPROM_SETTINGS_SIZE = SENSOR_LABELS_OFFSET + MAX_SENSORS * sizeof(SensorLabels);
static_assert(EEPROM_SETTINGS_SIZE <= 4096, "Settings must fit in one EEPROM sector");

struct WifiProfile {
  char ssid[33];
  char password[65];
};
struct WifiProfiles {
  uint32_t magic;
  uint8_t preferred;
  WifiProfile entries[WIFI_PROFILE_LIMIT];
  uint32_t checksum;
};
struct WifiCandidate {
  int32_t rssi;
  int32_t channel;
  uint8_t bssid[6];
};
constexpr uint32_t WIFI_PROFILES_MAGIC = 0x57494601;
// The settings writer uses at most SENSOR_LIMIT label slots.
constexpr size_t WIFI_PROFILES_OFFSET = SENSOR_LABELS_OFFSET + SENSOR_LIMIT * sizeof(SensorLabels);
static_assert(WIFI_PROFILES_OFFSET + sizeof(WifiProfiles) <= EEPROM_SETTINGS_SIZE,
              "Wi-Fi profiles must fit after the active sensor labels");
WifiProfiles wifiProfiles{};
WifiCandidate wifiCandidates[WIFI_PROFILE_LIMIT];

uint32_t wifiProfilesChecksum(const WifiProfiles &profiles) {
  const auto *bytes = reinterpret_cast<const uint8_t *>(&profiles);
  uint32_t hash = 2166136261u;
  for (size_t i = 0; i < offsetof(WifiProfiles, checksum); ++i) hash = (hash ^ bytes[i]) * 16777619u;
  return hash;
}

bool saveWifiProfiles(WifiProfiles &profiles) {
  if (!storageReady) return false;
  profiles.magic = WIFI_PROFILES_MAGIC;
  profiles.checksum = wifiProfilesChecksum(profiles);
  EEPROM.put(WIFI_PROFILES_OFFSET, profiles);
  if (!EEPROM.commit()) {
    EEPROM.put(WIFI_PROFILES_OFFSET, wifiProfiles);
    return false;
  }
  wifiProfiles = profiles;
  return true;
}

int8_t findWifiProfile(const char *ssid) {
  for (size_t i = 0; i < WIFI_PROFILE_LIMIT; ++i) {
    if (!strcmp(wifiProfiles.entries[i].ssid, ssid)) return i;
  }
  return -1;
}

void loadWifiProfiles() {
  if (storageReady) EEPROM.get(WIFI_PROFILES_OFFSET, wifiProfiles);
  if (wifiProfiles.magic == WIFI_PROFILES_MAGIC && wifiProfiles.preferred < WIFI_PROFILE_LIMIT &&
      wifiProfiles.checksum == wifiProfilesChecksum(wifiProfiles)) return;

  wifiProfiles = {};
  const String ssid = wifiManager.getWiFiSSID();
  if (!ssid.length()) return;
  WifiProfiles migrated{};
  strlcpy(migrated.entries[0].ssid, ssid.c_str(), sizeof(migrated.entries[0].ssid));
  strlcpy(migrated.entries[0].password, wifiManager.getWiFiPass().c_str(), sizeof(migrated.entries[0].password));
  if (!saveWifiProfiles(migrated)) {
    wifiProfiles = migrated;
    Serial.println("[wifi] Could not save migrated Wi-Fi profiles");
  }
}

void rememberPortalNetwork() {
  const String ssid = wifiManager.getWiFiSSID();
  if (!ssid.length()) return;
  int8_t index = findWifiProfile(ssid.c_str());
  if (index < 0) index = findWifiProfile("");
  if (index < 0) { Serial.println("[wifi] Profile list full"); return; }
  WifiProfiles updated = wifiProfiles;
  auto &profile = updated.entries[index];
  strlcpy(profile.ssid, ssid.c_str(), sizeof(profile.ssid));
  strlcpy(profile.password, wifiManager.getWiFiPass().c_str(), sizeof(profile.password));
  updated.preferred = index;
  if (!saveWifiProfiles(updated)) {
    wifiProfiles = updated;
    Serial.println("[wifi] Could not save portal Wi-Fi profile");
  }
}

bool validSensorName(const char *name, size_t length) {
  if (length >= SENSOR_NAME_SIZE) return false;
  if (length && (name[0] == ' ' || name[length - 1] == ' ')) return false;
  for (size_t i = 0; i < length; ++i) {
    const char c = name[i];
    const bool latin = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
    if (!latin && !(c >= '0' && c <= '9') && c != ' ' && c != '-' && c != '_') return false;
  }
  return true;
}

uint32_t settingsChecksum(const StoredSettings &settings) {
  const auto *bytes = reinterpret_cast<const uint8_t *>(&settings);
  uint32_t hash = 2166136261u;
  for (size_t i = 0; i < offsetof(StoredSettings, checksum); ++i)
    hash = (hash ^ bytes[i]) * 16777619u;
  return hash;
}

bool saveSettings() {
  if (!storageReady) return false;
  StoredSettings settings{};
  settings.magic = SETTINGS_MAGIC;
  settings.namesMagic = SENSOR_NAMES_MAGIC;
  settings.port = mqttPort;
  settings.enabled = mqttEnabled;
  strlcpy(settings.host, mqttHost, sizeof(settings.host));
  strlcpy(settings.user, mqttUser, sizeof(settings.user));
  strlcpy(settings.password, mqttPassword, sizeof(settings.password));
  size_t saved = 0;
  for (size_t i = 0; i < sensorCount; ++i) {
    if (!sensors[i].configured) continue;
    settings.sensors[saved] = {sensors[i].id, sensors[i].enabled};
    strlcpy(settings.sensorNames[saved], sensors[i].name, SENSOR_NAME_SIZE);
    EEPROM.put(SENSOR_LABELS_OFFSET + saved * sizeof(SensorLabels), sensors[i].labels);
    ++saved;
  }
  settings.checksum = settingsChecksum(settings);
  EEPROM.put(0, settings);
  EEPROM.put(sizeof(StoredSettings), SENSOR_LABELS_MAGIC);
  return EEPROM.commit();
}

template <size_t N> bool copyText(char (&out)[N], const char *in) {
  if (!in || strlen(in) >= N) return false;
  strlcpy(out, in, N); return true;
}

Sensor *loadStoredSensor(uint8_t id, bool enabled, const char *name = "") {
  if (!id || sensorCount == SENSOR_LIMIT || findSensor(id)) return nullptr;
  Sensor &sensor = sensors[sensorCount++];
  sensor.id = id;
  sensor.enabled = enabled;
  strlcpy(sensor.name, name, sizeof(sensor.name));
  sensor.configured = true;
  sensor.pending = enabled;
  return &sensor;
}

void migrateSettings() {
  LittleFS.setConfig(LittleFSConfig(false));
  if (!LittleFS.begin()) return;
  JsonDocument doc;
  bool valid = false;
  {
    File file = LittleFS.open("/receiver.json", "r");
    valid = file && !deserializeJson(doc, file) && doc["version"] == 1;
  }
  LittleFS.end();
  if (!valid) return;
  mqttEnabled = doc["mqtt_enabled"] | false;
  mqttPort = doc["mqtt_port"] | 1883;
  if (!mqttPort || !copyText(mqttHost, doc["mqtt_host"] | "") ||
      !copyText(mqttUser, doc["mqtt_user"] | "") ||
      !copyText(mqttPassword, doc["mqtt_password"] | "")) {
    mqttEnabled = false;
    mqttHost[0] = mqttUser[0] = mqttPassword[0] = 0;
    mqttPort = 1883;
  }
  for (JsonObjectConst item : doc["sensors"].as<JsonArrayConst>()) {
    int id = item["id"] | 0;
    if (id >= 1 && id <= 255) loadStoredSensor(id, item["enabled"] | true);
  }
  if (!saveSettings()) Serial.println("[storage] EEPROM migration failed");
}

void loadSettings() {
  EEPROM.begin(EEPROM_SETTINGS_SIZE);
  storageReady = EEPROM.length() >= EEPROM_SETTINGS_SIZE;
  if (!storageReady) { Serial.println("[storage] EEPROM unavailable"); return; }
  StoredSettings settings{};
  EEPROM.get(0, settings);
  if (settings.magic != SETTINGS_MAGIC || settings.checksum != settingsChecksum(settings)) {
    migrateSettings();
    return;
  }
  mqttEnabled = settings.enabled;
  mqttPort = settings.port;
  strlcpy(mqttHost, settings.host, sizeof(mqttHost));
  strlcpy(mqttUser, settings.user, sizeof(mqttUser));
  strlcpy(mqttPassword, settings.password, sizeof(mqttPassword));
  uint32_t labelsMagic = 0;
  EEPROM.get(sizeof(StoredSettings), labelsMagic);
  for (size_t i = 0; i < MAX_SENSORS; ++i) {
    const auto &sensor = settings.sensors[i];
    const char *name = settings.sensorNames[i];
    const size_t length = strnlen(name, SENSOR_NAME_SIZE);
    if (settings.namesMagic != SENSOR_NAMES_MAGIC || !validSensorName(name, length)) name = "";
    Sensor *loaded = loadStoredSensor(sensor.id, sensor.enabled, name);
    if (!loaded || labelsMagic != SENSOR_LABELS_MAGIC) continue;
    EEPROM.get(SENSOR_LABELS_OFFSET + i * sizeof(SensorLabels), loaded->labels);
    loaded->labels.displayName[sizeof(loaded->labels.displayName) - 1] = 0;
    loaded->labels.alertText[sizeof(loaded->labels.alertText) - 1] = 0;
  }
}

void sendJson(int status, JsonDocument &doc) {
  String body; serializeJson(doc, body);
  server.sendHeader("Cache-Control", "no-store");
  server.send(status, "application/json; charset=utf-8", body);
}
void sendError(int status, const char *message) {
  JsonDocument doc; doc["error"] = message; sendJson(status, doc);
}

void sendWifiProfiles() {
  JsonDocument doc;
  const String active = WiFi.status() == WL_CONNECTED ? WiFi.SSID() : String();
  auto networks = doc["networks"].to<JsonArray>();
  for (size_t i = 0; i < WIFI_PROFILE_LIMIT; ++i) {
    const auto &profile = wifiProfiles.entries[i];
    if (!profile.ssid[0]) continue;
    auto entry = networks.add<JsonObject>();
    entry["ssid"] = profile.ssid;
    entry["preferred"] = i == wifiProfiles.preferred;
    entry["active"] = active == profile.ssid;
  }
  doc["limit"] = WIFI_PROFILE_LIMIT;
  sendJson(200, doc);
}

void updateWifiProfiles() {
  JsonDocument request;
  if (server.arg("plain").length() > 1024 || deserializeJson(request, server.arg("plain"))) {
    return sendError(400, "Неверные данные Wi-Fi");
  }
  const auto ssid = request["ssid"].as<JsonString>();
  if (ssid.isNull() || !ssid.size() || ssid.size() > 32 || strlen(ssid.c_str()) != ssid.size()) {
    return sendError(400, "Имя сети должно содержать от 1 до 32 байт");
  }
  const char *action = request["action"] | "save";
  int8_t index = findWifiProfile(ssid.c_str());
  WifiProfiles updated = wifiProfiles;
  if (!strcmp(action, "save")) {
    const auto password = request["password"].as<JsonString>();
    const size_t length = password.size();
    if (password.isNull() || strlen(password.c_str()) != length || length > 64 ||
        (length && (length < 8 || (length == 64 && strspn(password.c_str(), "0123456789abcdefABCDEF") != 64)))) {
      return sendError(400, "Введите пароль WPA от 8 до 63 байт, 64 шестнадцатеричных знака или оставьте поле пустым для открытой сети");
    }
    if (index < 0) index = findWifiProfile("");
    if (index < 0) return sendError(409, "Список Wi-Fi заполнен");
    auto &profile = updated.entries[index];
    profile = {};
    strlcpy(profile.ssid, ssid.c_str(), sizeof(profile.ssid));
    strlcpy(profile.password, password.c_str(), sizeof(profile.password));
    if (!updated.entries[updated.preferred].ssid[0]) updated.preferred = index;
  } else {
    if (index < 0) return sendError(404, "Сеть не найдена");
    if (!strcmp(action, "prefer")) updated.preferred = index;
    else if (!strcmp(action, "remove")) {
      if (WiFi.status() == WL_CONNECTED && WiFi.SSID() == ssid.c_str()) {
        return sendError(409, "Нельзя удалить сеть, к которой сейчас подключён шлюз");
      }
      updated.entries[index] = {};
      if (index == updated.preferred) {
        for (size_t i = 0; i < WIFI_PROFILE_LIMIT; ++i) {
          if (updated.entries[i].ssid[0]) { updated.preferred = i; break; }
        }
      }
    } else return sendError(400, "Неизвестное действие");
  }
  if ((updated.preferred != wifiProfiles.preferred || memcmp(updated.entries, wifiProfiles.entries, sizeof(updated.entries))) &&
      !saveWifiProfiles(updated)) return sendError(500, "Не удалось сохранить Wi-Fi");
  sendWifiProfiles();
}
void sendStatus() {
  JsonDocument doc;
  const unsigned long now = millis();
  const bool wifi = WiFi.status() == WL_CONNECTED;
  doc["gateway_online"] = true;
  doc["gateway_status_code"] = "01";
  doc["wifi_connected"] = wifi;
  doc["wifi_ssid"] = wifi ? WiFi.SSID() : "";
  doc["wifi_ip"] = wifi ? WiFi.localIP().toString() : WiFi.softAPIP().toString();
  doc["wifi_rssi"] = wifi ? WiFi.RSSI() : 0;
  doc["wifi_last_disconnect_reason"] = wifiLastDisconnectReason;
  doc["mqtt_enabled"] = mqttEnabled;
  doc["mqtt_connected"] = mqtt.connected();
  doc["mqtt_last_error"] = lastMqttError;
  doc["mqtt_topic"] = mqttBase;
  doc["uptime_ms"] = millis();
  doc["loop_watchdog_timeout_ms"] = LOOP_WATCHDOG_TIMEOUT_MS;
  doc["reset_reason"] = ESP.getResetReason();
  doc["free_heap"] = ESP.getFreeHeap();
  doc["storage_ready"] = storageReady;
  doc["radio_pin"] = "D5";
  doc["radio_protocol"] = 1;
  doc["radio_pulse_us"] = 350;
  doc["radio_pin_high"] = digitalRead(RADIO_PIN) == HIGH;
  doc["radio_sample_changes"] = radioSampleChanges;
  doc["radio_last_level_change_age_ms"] = radioSampleChanges ? long(millis() - radioLastLevelChangeAt) : -1L;
  doc["valid_frames"] = validFrames;
  doc["invalid_frames"] = invalidFrames;
  doc["ignored_sensors"] = ignoredSensors;
  doc["sensor_limit"] = SENSOR_LIMIT;
  doc["published_events"] = publishedEvents;
  doc["publish_failures"] = publishFailures;
  doc["last_packet_age_ms"] = lastPacketAt ? long(millis() - lastPacketAt) : -1L;
  JsonArray list = doc["sensors"].to<JsonArray>();
  for (size_t i = 0; i < sensorCount; ++i) {
    Sensor &s = sensors[i];
    JsonObject item = list.add<JsonObject>();
    item["id"] = s.id;
    item["name"] = s.name;
    item["display_name"] = s.labels.displayName;
    item["alert_text"] = s.labels.alertText;
    item["enabled"] = s.enabled;
    item["seen"] = s.frames > 0;
    item["age_ms"] = s.frames ? long(millis() - s.lastSeen) : -1L;
    item["bursts"] = s.bursts;
    item["frames"] = s.frames;
    item["pending"] = s.pending;
    fillSensorHealth(item, s, now);
    fillLastReadings(item, s);
    item["type"] = !s.frames ? "unknown" : s.climate ? "climate" : "water";
    item["last_water"] = s.water;
    item["legacy"] = s.legacy;
    item["battery_mv"] = s.batteryMv ? s.batteryMv : 0;
    item["battery_percent"] = batteryPercent(s.batteryMv);
  }
  sendJson(200, doc);
}
void sendSettings() {
  JsonDocument doc;
  doc["mqtt_enabled"] = mqttEnabled;
  doc["mqtt_host"] = mqttHost;
  doc["mqtt_port"] = mqttPort;
  doc["mqtt_user"] = mqttUser;
  doc["mqtt_password_set"] = mqttPassword[0] != 0;
  doc["mqtt_topic"] = mqttBase;
  doc["storage_ready"] = storageReady;
  sendJson(200, doc);
}
bool readBody(JsonDocument &doc) {
  const String body = server.arg("plain");
  return body.length() <= 1024 && !deserializeJson(doc, body) && doc.is<JsonObject>();
}
void updateSettings() {
  JsonDocument doc;
  if (!readBody(doc)) { sendError(400, "Invalid JSON"); return; }
  if (!doc["mqtt_enabled"].is<bool>() || !doc["mqtt_host"].is<const char *>() ||
      !doc["mqtt_port"].is<unsigned>() || !doc["mqtt_user"].is<const char *>()) {
    sendError(400, "Missing or invalid MQTT setting"); return;
  }
  unsigned port = doc["mqtt_port"].as<unsigned>();
  const char *host = doc["mqtt_host"].as<const char *>();
  const char *user = doc["mqtt_user"].as<const char *>();
  if (!port || port > 65535 || strlen(host) >= sizeof(mqttHost) ||
      strlen(user) >= sizeof(mqttUser) || (doc["mqtt_enabled"].as<bool>() && !host[0])) {
    sendError(400, "Check MQTT host and port"); return;
  }
  JsonVariantConst password = doc["mqtt_password"];
  if (!password.isUnbound() &&
      (!password.is<const char *>() ||
       strlen(password.as<const char *>()) >= sizeof(mqttPassword))) {
    sendError(400, "Invalid MQTT password"); return;
  }
  if (!storageReady) { sendError(503, "Settings storage unavailable"); return; }
  bool oldEnabled = mqttEnabled;
  uint16_t oldPort = mqttPort;
  if (oldEnabled == doc["mqtt_enabled"].as<bool>() && oldPort == port &&
      !strcmp(mqttHost, host) && !strcmp(mqttUser, user) &&
      (password.isUnbound() || !strcmp(mqttPassword, password.as<const char *>()))) {
    sendSettings();
    return;
  }
  char oldHost[sizeof(mqttHost)], oldUser[sizeof(mqttUser)], oldPassword[sizeof(mqttPassword)];
  strlcpy(oldHost, mqttHost, sizeof(oldHost));
  strlcpy(oldUser, mqttUser, sizeof(oldUser));
  strlcpy(oldPassword, mqttPassword, sizeof(oldPassword));
  mqttEnabled = doc["mqtt_enabled"].as<bool>(); mqttPort = port;
  copyText(mqttHost, host); copyText(mqttUser, user);
  if (!password.isUnbound()) copyText(mqttPassword, password.as<const char *>());
  if (!saveSettings()) {
    mqttEnabled = oldEnabled; mqttPort = oldPort;
    strlcpy(mqttHost, oldHost, sizeof(mqttHost));
    strlcpy(mqttUser, oldUser, sizeof(mqttUser));
    strlcpy(mqttPassword, oldPassword, sizeof(mqttPassword));
    sendError(500, "Cannot save settings"); return;
  }
  mqttRestart = true; sendSettings();
}
template <size_t N> bool updateLabel(JsonVariantConst field, char (&label)[N]) {
  if (field.isUnbound()) return true;
  if (!field.is<const char *>()) return false;
  const JsonString value = field.as<JsonString>();
  if (value.size() >= N) return false;
  for (size_t i = 0; i < value.size(); ++i)
    if (static_cast<uint8_t>(value.c_str()[i]) < 32) return false;
  strlcpy(label, value.c_str(), N);
  return true;
}

void updateSensorSettings() {
  JsonDocument doc;
  if (!readBody(doc) || !doc["id"].is<unsigned>()) {
    sendError(400, "Invalid sensor setting"); return;
  }
  const JsonObjectConst body = doc.as<JsonObjectConst>();
  const JsonVariantConst enabledField = body["enabled"];
  const JsonVariantConst nameField = body["name"];
  const JsonVariantConst displayField = body["display_name"];
  const JsonVariantConst alertField = body["alert_text"];
  if ((!enabledField.isUnbound() && !enabledField.is<bool>()) ||
      (enabledField.isUnbound() && nameField.isUnbound() &&
       displayField.isUnbound() && alertField.isUnbound())) {
    sendError(400, "Invalid sensor setting"); return;
  }
  JsonString name = nameField.as<JsonString>();
  if (!nameField.isUnbound() && (!nameField.is<const char *>() ||
      !validSensorName(name.c_str(), name.size()))) {
    sendError(400, "Use up to 24 Latin letters, digits, spaces, hyphens or underscores");
    return;
  }
  unsigned id = doc["id"].as<unsigned>();
  Sensor *s = id <= 255 ? findSensor(id) : nullptr;
  if (!s) { sendError(404, "Unknown sensor"); return; }
  if (!storageReady) { sendError(503, "Settings storage unavailable"); return; }
  const Sensor old = *s;
  Sensor updated = old;
  if (!enabledField.isUnbound()) updated.enabled = enabledField.as<bool>();
  if (!nameField.isUnbound()) strlcpy(updated.name, name.c_str(), sizeof(updated.name));
  if (!updateLabel(displayField, updated.labels.displayName) ||
      !updateLabel(alertField, updated.labels.alertText)) {
    sendError(400, "Display name or alert text is too long or invalid"); return;
  }
  const bool mqttChanged = old.enabled != updated.enabled || strcmp(old.name, updated.name);
  if (!mqttChanged && !strcmp(old.labels.displayName, updated.labels.displayName) &&
      !strcmp(old.labels.alertText, updated.labels.alertText)) { sendStatus(); return; }
  *s = updated;
  s->configured = true;
  if (!saveSettings()) {
    *s = old;
    sendError(500, "Cannot save sensor setting");
    return;
  }
  if (mqttChanged) {
    s->pending = s->enabled && s->frames;
    s->statusPending = s->enabled;
    s->climateReadingPending = s->enabled && s->climate && s->hasReading;
    s->discoveryPending = true;
  }
  sendStatus();
}
void receiveClimate(uint32_t value) {
  if ((value >> 29) != 6 || climateCrc(value >> 4) != (value & 0x0f)) {
    ++invalidFrames; return;
  }
  const uint8_t id = (value >> 21) & 0xff;
  const uint8_t kind = (value >> 19) & 3;
  const uint16_t raw = (value >> 4) & 0x7fff;
  if (!id) { ++invalidFrames; return; }
  int16_t temperature = (raw & 0x4000) ? int16_t(raw | 0x8000) : int16_t(raw);
  if ((kind == 0 && (temperature < -400 || temperature > 800)) ||
      (kind == 1 && raw > 1000) || (kind == 2 && raw > 255) || (kind == 3 && raw != 1)) {
    ++invalidFrames; return;
  }
  ++validFrames; lastPacketAt = millis();
  Sensor *s = findSensor(id);
  if (!s) {
    if (sensorCount == SENSOR_LIMIT) { ++ignoredSensors; return; }
    s = &sensors[sensorCount++]; s->id = id;
    s->discoveryPending = true;
  }
  if (s->frames && !s->climate) { ++ignoredSensors; return; }
  const auto now = millis();
  const bool firstPacket = !s->frames;
  const bool wasOnline = s->online;
  const bool newBurst = firstPacket || now - s->lastSeen > RADIO_BURST_MS;
  if (firstPacket) s->firstSeen = now;
  if (newBurst) {
    ++s->bursts;
    s->climateParts = 0;
  }
  s->climate = true;
  s->legacy = false;
  s->online = true;
  s->lastSeen = now; ++s->frames;
  const bool completeBefore = s->climateParts == 3;
  const uint16_t oldBatteryMv = s->batteryMv;
  if (kind == 0) { s->stagedTemperature10 = temperature; s->climateParts |= 1; }
  if (kind == 1) { s->stagedHumidity10 = raw; s->climateParts |= 2; }
  if (kind == 2) s->batteryMv = raw * 20;
  if (kind == 3) {
    s->dhtFailed = true;
    s->climateParts = 0;
  }
  if (s->climateParts == 3 && !completeBefore) {
    s->temperature10 = s->stagedTemperature10;
    s->humidity10 = s->stagedHumidity10;
    s->hasReading = true;
    s->lastReading = now;
    s->dhtFailed = false;
    if (s->enabled) s->climateReadingPending = s->statusPending = s->pending = true;
  }
  if (s->enabled && newBurst) s->statusPending = true;
  if (s->enabled && (firstPacket || !wasOnline)) s->pending = true;
  if (s->enabled && kind == 2 && (newBurst || s->batteryMv != oldBatteryMv))
    s->statusPending = s->pending = true;
  updateHealth(*s, now);
  if (newBurst) Serial.printf("[radio] Climate sensor %u\n", id);
}
void receiveRadio() {
  if (!radio.available()) return;
  unsigned long value = radio.getReceivedValue();
  unsigned bits = radio.getReceivedBitlength(), protocol = radio.getReceivedProtocol();
  radio.resetAvailable();
  if (protocol != 1) { ++invalidFrames; return; }
  if (bits == 32) { receiveClimate(value); return; }
  if (bits != 24) { ++invalidFrames; return; }
  const bool newFormat = (value >> 21) == 5;
  const bool legacy = !newFormat && (value >> 9) == 0 && (value & 1UL);
  if (!newFormat && !legacy) { ++invalidFrames; return; }
  if (newFormat && packetCrc(value >> 4) != (value & 0x0f)) {
    ++invalidFrames; return;
  }
  uint8_t id = newFormat ? (value >> 13) & 0xff : (value >> 1) & 0xff;
  if (!id) { ++invalidFrames; return; }
  const bool water = newFormat ? (value >> 4) & 1 : true;
  const uint16_t batteryMv = newFormat ? ((value >> 5) & 0xff) * 20 : 0;
  ++validFrames; lastPacketAt = millis();
  Sensor *s = findSensor(id);
  if (!s) {
    if (sensorCount == SENSOR_LIMIT) { ++ignoredSensors; return; }
    s = &sensors[sensorCount++]; s->id = id;
    s->discoveryPending = true;
  }
  if (s->frames && s->climate) { ++ignoredSensors; return; }
  bool newBurst = !s->frames || millis() - s->lastSeen > RADIO_BURST_MS;
  s->lastSeen = millis(); ++s->frames;
  if (newBurst) {
    ++s->bursts;
    s->online = true;
    s->water = water;
    s->hasReading = true;
    s->lastReading = s->lastSeen;
    s->batteryMv = batteryMv;
    s->legacy = legacy;
    if (s->enabled) s->statusPending = s->pending = true;
    updateHealth(*s, s->lastSeen);
    Serial.printf("[radio] Sensor %u: %s, battery %u mV%s\n", id,
                  water ? "wet" : "dry", batteryMv, legacy ? " (old format)" : "");
  }
}
void sampleRadioPin() {
  const bool level = digitalRead(RADIO_PIN) == HIGH;
  if (level != lastRadioLevel) {
    ++radioSampleChanges;
    radioLastLevelChangeAt = millis();
    lastRadioLevel = level;
  }
}
void serviceSensorTimeouts() {
  const auto now = millis();
  for (size_t i = 0; i < sensorCount; ++i) {
    Sensor &s = sensors[i];
    const unsigned long timeout = s.climate ? CLIMATE_OFFLINE_MS : SENSOR_OFFLINE_MS;
    if (s.online && now - s.lastSeen > timeout) s.online = false;
    const auto previous = s.health;
    updateHealth(s, now);
    if (s.health != previous) Serial.printf("[radio] Sensor %u: %s\n", s.id, healthName(s.health));
  }
}
String sensorMqttName(const Sensor &sensor) {
  return sensor.name[0] ? String(sensor.name) : "sensor_" + String(sensor.id);
}

void tickStatusLed() {
  static bool lit = false;
  const LedMode mode = ledMode;
  if (mode == LedMode::Off) pendingLedFlashes = 0;
  if (lit) {
    lit = false;
  } else if (mode == LedMode::FastBlink) {
    lit = true;
  } else if (mode == LedMode::Activity && pendingLedFlashes) {
    --pendingLedFlashes;
    lit = true;
  }
  digitalWrite(LED_BUILTIN, lit ? LOW : HIGH); // The D1 mini LED is active-low.
}

void updateStatusLed() {
  const bool mqttConfigured = mqttEnabled && mqttHost[0];
  if (WiFi.status() != WL_CONNECTED || (mqttConfigured && !mqtt.connected())) {
    ledMode = LedMode::FastBlink;
  } else {
    ledMode = mqttConfigured ? LedMode::Activity : LedMode::Off;
  }
}

bool publishMqtt(const String &topic, const String &payload) {
  if (mqtt.beginMessage(topic, payload.length(), true, 1) &&
      mqtt.print(payload) == payload.length() && mqtt.endMessage() == 1) {
    if (pendingLedFlashes < MAX_PENDING_LED_FLASHES) ++pendingLedFlashes;
    return true;
  }
  ++publishFailures;
  transport.stop();
  return false;
}

bool publishMqttJson(const String &topic, const JsonDocument &doc) {
  String payload;
  if (doc.overflowed() || !payload.reserve(measureJson(doc)) || !serializeJson(doc, payload)) {
    ++publishFailures;
    transport.stop();
    return false;
  }
  return publishMqtt(topic, payload);
}

String gatewayHaId() {
  return "esp_receiver_" + String(ESP.getChipId(), HEX);
}

bool publishGatewayDiscovery() {
  const String id = gatewayHaId();
  JsonDocument doc;
  JsonObject device = doc["device"].to<JsonObject>();
  device["identifiers"].to<JsonArray>().add(id);
  device["name"] = "ESP Receiver " + String(ESP.getChipId(), HEX);
  device["model"] = "Wemos D1 mini";
  doc["name"] = "Gateway connection";
  doc["unique_id"] = id + "_gateway";
  doc["default_entity_id"] = "binary_sensor." + id + "_gateway";
  doc["device_class"] = "connectivity";
  doc["state_topic"] = mqttBase + "/availability";
  doc["payload_on"] = "online";
  doc["payload_off"] = GATEWAY_OFFLINE;
  doc["value_template"] = "{{ '00' if value == 'offline' else value }}";
  return publishMqttJson("homeassistant/binary_sensor/" + id + "_gateway/config", doc);
}

bool publishSensorDiscovery(const Sensor &sensor, const String &stateTopic) {
  const String gateway = gatewayHaId();
  const String id = gateway + "_" + String(sensor.id);
  const String topic = "homeassistant/device/" + id + "/config";
  if (!sensor.enabled) return publishMqtt(topic, "");

  JsonDocument doc;
  JsonObject device = doc["device"].to<JsonObject>();
  device["identifiers"].to<JsonArray>().add(id);
  device["name"] = sensorMqttName(sensor);
  device["model"] = sensor.climate ? "DHT RF sensor" : "Water Lake RF sensor";
  device["via_device"] = gateway;
  doc["origin"]["name"] = "esp_receiver";
  doc["state_topic"] = stateTopic;
  const String prefix = mqttBase + "/sensor/" + String(sensor.id);
  const String availability = mqttBase + "/availability";
  JsonObject components = doc["components"].to<JsonObject>();
  if (sensor.climate) {
    JsonObject temperature = components["temperature"].to<JsonObject>();
    temperature["platform"] = "sensor";
    temperature["name"] = "Temperature";
    temperature["unique_id"] = id + "_temperature";
    temperature["default_entity_id"] = "sensor." + id + "_temperature";
    temperature["state_topic"] = prefix + "/last_readings";
    temperature["device_class"] = "temperature";
    temperature["unit_of_measurement"] = "°C";
    temperature["state_class"] = "measurement";
    temperature["value_template"] = "{{ value_json.temperature_c if value_json.temperature_c is number else 'None' }}";
    JsonObject humidity = components["humidity"].to<JsonObject>();
    humidity["platform"] = "sensor";
    humidity["name"] = "Humidity";
    humidity["unique_id"] = id + "_humidity";
    humidity["default_entity_id"] = "sensor." + id + "_humidity";
    humidity["state_topic"] = prefix + "/last_readings";
    humidity["device_class"] = "humidity";
    humidity["unit_of_measurement"] = "%";
    humidity["state_class"] = "measurement";
    humidity["value_template"] = "{{ value_json.humidity_percent if value_json.humidity_percent is number else 'None' }}";
  } else {
    JsonObject water = components["water"].to<JsonObject>();
    water["platform"] = "binary_sensor";
    water["name"] = "Water";
    water["unique_id"] = id + "_water";
    water["default_entity_id"] = "binary_sensor." + id + "_water";
    water["device_class"] = "moisture";
    water["availability_topic"] = availability;
    water["payload_not_available"] = GATEWAY_OFFLINE;
    water["value_template"] = "{{ ('ON' if value_json.water == true else 'OFF') if value_json.readings_fresh and value_json.water is boolean else 'None' }}";
    water["expire_after"] = HA_STATE_EXPIRY_SECONDS;
  }
  JsonObject link = components["connection"].to<JsonObject>();
  link["platform"] = "binary_sensor";
  link["name"] = "Radio connection";
  link["unique_id"] = id + "_connection";
  link["default_entity_id"] = "binary_sensor." + id + "_connection";
  link["device_class"] = "connectivity";
  link["availability_topic"] = availability;
  link["payload_not_available"] = GATEWAY_OFFLINE;
  link["state_topic"] = prefix + "/status";
  link["json_attributes_topic"] = prefix + "/status";
  link["json_attributes_template"] = "{{ {'rf_packet_count': value_json.rf_packet_count, 'rf_packet_age_ms': value_json.rf_packet_age_ms} | tojson if value_json.rf_packet_count is defined else '{}' }}";
  link["value_template"] = "{{ 'ON' if value_json.online == true else 'OFF' if value_json.online == false else 'None' }}";
  link["expire_after"] = sensor.climate ? 180 : HA_STATE_EXPIRY_SECONDS;
  JsonObject status = components["status"].to<JsonObject>();
  status["platform"] = "sensor";
  status["name"] = "Sensor status";
  status["unique_id"] = id + "_status";
  status["default_entity_id"] = "sensor." + id + "_status";
  status["entity_category"] = "diagnostic";
  status["availability_topic"] = availability;
  status["payload_not_available"] = GATEWAY_OFFLINE;
  status["state_topic"] = prefix + "/status";
  status["value_template"] = "{{ value_json.sensor_status }}";
  status["expire_after"] = sensor.climate ? 210 : HA_STATE_EXPIRY_SECONDS;
  JsonObject battery = components["battery"].to<JsonObject>();
  battery["platform"] = "sensor";
  battery["name"] = "Battery";
  battery["unique_id"] = id + "_battery";
  battery["default_entity_id"] = "sensor." + id + "_battery";
  battery["device_class"] = "battery";
  battery["unit_of_measurement"] = "%";
  battery["state_class"] = "measurement";
  battery["value_template"] = "{{ value_json.battery_percent if value_json.battery_percent >= 0 else 'None' }}";
  return publishMqttJson(topic, doc);
}

void disconnectMqtt() {
  if (WiFi.status() != WL_CONNECTED) {
    transport.stop(); // Let the broker publish the will after a connection loss.
    return;
  }
  if (mqtt.connected()) publishMqtt(mqttBase + "/availability", GATEWAY_OFFLINE);
  mqtt.stop();
}

void serviceMqtt() {
  if (mqttRestart) {
    disconnectMqtt(); mqttRestart = false; nextMqttAttempt = 0;
  }
  if (!mqttEnabled || !mqttHost[0] || WiFi.status() != WL_CONNECTED) {
    if (mqtt.connected()) disconnectMqtt();
    return;
  }
  if (!mqtt.connected()) {
    if (nextMqttAttempt && (long)(millis() - nextMqttAttempt) < 0) return;
    nextMqttAttempt = millis() + 10000;
    mqtt.setUsernamePassword(mqttUser, mqttPassword);
    if (!mqtt.connect(mqttHost, mqttPort)) {
      lastMqttError = mqtt.connectError();
      Serial.printf("[mqtt] Connect error %d\n", lastMqttError); return;
    }
    lastMqttError = 0;
    if (!publishGatewayDiscovery() || !publishMqtt(mqttBase + "/availability", "online")) return;
    for (size_t i = 0; i < sensorCount; ++i) {
      sensors[i].discoveryPending = true;
      sensors[i].pending = sensors[i].enabled && sensors[i].frames;
      sensors[i].statusPending = sensors[i].enabled;
      sensors[i].climateReadingPending = sensors[i].enabled && sensors[i].climate && sensors[i].hasReading;
    }
    Serial.println("[mqtt] Connected");
  }
  mqtt.poll();
  for (size_t i = 0; i < sensorCount; ++i) {
    Sensor &s = sensors[i];
    const bool sendDiscovery = s.discoveryPending && (!s.enabled || s.frames);
    if (!sendDiscovery && (!s.enabled || !((s.pending && s.frames) || s.statusPending || s.climateReadingPending))) continue;
    const String prefix = mqttBase + "/sensor/" + String(s.id);
    const auto now = millis();
    if (s.enabled && s.statusPending) {
      JsonDocument doc;
      JsonObject object = doc.to<JsonObject>();
      object["sensor_id"] = s.id;
      fillSensorHealth(object, s, now);
      object["rf_packet_count"] = s.bursts;
      if (s.frames) object["rf_packet_age_ms"] = now - s.lastSeen;
      else object["rf_packet_age_ms"] = nullptr;
      if (!publishMqttJson(prefix + "/status", doc)) return;
      s.statusPending = false;
    }
    if (s.enabled && s.climateReadingPending) {
      JsonDocument doc;
      fillLastReadings(doc.to<JsonObject>(), s);
      if (!publishMqttJson(prefix + "/last_readings", doc)) return;
      s.climateReadingPending = false;
    }
    if (s.pending && s.enabled && s.frames) {
      JsonDocument doc;
      JsonObject object = doc.to<JsonObject>();
      doc["sensor_id"] = s.id;
      doc["sensor_name"] = sensorMqttName(s);
      fillSensorHealth(object, s, now);
      fillLastReadings(object, s);
      doc["type"] = s.climate ? "climate" : "water";
      doc["battery_mv"] = s.batteryMv;
      doc["battery_percent"] = batteryPercent(s.batteryMv);
      doc["event_count"] = s.bursts;
      doc["age_ms"] = now - s.lastSeen;
      if (!publishMqttJson(prefix + "/state", doc)) return;
      s.pending = false;
      ++publishedEvents;
    }
    if (sendDiscovery) {
      if (!publishSensorDiscovery(s, prefix + "/state")) return;
      s.discoveryPending = false;
    }
    break;
  }
}
bool resetWifiAtBoot() {
  pinMode(WIFI_BUTTON_PIN, INPUT_PULLUP);
  if (digitalRead(WIFI_BUTTON_PIN) != LOW) return false;
  unsigned long started = millis();
  while (digitalRead(WIFI_BUTTON_PIN) == LOW && millis() - started < 4000) {
    receiveRadio(); delay(5);
  }
  return digitalRead(WIFI_BUTTON_PIN) == LOW;
}
void startWeb() {
  if (webStarted) return;
  if (!routesRegistered) {
  server.on("/", HTTP_GET, []() {
    server.sendHeader("Cache-Control", "no-store");
    server.send_P(200, "text/html; charset=utf-8", WEB_PAGE);
  });
  server.on("/api/status", HTTP_GET, sendStatus);
  server.on("/api/settings", HTTP_GET, sendSettings);
  server.on("/api/settings", HTTP_POST, updateSettings);
  server.on("/api/sensor", HTTP_POST, updateSensorSettings);
  server.on("/api/wifi/networks", HTTP_GET, sendWifiProfiles);
  server.on("/api/wifi/networks", HTTP_POST, updateWifiProfiles);
  server.on("/api/wifi/reset", HTTP_POST, []() {
    WifiProfiles empty{};
    if (!saveWifiProfiles(empty)) return sendError(500, "Не удалось сбросить Wi-Fi");
    server.send(200, "text/plain; charset=utf-8", "Connect to Wemos-Receiver at 192.168.4.1");
    wifiResetPending = true;
  });
  routesRegistered = true;
  }
  server.begin(); webStarted = true;
}
void startPortal() {
  if (webStarted) { server.stop(); webStarted = false; }
  disconnectMqtt();
  wifiManager.startConfigPortal("Wemos-Receiver");
  portalActive = wifiManager.getConfigPortalActive();
  Serial.println("[wifi] Setup portal: Wemos-Receiver / 192.168.4.1");
}

void collectWifiCandidates(int count) {
  for (auto &candidate : wifiCandidates) candidate.rssi = WIFI_UNSEEN_RSSI;
  for (int i = 0; i < count; ++i) {
    const String ssid = WiFi.SSID(i);
    if (!ssid.length()) continue;
    const int8_t index = findWifiProfile(ssid.c_str());
    if (index < 0 || index == wifiRecoveryPrimary) continue;
    const bool open = WiFi.encryptionType(i) == ENC_TYPE_NONE;
    if (open != (wifiProfiles.entries[index].password[0] == 0)) continue;
    auto &candidate = wifiCandidates[index];
    const int32_t rssi = WiFi.RSSI(i);
    if (rssi <= candidate.rssi) continue;
    const auto *bssid = WiFi.BSSID(i);
    if (!bssid) continue;
    candidate.rssi = rssi;
    candidate.channel = WiFi.channel(i);
    memcpy(candidate.bssid, bssid, sizeof(candidate.bssid));
  }
  WiFi.scanDelete();
  wifiScanning = false;
  wifiScanned = true;
}

int8_t strongestWifiCandidate() {
  int32_t strongest = WIFI_UNSEEN_RSSI;
  int8_t selected = -1;
  for (size_t i = 0; i < WIFI_PROFILE_LIMIT; ++i) {
    if (wifiCandidates[i].rssi <= strongest || !wifiProfiles.entries[i].ssid[0]) continue;
    strongest = wifiCandidates[i].rssi;
    selected = i;
  }
  return selected;
}

void connectWifiProfile(int8_t index, const WifiCandidate *candidate = nullptr) {
  const auto &profile = wifiProfiles.entries[index];
  Serial.printf("[wifi] Attempt %u to connect to %s\n", ++wifiAttempts, profile.ssid);
  wifiTarget = index;
  // Keep the SDK settings when retrying the same network, including an in-progress association.
  if (!candidate && WiFi.SSID() == profile.ssid && WiFi.psk() == profile.password) WiFi.begin();
  else WiFi.begin(profile.ssid, profile.password, candidate ? candidate->channel : 0,
                  candidate ? candidate->bssid : nullptr);
  wifiLastAttempt = millis();
}

void serviceWifi() {
  if (portalActive && !wifiScanning) {
    wifiManager.process();
    portalActive = wifiManager.getConfigPortalActive();
  }
  if (WiFi.status() == WL_CONNECTED) {
    if (!wifiConfigured || wifiRecovering) {
      Serial.printf("[wifi] Connected to %s, IP: %s\n", WiFi.SSID().c_str(),
                    WiFi.localIP().toString().c_str());
      wifiTarget = findWifiProfile(WiFi.SSID().c_str());
    }
    wifiConfigured = true;
    wifiRecovering = false;
    if (wifiScanning) collectWifiCandidates(WiFi.scanComplete());
    if (portalActive) {
      wifiManager.stopConfigPortal();
      portalActive = wifiManager.getConfigPortalActive();
    }
    if (!portalActive && WiFi.status() == WL_CONNECTED) startWeb();
    return;
  }
  if (!wifiConfigured) return; // Leave the initial setup portal open until configured.

  const unsigned long now = millis();
  if (!wifiRecovering) {
    wifiRecovering = true;
    wifiAttempts = 0;
    wifiScanned = false;
    wifiRecoveryPrimary = wifiTarget >= 0 ? wifiTarget : wifiProfiles.preferred;
  }
  if (wifiAttempts && now - wifiLastAttempt < WIFI_RETRY_MS) return;
  if (wifiAttempts < WIFI_PRIMARY_ATTEMPTS) {
    connectWifiProfile(wifiRecoveryPrimary);
    return;
  }
  if (!wifiScanned) {
    if (!wifiScanning) {
      Serial.println("[wifi] Searching for saved backup networks");
      WiFi.disconnect(false, false);
      wifiScanStartedAt = now;
      const int result = WiFi.scanNetworks(true, true);
      if (result == WIFI_SCAN_RUNNING) { wifiScanning = true; return; }
      collectWifiCandidates(result);
    } else {
      const int result = WiFi.scanComplete();
      if (result == WIFI_SCAN_RUNNING && now - wifiScanStartedAt < 8000) return;
      collectWifiCandidates(result);
    }
  }
  const int8_t alternative = strongestWifiCandidate();
  if (alternative >= 0) {
    connectWifiProfile(alternative, &wifiCandidates[alternative]);
    wifiCandidates[alternative].rssi = WIFI_UNSEEN_RSSI;
    return;
  }
  if (!portalActive) {
    startPortal();
    // Give the configuration portal time to be used if the last backup just failed.
    if (wifiAttempts >= WIFI_MAX_ATTEMPTS) { wifiLastAttempt = millis(); return; }
  }
  if (WiFi.status() == WL_CONNECTED) return;
  if (wifiAttempts < WIFI_MAX_ATTEMPTS) connectWifiProfile(wifiRecoveryPrimary);
  else {
    Serial.println("[wifi] Reconnection attempts exhausted; restarting");
    ESP.restart();
  }
}

bool resetWifiProfiles() {
  WifiProfiles empty{};
  if (!saveWifiProfiles(empty)) return false;
  wifiManager.resetSettings();
  return true;
}
void setup() {
  Serial.begin(115200);
  Serial.printf("\n[receiver] Starting, reset: %s, loop watchdog: %lu ms\n",
                ESP.getResetReason().c_str(), LOOP_WATCHDOG_TIMEOUT_MS);
  lastLoopCompletedAt = millis();
  // The SDK timer still runs if loop() is stuck in code that yields to Wi-Fi.
  loopWatchdog.attach_ms(1000, []() {
    if (millis() - lastLoopCompletedAt >= LOOP_WATCHDOG_TIMEOUT_MS) system_restart();
  });
  digitalWrite(LED_BUILTIN, HIGH);
  pinMode(LED_BUILTIN, OUTPUT);
  pinMode(RADIO_PIN, INPUT);
  lastRadioLevel = digitalRead(RADIO_PIN) == HIGH;
  radio.enableReceive(RADIO_PIN);
  loadSettings();
  updateStatusLed();
  statusLed.attach_ms(LED_TICK_MS, tickStatusLed);
  mqttBase = "water_lake/" + String(ESP.getChipId(), HEX);
  transport.setTimeout(750); mqtt.setTimeout(500);
  mqtt.setConnectionTimeout(2000); mqtt.setKeepAliveInterval(15000);
  mqtt.setId("water-lake-" + String(ESP.getChipId(), HEX));
  mqtt.beginWill(mqttBase + "/availability", true, 1);
  mqtt.print(GATEWAY_OFFLINE); mqtt.endWill();
  WiFi.persistent(false); WiFi.mode(WIFI_STA); WiFi.setSleepMode(WIFI_NONE_SLEEP);
  WiFi.setAutoReconnect(true);
  wifiDisconnectHandler = WiFi.onStationModeDisconnected([](const WiFiEventStationModeDisconnected &event) {
    wifiLastDisconnectReason = event.reason;
  });
  wifiManager.setConfigPortalBlocking(false); wifiManager.setConnectTimeout(5);
  wifiManager.setSaveConfigCallback(rememberPortalNetwork);
  loadWifiProfiles();
  if (resetWifiAtBoot() && !resetWifiProfiles()) Serial.println("[wifi] Profile reset failed");
  wifiConfigured = wifiProfiles.entries[wifiProfiles.preferred].ssid[0];
  if (wifiConfigured && WiFi.status() == WL_CONNECTED && WiFi.SSID() != wifiProfiles.entries[wifiProfiles.preferred].ssid)
    WiFi.disconnect(false, false);
  if (!wifiConfigured) startPortal();
}
void loop() {
  sampleRadioPin();
  receiveRadio();
  serviceSensorTimeouts();
  if (wifiResetPending) {
    wifiResetPending = false; disconnectMqtt();
    wifiManager.resetSettings();
    ESP.restart();
  }
  serviceWifi();
  updateStatusLed();
  if (webStarted) server.handleClient();
  sampleRadioPin();
  receiveRadio();
  if (!portalActive) serviceMqtt();
  updateStatusLed();
  delay(1);
  lastLoopCompletedAt = millis();
}
