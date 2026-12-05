#include <Arduino.h>
#include <ArduinoJson.h>
#include <ArduinoMqttClient.h>
#include <EEPROM.h>
#include <ESP8266WebServer.h>
#include <ESP8266WiFi.h>
#include <LittleFS.h>
#include <RCSwitch.h>
#include <WiFiManager.h>
#include "WebPage.h"

// SYN480R DATA -> D5 (GPIO14); optional Wi-Fi reset button D7 -> GND.
constexpr uint8_t RADIO_PIN = 14, WIFI_BUTTON_PIN = 13;
constexpr size_t MAX_SENSORS = 32;
constexpr size_t SENSOR_NAME_SIZE = 25;
constexpr unsigned long RADIO_BURST_MS = 1500, WIFI_PORTAL_AFTER_MS = 30000;
constexpr unsigned long SENSOR_OFFLINE_MS = 30000;
constexpr unsigned HA_STATE_EXPIRY_SECONDS = 60;
struct SensorLabels {
  char displayName[37] = {};
  char alertText[53] = {};
};
struct Sensor {
  uint8_t id = 0;
  char name[SENSOR_NAME_SIZE] = {};
  SensorLabels labels;
  bool enabled = true, pending = false, online = false, water = false, legacy = false;
  bool configured = false;
  bool discoveryPending = false;
  uint16_t batteryMv = 0;
  unsigned long lastSeen = 0;
  uint32_t bursts = 0, frames = 0;
};
Sensor sensors[MAX_SENSORS];
size_t sensorCount = 0;
RCSwitch radio;
ESP8266WebServer server(80);
WiFiManager wifiManager;
WiFiClient transport;
MqttClient mqtt(transport);
char mqttHost[65] = {}, mqttUser[65] = {}, mqttPassword[129] = {};
uint16_t mqttPort = 1883;
bool mqttEnabled = false, storageReady = false, webStarted = false, routesRegistered = false;
bool mqttRestart = false, portalActive = false, wifiResetPending = false;
bool wifiLogged = false;
unsigned long wifiLostAt = 0, nextMqttAttempt = 0, lastPacketAt = 0;
unsigned long radioLastLevelChangeAt = 0;
uint32_t radioSampleChanges = 0;
bool lastRadioLevel = false;
uint32_t validFrames = 0, invalidFrames = 0, ignoredSensors = 0;
uint32_t publishedEvents = 0, publishFailures = 0;
int lastMqttError = 0;
String mqttBase;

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
  if (!id || sensorCount == MAX_SENSORS || findSensor(id)) return nullptr;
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
void sendStatus() {
  JsonDocument doc;
  const bool wifi = WiFi.status() == WL_CONNECTED;
  doc["wifi_connected"] = wifi;
  doc["wifi_ssid"] = wifi ? WiFi.SSID() : "";
  doc["wifi_ip"] = wifi ? WiFi.localIP().toString() : WiFi.softAPIP().toString();
  doc["wifi_rssi"] = wifi ? WiFi.RSSI() : 0;
  doc["mqtt_enabled"] = mqttEnabled;
  doc["mqtt_connected"] = mqtt.connected();
  doc["mqtt_last_error"] = lastMqttError;
  doc["mqtt_topic"] = mqttBase;
  doc["uptime_ms"] = millis();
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
    if (s.legacy && !s.online) item["online"] = nullptr;
    else item["online"] = s.online;
    if (s.online) item["water"] = s.water;
    else item["water"] = nullptr;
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
    s->pending = s->enabled;
    s->discoveryPending = true;
  }
  sendStatus();
}
void receiveRadio() {
  if (!radio.available()) return;
  unsigned long value = radio.getReceivedValue();
  unsigned bits = radio.getReceivedBitlength(), protocol = radio.getReceivedProtocol();
  radio.resetAvailable();
  if (protocol != 1 || bits != 24) { ++invalidFrames; return; }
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
    if (sensorCount == MAX_SENSORS) { ++ignoredSensors; return; }
    s = &sensors[sensorCount++]; s->id = id;
    s->discoveryPending = true;
  }
  bool newBurst = !s->frames || millis() - s->lastSeen > RADIO_BURST_MS;
  s->lastSeen = millis(); ++s->frames;
  if (newBurst) {
    ++s->bursts;
    s->online = true;
    s->water = water;
    s->batteryMv = batteryMv;
    s->legacy = legacy;
    if (s->enabled) s->pending = true;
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
  for (size_t i = 0; i < sensorCount; ++i) {
    Sensor &s = sensors[i];
    if (!s.online || millis() - s.lastSeen <= SENSOR_OFFLINE_MS) continue;
    s.online = false;
    if (s.enabled) s.pending = true;
    Serial.printf("[radio] Sensor %u: %s\n", s.id,
                  s.legacy ? "old-format state unknown" : "offline");
  }
}
String sensorMqttName(const Sensor &sensor) {
  return sensor.name[0] ? String(sensor.name) : "sensor_" + String(sensor.id);
}

bool publishMqtt(const String &topic, const String &payload) {
  if (mqtt.beginMessage(topic, payload.length(), true, 1) &&
      mqtt.print(payload) == payload.length() && mqtt.endMessage() == 1) return true;
  ++publishFailures;
  mqtt.stop();
  return false;
}

