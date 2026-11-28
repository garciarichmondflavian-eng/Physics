// ESP8266 SMS gateway (IPROG SMS) + phone-number API
//
// 1) Receives "SMS:<text>" lines from the Arduino Nano over serial, sends them
//    through the IPROG SMS API, and replies "ACK:OK" or "ACK:ERR".
// 2) Exposes a small JSON API (with CORS) so the separate Flood Alert web app
//    (flood-alert-app/) can save phone numbers and send a test SMS.
//    Numbers are saved in flash and survive power-off.
//
// Flash this to the ESP8266 board (NodeMCU / Wemos D1 mini), NOT the Nano.
// The app connects to http://<ESP IP shown in Serial Monitor> or http://floodalert.local

#include <Arduino.h>
#include <ESP8266WiFi.h>
#include <ESP8266HTTPClient.h>
#include <ESP8266WebServer.h>
#include <ESP8266mDNS.h>
#include <WiFiClientSecure.h>
#include <SoftwareSerial.h>
#include <EEPROM.h>
#include "secrets.private_keys.h"

const char *URL_SINGLE = "https://www.iprogsms.com/api/v1/sms_messages";
const char *URL_BULK   = "https://www.iprogsms.com/api/v1/sms_messages/send_bulk";

const uint8_t  SEND_RETRIES = 3;
const uint16_t LINE_MAX     = 160;
const uint16_t HTTP_TIMEOUT = 10000;                  // ms

// Saved phone numbers (flash/EEPROM)
const uint16_t EEPROM_SIZE  = 64;
const uint8_t  EEPROM_MAGIC = 0xA5;
const uint8_t  MAX_NUMBERS  = 3;                      // keep the SMS bill small

SoftwareSerial link(D5, D6);                          // RX, TX
ESP8266WebServer server(80);

String subscribers;                                   // "09171234567,09181234567"
String lastSmsStatus = "No SMS sent yet";

// One-time code used to verify a phone number before it is saved
const unsigned long OTP_TTL_MS      = 5UL * 60UL * 1000UL;   // code valid for 5 minutes
const unsigned long OTP_COOLDOWN_MS = 30UL * 1000UL;         // min gap between resends
const uint8_t       OTP_MAX_TRIES   = 5;
String        otpPhone;
String        otpCode;
unsigned long otpIssuedAt = 0;
uint8_t       otpTries    = 0;

// Result of one send attempt
enum SendResult { SEND_OK, SEND_RETRY, SEND_FATAL };

// ------------------------- Saved phone numbers -------------------------
void loadSubscribers() {
  subscribers = "";
  if (EEPROM.read(0) != EEPROM_MAGIC) return;
  uint8_t len = EEPROM.read(1);
  if (len > EEPROM_SIZE - 2) return;
  for (uint8_t i = 0; i < len; i++) subscribers += (char)EEPROM.read(2 + i);
}

void saveSubscribers() {
  EEPROM.write(0, EEPROM_MAGIC);
  EEPROM.write(1, (uint8_t)subscribers.length());
  for (uint16_t i = 0; i < subscribers.length(); i++) EEPROM.write(2 + i, subscribers[i]);
  EEPROM.commit();
}

uint8_t subscriberCount() {
  if (subscribers.length() == 0) return 0;
  uint8_t n = 1;
  for (size_t i = 0; i < subscribers.length(); i++) if (subscribers[i] == ',') n++;
  return n;
}

String subscriberAt(uint8_t idx) {
  uint8_t cur = 0;
  int start = 0;
  for (size_t i = 0; i <= subscribers.length(); i++) {
    if (i == subscribers.length() || subscribers[i] == ',') {
      if (cur == idx) return subscribers.substring(start, i);
      cur++;
      start = i + 1;
    }
  }
  return "";
}

// Accepts 09XXXXXXXXX, +639XXXXXXXXX, 639XXXXXXXXX. Returns 09XXXXXXXXX or "" if invalid.
String normalizePhone(const String &raw) {
  String d;
  for (size_t i = 0; i < raw.length(); i++) if (isdigit((unsigned char)raw[i])) d += raw[i];
  if (d.length() == 12 && d.startsWith("639")) d = "0" + d.substring(2);
  if (d.length() == 11 && d.startsWith("09")) return d;
  return "";
}

// Who gets the alert: saved numbers, or the default PHONE_NUMS if the list is empty
String recipients() {
  return subscribers.length() ? subscribers : String(PHONE_NUMS);
}

