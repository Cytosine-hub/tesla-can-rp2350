// SPDX-License-Identifier: GPL-3.0-or-later
#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>
#include <Preferences.h>
#include "esp_system.h"
#include "tesla_port/model.hpp"
#include "dashboard.hpp"

using namespace tesla_port;
static HardwareSerial bridge(1);
static WebServer server(80);
static Decoder decoder;
static Status latest;
static bool statusSeen = false;
static uint32_t statusAt = 0, sequence = 0, frameCount = 0, frameWrite = 0;
static uint16_t pendingSequence = 0;
static bool waiting = false, acknowledged = false;
static ResultCode responseCode = ResultCode::Invalid;
static CanFrame frames[32];
static String ssid;
static String apPassword;
static bool apReady = false, consoleConnected = false;
static void printConnectionInfo() {
  Serial.printf("\nTesla CAN port 0.1.0\nSSID: %s\nPassword: %s\nURL: http://192.168.4.1\n", ssid.c_str(), apPassword.c_str());
}

static void receive() {
  Packet packet;
  for (unsigned budget = 0; budget < 4096 && bridge.available(); ++budget) {
    if (!decoder.feed(uint8_t(bridge.read()), packet)) continue;
    if (packet.type == PacketType::Status) {
      Status decoded;
      if (!readStatus(packet, decoded)) continue;
      if (statusSeen && decoded.bootId != latest.bootId) { frameCount = frameWrite = 0; }
      latest = decoded; statusSeen = true; statusAt = millis();
    } else if (packet.type == PacketType::Result && packet.size == 1 &&
               packet.payload[0] <= uint8_t(ResultCode::TxQueueFull) &&
               waiting && packet.sequence == pendingSequence) {
      responseCode = ResultCode(packet.payload[0]); acknowledged = true;
    } else if (packet.type == PacketType::Frame && packet.size == 19) {
      CanFrame frame; frame.bus = packet.payload[0]; frame.dlc = packet.payload[1];
      frame.flags = packet.payload[2]; frame.id = get32(packet.payload + 3);
      frame.timestampMs = get32(packet.payload + 7); std::memcpy(frame.data, packet.payload + 11, 8);
      if (!validFrame(frame)) continue;
      frames[frameWrite++ % 32] = frame; if (frameCount < 32) ++frameCount;
    }
  }
}
static bool linked() { return statusSeen && uint32_t(millis() - statusAt) <= kStaleMs; }
static bool send(const Command& command, uint16_t seq) {
  const auto packet = commandPacket(seq, command);
  uint8_t wire[kWireCapacity]; const size_t length = encodePacket(packet, wire, sizeof(wire));
  // With only bounded commands, never block on a congested or faulty UART.
  return length && bridge.availableForWrite() >= int(length) && bridge.write(wire, length) == length;
}
static bool transact(const Command& command) {
  pendingSequence = uint16_t(++sequence); acknowledged = false; waiting = true;
  if (!send(command, pendingSequence)) { waiting = false; return false; }
  const uint32_t started = millis();
  while (!acknowledged && uint32_t(millis() - started) < 350) { receive(); delay(1); }
  waiting = false; return acknowledged;
}
static bool parseNumber(const String& value, uint32_t& out) {
  if (value.isEmpty() || value.length() > 10) return false;
  uint64_t number = 0;
  for (size_t i = 0; i < value.length(); ++i) {
    if (value[i] < '0' || value[i] > '9') return false;
    number = number * 10 + unsigned(value[i] - '0');
    if (number > 0xffffffffull) return false;
  }
  out = uint32_t(number); return true;
}
static String statusJson() {
  String json; json.reserve(2300);
  json = "{\"simulation\":false,\"linked\":"; json += linked() ? "true" : "false";
  json += ",\"ssid\":\"" + ssid + "\",\"version\":\"0.1.0\",\"status_age_ms\":";
  json += statusSeen ? String(uint32_t(millis() - statusAt)) : "null";
  json += ",\"boot_id\":" + String(latest.bootId) + ",\"uptime_ms\":" + String(latest.uptimeMs);
  json += ",\"bench_jumper\":"; json += latest.benchJumper ? "true" : "false";
  json += ",\"capture\":"; json += latest.capture ? "true" : "false";
  json += ",\"profile\":" + String(uint8_t(latest.profile));
  json += ",\"ap_valid\":"; json += latest.apValid ? "true" : "false";
  json += ",\"speed_valid\":"; json += latest.speedValid ? "true" : "false";
  json += ",\"ap_state\":" + String(latest.apState) + ",\"hands_on\":" + String(latest.handsOnState);
  json += ",\"noa_phase\":" + String(latest.noaPhase) + ",\"speed_kph\":" + String(latest.speedKphX100 / 100.0f, 2);
  json += ",\"link_errors\":" + String(latest.linkErrors) + ",\"stream_dropped\":" + String(latest.streamDropped);
  json += ",\"c3_link_errors\":" + String(decoder.counters.crcErrors + decoder.counters.malformed + decoder.counters.overflow);
  json += ",\"buses\":[";
  for (uint8_t b = 0; b < 3; ++b) {
    if (b) json += ',';
    const auto& s = latest.buses[b];
    json += "{\"index\":" + String(b) + ",\"mode\":" + String(uint8_t(s.mode));
    json += ",\"bitrate\":" + String(s.bitrate) + ",\"rx\":" + String(s.rx) + ",\"tx\":" + String(s.tx);
    json += ",\"errors\":" + String(s.errors) + ",\"dropped\":" + String(s.dropped);
    json += ",\"last_rx_age_ms\":"; json += s.lastRxAgeMs == kUnknownAge ? "null" : String(s.lastRxAgeMs);
    json += ",\"last_id\":" + String(s.lastId) + ",\"epoch\":" + String(s.epoch) + '}';
  }
  return json + "]}";
}
static String framesJson() {
  String json = "[";
  for (uint32_t i = 0; i < frameCount; ++i) {
    if (i) json += ',';
    const auto& f = frames[(frameWrite - frameCount + i) % 32];
    json += "{\"bus\":" + String(f.bus) + ",\"id\":" + String(f.id);
    json += ",\"dlc\":" + String(f.dlc) + ",\"flags\":" + String(f.flags);
    json += ",\"timestamp_ms\":" + String(f.timestampMs) + ",\"data\":\"";
    char hex[3];
    for (unsigned j = 0; j < f.dlc; ++j) { snprintf(hex, sizeof(hex), "%02X", f.data[j]); json += hex; }
    json += "\"}";
  }
  return json + ']';
}
static void configureHttp() {
  const char* headers[] = {"Origin"}; server.collectHeaders(headers, 1);
  server.on("/", HTTP_GET, [] {
    server.sendHeader("Content-Encoding", "gzip"); server.sendHeader("Cache-Control", "no-store");
    server.send_P(200, "text/html; charset=utf-8", reinterpret_cast<const char*>(dashboard_gz), sizeof(dashboard_gz));
  });
  server.on("/api/status", HTTP_GET, [] { server.sendHeader("Cache-Control", "no-store"); server.send(200, "application/json", statusJson()); });
  server.on("/api/frames", HTTP_GET, [] { server.send(200, "application/json", framesJson()); });
  server.on("/api/command", HTTP_POST, [] {
    // Web UI is served only at this local AP address. Reject cross-origin and
    // DNS-rebinding form submissions; CLI clients may omit Origin.
    if (server.hostHeader() != "192.168.4.1" ||
        (server.hasHeader("Origin") && server.header("Origin") != "http://192.168.4.1")) {
      server.send(403, "application/json", "{\"error\":\"origin\"}"); return;
    }
    if (!linked()) { server.send(503, "application/json", "{\"error\":\"rp2350_offline\"}"); return; }
    uint32_t op = 0, bus = 0, argument = 0;
    if (!parseNumber(server.arg("op"), op) || !parseNumber(server.arg("bus"), bus) ||
        !parseNumber(server.arg("argument"), argument) || op > 255 || bus > 255) {
      server.send(400, "application/json", "{\"error\":\"invalid_argument\"}"); return;
    }
    Command command{Operation(op), uint8_t(bus), argument}, checked;
    if (!readCommand(commandPacket(0, command), checked)) {
      server.send(400, "application/json", "{\"error\":\"invalid_command\"}"); return;
    }
    if (!transact(command)) { server.send(504, "application/json", "{\"error\":\"rp2350_timeout\"}"); return; }
    String body = "{\"ok\":"; body += responseCode == ResultCode::Ok ? "true" : "false";
    body += ",\"code\":" + String(uint8_t(responseCode)) + '}';
    server.send(responseCode == ResultCode::Ok ? 200 : 409, "application/json", body);
  });
  server.onNotFound([] { server.send(404, "text/plain", "Not found"); });
  server.begin();
}
void setup() {
  Serial.begin(115200);
  bridge.setRxBufferSize(8192);
  bridge.begin(921600, SERIAL_8N1, PORT_C3_UART_RX, PORT_C3_UART_TX);
  const uint64_t mac = ESP.getEfuseMac(); char suffix[7]; snprintf(suffix, sizeof(suffix), "%06X", unsigned(mac & 0xffffffu));
  ssid = String("TeslaPort-") + suffix;
  Preferences preferences; preferences.begin("tesla-port", false);
  String password = preferences.getString("ap-pass", "");
  if (password.length() < 12) {
    char generated[17]; snprintf(generated, sizeof(generated), "%08lX%08lX", (unsigned long)esp_random(), (unsigned long)esp_random());
    password = generated;
    if (!preferences.putString("ap-pass", password)) { Serial.println("AP credential persistence failed; retry after reboot"); return; }
  }
  preferences.end();
  WiFi.mode(WIFI_AP);
  const IPAddress address(192,168,4,1);
  if (!WiFi.softAPConfig(address, address, IPAddress(255,255,255,0)) || !WiFi.softAP(ssid.c_str(), password.c_str())) {
    Serial.println("WiFi AP failed"); return;
  }
  apPassword = password; apReady = true;
  configureHttp();
}
void loop() {
  // Credentials remain discoverable when the USB console is opened after boot.
  if (apReady && Serial && !consoleConnected) printConnectionInfo();
  consoleConnected = bool(Serial);
  receive(); server.handleClient(); receive();
  // Status is pushed by RP2350. A slow/disconnected browser never changes CAN
  // operation. No reconnect action silently restores Bench mode or sends CAN.
  delay(1);
}