bool publishMqttJson(const String &topic, const JsonDocument &doc) {
  String payload;
  if (doc.overflowed() || !payload.reserve(measureJson(doc)) || !serializeJson(doc, payload)) {
    ++publishFailures;
    mqtt.stop();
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
  doc["payload_off"] = "offline";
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
  device["model"] = "Water Lake RF sensor";
  device["via_device"] = gateway;
  doc["origin"]["name"] = "esp_receiver";
  doc["state_topic"] = stateTopic;
  doc["availability_topic"] = mqttBase + "/availability";
  JsonObject components = doc["components"].to<JsonObject>();
  JsonObject water = components["water"].to<JsonObject>();
  water["platform"] = "binary_sensor";
  water["name"] = "Water";
  water["unique_id"] = id + "_water";
  water["default_entity_id"] = "binary_sensor." + id + "_water";
  water["device_class"] = "moisture";
  water["value_template"] = "{{ 'ON' if value_json.water == true else 'OFF' if value_json.water == false else 'None' }}";
  water["expire_after"] = HA_STATE_EXPIRY_SECONDS;
  JsonObject link = components["connection"].to<JsonObject>();
  link["platform"] = "binary_sensor";
  link["name"] = "Radio connection";
  link["unique_id"] = id + "_connection";
  link["default_entity_id"] = "binary_sensor." + id + "_connection";
  link["device_class"] = "connectivity";
  link["value_template"] = "{{ 'ON' if value_json.online == true else 'OFF' if value_json.online == false else 'None' }}";
  link["expire_after"] = HA_STATE_EXPIRY_SECONDS;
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

void serviceMqtt() {
  if (mqttRestart) {
    if (mqtt.connected()) publishMqtt(mqttBase + "/availability", "offline");
    mqtt.stop(); mqttRestart = false; nextMqttAttempt = 0;
  }
  if (!mqttEnabled || !mqttHost[0] || WiFi.status() != WL_CONNECTED) {
    if (mqtt.connected()) mqtt.stop();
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
      sensors[i].pending = sensors[i].enabled;
    }
    Serial.println("[mqtt] Connected");
  }
  mqtt.poll();
  for (size_t i = 0; i < sensorCount; ++i) {
    Sensor &s = sensors[i];
    if (!s.discoveryPending && (!s.pending || !s.enabled)) continue;
    const String topic = mqttBase + "/sensor/" + String(s.id) + "/state";
    if (s.pending && s.enabled) {
      JsonDocument doc;
      doc["sensor_id"] = s.id;
      doc["sensor_name"] = sensorMqttName(s);
      if (s.legacy && !s.online) doc["online"] = nullptr;
      else doc["online"] = s.online;
      if (s.online) doc["water"] = s.water;
      else doc["water"] = nullptr;
      doc["battery_mv"] = s.batteryMv;
      doc["battery_percent"] = batteryPercent(s.batteryMv);
      doc["event_count"] = s.bursts;
      doc["age_ms"] = s.frames ? millis() - s.lastSeen : 0;
      if (!publishMqttJson(topic, doc)) return;
      s.pending = false;
      ++publishedEvents;
    }
    if (s.discoveryPending) {
      if (!publishSensorDiscovery(s, topic)) return;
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
  server.on("/api/wifi/reset", HTTP_POST, []() {
    server.send(200, "text/plain; charset=utf-8", "Connect to Wemos-Receiver at 192.168.4.1");
    wifiResetPending = true;
  });
  routesRegistered = true;
  }
  server.begin(); webStarted = true;
}
void startPortal() {
  if (webStarted) { server.stop(); webStarted = false; }
  mqtt.stop();
  wifiManager.startConfigPortal("Wemos-Receiver");
  portalActive = wifiManager.getConfigPortalActive();
  Serial.println("[wifi] Setup portal: Wemos-Receiver / 192.168.4.1");
}
void setup() {
  Serial.begin(115200); Serial.println("\n[receiver] Starting");
  pinMode(RADIO_PIN, INPUT);
  lastRadioLevel = digitalRead(RADIO_PIN) == HIGH;
  radio.enableReceive(RADIO_PIN);
  loadSettings();
  mqttBase = "water_lake/" + String(ESP.getChipId(), HEX);
  transport.setTimeout(750); mqtt.setTimeout(500);
  mqtt.setConnectionTimeout(2000); mqtt.setKeepAliveInterval(15000);
  mqtt.setId("water-lake-" + String(ESP.getChipId(), HEX));
  mqtt.beginWill(mqttBase + "/availability", true, 1);
  mqtt.print("offline"); mqtt.endWill();
  WiFi.persistent(false); WiFi.mode(WIFI_STA); WiFi.setSleepMode(WIFI_NONE_SLEEP);
  wifiManager.setConfigPortalBlocking(false); wifiManager.setConnectTimeout(5);
  bool reset = resetWifiAtBoot();
  if (reset) wifiManager.resetSettings();
  if (reset || !WiFi.SSID().length()) startPortal();
  else { WiFi.begin(); wifiLostAt = millis(); }
}
void loop() {
  sampleRadioPin();
  receiveRadio();
  serviceSensorTimeouts();
  if (wifiResetPending) {
    wifiResetPending = false; wifiManager.resetSettings(); ESP.restart();
  }
  if (portalActive) {
    wifiManager.process(); portalActive = wifiManager.getConfigPortalActive();
  }
  if (WiFi.status() == WL_CONNECTED) {
    if (!wifiLogged) {
      Serial.printf("[wifi] Connected to %s, IP: %s\n", WiFi.SSID().c_str(),
                    WiFi.localIP().toString().c_str());
      wifiLogged = true;
    }
    wifiLostAt = 0;
    if (!portalActive) startWeb();
  } else if (!portalActive) {
    wifiLogged = false;
    if (!wifiLostAt) wifiLostAt = millis();
    if (millis() - wifiLostAt >= WIFI_PORTAL_AFTER_MS) startPortal();
  } else {
    wifiLogged = false;
  }
  if (webStarted) server.handleClient();
  sampleRadioPin();
  receiveRadio();
  if (!portalActive) serviceMqtt();
  delay(1);
}