// ------------------------------ SMS sending ----------------------------
String urlEncode(const String &s) {
  String out;
  const char *hex = "0123456789ABCDEF";
  for (size_t i = 0; i < s.length(); i++) {
    char c = s[i];
    if (isalnum((unsigned char)c) || c == '-' || c == '_' || c == '.' || c == '~') {
      out += c;
    } else {
      out += '%';
      out += hex[(c >> 4) & 0x0F];
      out += hex[c & 0x0F];
    }
  }
  return out;
}

void connectWifi() {
  if (WiFi.status() == WL_CONNECTED) return;
  Serial.print(F("Connecting WiFi"));
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  unsigned long t0 = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < 20000UL) {
    delay(500);
    Serial.print('.');
  }
  if (WiFi.status() == WL_CONNECTED) {
    Serial.print(F(" connected, IP: "));
    Serial.println(WiFi.localIP());
  } else {
    Serial.println(F(" failed"));
  }
}

// One attempt to send the SMS through IPROG SMS.
SendResult postSms(const String &message, const String &to = "") {
  connectWifi();
  if (WiFi.status() != WL_CONNECTED) return SEND_RETRY;

  String nums = to.length() ? to : recipients();
  // Several comma-separated numbers -> bulk endpoint, otherwise single endpoint
  bool bulk = nums.indexOf(',') >= 0;
  const char *url = bulk ? URL_BULK : URL_SINGLE;

  WiFiClientSecure client;
  client.setInsecure();                               // skips certificate check; fine for a prototype
  client.setBufferSizes(512, 512);                    // saves RAM on the ESP8266
  HTTPClient http;
  http.setTimeout(HTTP_TIMEOUT);
  if (!http.begin(client, url)) return SEND_RETRY;
  http.addHeader("Content-Type", "application/x-www-form-urlencoded");

  String body = "api_token=" + urlEncode(API_TOKEN) +
                "&phone_number=" + urlEncode(nums) +
                "&message=" + urlEncode(message);

  int code = http.POST(body);
  String resp = (code > 0) ? http.getString() : String();
  http.end();

  Serial.printf("HTTP %d\n", code);
  Serial.println(resp);

  if (code <= 0 || code >= 500) return SEND_RETRY;    // network problem or server error

  // IPROG SMS answers {"status":200,"message":"...queued...","message_id":"iSms-..."}
  // Errors look like {"status":500,"message":"Invalid Token"}
  resp.replace(" ", "");
  resp.replace("\n", "");
  resp.replace("\r", "");
  if (code == 200 && resp.indexOf("\"status\":200") >= 0) return SEND_OK;

  return SEND_FATAL;                                  // rejected by the API; retrying won't help
}

bool sendWithRetry(const String &message, const String &to = "") {
  bool ok = false;
  for (uint8_t i = 0; i < SEND_RETRIES && !ok; i++) {
    SendResult r = postSms(message, to);
    if (r == SEND_OK) { ok = true; break; }
    if (r == SEND_FATAL) break;
    delay(2000);
  }
  lastSmsStatus = ok ? F("Last SMS: sent") : F("Last SMS: FAILED (check Wi-Fi / SMS credits / token)");
  return ok;
}

// ------------------------------ JSON API -------------------------------
// The web app lives in a separate folder (flood-alert-app/) and talks to these routes.
// All routes send CORS headers so the app can be opened from any file/host.

void cors() {
  server.sendHeader("Access-Control-Allow-Origin", "*");
  server.sendHeader("Access-Control-Allow-Methods", "GET, POST, OPTIONS");
  server.sendHeader("Access-Control-Allow-Headers", "Content-Type");
}

void sendJson(int code, const String &json) {
  cors();
  server.send(code, "application/json", json);
}

String statusJson() {
  String j = "{\"numbers\":[";
  for (uint8_t i = 0; i < subscriberCount(); i++) {
    if (i) j += ',';
    j += '"' + subscriberAt(i) + '"';
  }
  j += "],\"max\":";
  j += MAX_NUMBERS;
  j += ",\"usingDefault\":";
  j += (subscriberCount() == 0) ? "true" : "false";
  j += ",\"lastSms\":\"";
  j += lastSmsStatus;
  j += "\",\"rssi\":";
  j += WiFi.RSSI();
  j += ",\"uptimeSec\":";
  j += millis() / 1000UL;
  j += "}";
  return j;
}

void handleStatus() { sendJson(200, statusJson()); }

void handleRemove() {
  int idx = server.arg("n").toInt();
  String out;
  for (uint8_t i = 0; i < subscriberCount(); i++) {
    if (i == idx) continue;
    if (out.length()) out += ',';
    out += subscriberAt(i);
  }
  subscribers = out;
  saveSubscribers();
  sendJson(200, "{\"ok\":true}");
}

// POST /api/otp/send  phone=09...  -> texts a 6-digit code to that number
void handleOtpSend() {
  String p = normalizePhone(server.arg("phone"));
  if (p.length() == 0) { sendJson(400, "{\"ok\":false,\"error\":\"bad\"}"); return; }
  if (otpCode.length() && p == otpPhone && millis() - otpIssuedAt < OTP_COOLDOWN_MS) {
    sendJson(429, "{\"ok\":false,\"error\":\"wait\"}"); return;
  }
  otpCode  = String(100000UL + (ESP.random() % 900000UL));   // hardware RNG
  otpPhone = p;
  otpIssuedAt = millis();
  otpTries = 0;
  bool ok = sendWithRetry("Flood Alert code: " + otpCode + ". It expires in 5 minutes. Do not share it.", p);
  if (!ok) otpCode = "";
  sendJson(ok ? 200 : 502, ok ? "{\"ok\":true}" : "{\"ok\":false,\"error\":\"send\"}");
}

// POST /api/otp/verify  phone=09...&code=123456  -> saves the number if the code matches
void handleOtpVerify() {
  String p = normalizePhone(server.arg("phone"));
  if (!otpCode.length() || p != otpPhone) { sendJson(400, "{\"ok\":false,\"error\":\"nootp\"}"); return; }
  if (millis() - otpIssuedAt > OTP_TTL_MS || otpTries >= OTP_MAX_TRIES) {
    otpCode = "";
    sendJson(410, "{\"ok\":false,\"error\":\"expired\"}"); return;
  }
  if (server.arg("code") != otpCode) {
    otpTries++;
    sendJson(401, "{\"ok\":false,\"error\":\"wrong\"}"); return;
  }
  otpCode = "";
  bool known = false;
  for (uint8_t i = 0; i < subscriberCount(); i++) if (subscriberAt(i) == p) known = true;
  if (!known) {
    if (subscriberCount() >= MAX_NUMBERS) { sendJson(409, "{\"ok\":false,\"error\":\"full\"}"); return; }
    if (subscribers.length()) subscribers += ',';
    subscribers += p;
    saveSubscribers();
  }
  sendJson(200, "{\"ok\":true}");
}

// POST /api/test  phone=09...  -> thank-you text to that (already linked) number only
void handleTest() {
  String p = normalizePhone(server.arg("phone"));
  bool linked = false;
  for (uint8_t i = 0; i < subscriberCount(); i++) if (subscriberAt(i) == p) linked = true;
  if (!linked) { sendJson(400, "{\"ok\":false,\"error\":\"nonum\"}"); return; }
  bool ok = sendWithRetry("Thanks for trying our Flood Alert system! We'll text you when the water level near you gets critical, so you can get to safety early. Stay safe! - PHY G3", p);
  sendJson(ok ? 200 : 502, ok ? "{\"ok\":true}" : "{\"ok\":false,\"error\":\"send\"}");
}

void handleNotFound() {
  if (server.method() == HTTP_OPTIONS) {        // CORS preflight
    cors();
    server.send(204);
    return;
  }
  sendJson(404, "{\"ok\":false,\"error\":\"not_found\"}");
}

void handleRoot() {
  cors();
  server.send(200, "text/plain", "Flood Alert SMS gateway is running. Open the flood-alert-app web app and connect to this address.");
}

// -------------------------------- Setup --------------------------------
void setup() {
  Serial.begin(115200);
  link.begin(9600);
  EEPROM.begin(EEPROM_SIZE);
  loadSubscribers();
  connectWifi();

  if (MDNS.begin("floodalert")) MDNS.addService("http", "tcp", 80);

  server.on("/", HTTP_GET, handleRoot);
  server.on("/api/status", HTTP_GET, handleStatus);
  server.on("/api/otp/send", HTTP_POST, handleOtpSend);
  server.on("/api/otp/verify", HTTP_POST, handleOtpVerify);
  server.on("/api/remove", HTTP_POST, handleRemove);
  server.on("/api/test", HTTP_POST, handleTest);
  server.onNotFound(handleNotFound);
  server.begin();
  Serial.println(F("API ready: connect the web app to the IP above, or floodalert.local"));
}

// --------------------------------- Loop --------------------------------
void loop() {
  static String line;

  server.handleClient();
  MDNS.update();

  while (link.available()) {
    char c = link.read();
    if (c == '\n' || c == '\r') {
      if (line.startsWith("SMS:")) {
        String msg = line.substring(4);
        msg.trim();
        Serial.println("Sending: " + msg);
        link.println(sendWithRetry(msg) ? F("ACK:OK") : F("ACK:ERR"));
      }
      line = "";
    } else if (line.length() < LINE_MAX) {
      line += c;
    }
  }

  if (WiFi.status() != WL_CONNECTED) connectWifi();
}
