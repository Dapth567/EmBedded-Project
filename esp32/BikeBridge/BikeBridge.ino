/* BikeBridge - ESP32-S3 WiFi bridge between the STM32 (USART1) and Firebase Realtime Database
 *
 * Wiring:  STM32 PA9  (USART1 TX, Nucleo D8) -> ESP32-S3 GPIO18 (RX)
 *          STM32 PA10 (USART1 RX, Nucleo D2) <- ESP32-S3 GPIO17 (TX)
 *          STM32 GND                         -> ESP32-S3 GND
 *
 * STM32 -> Firebase (telemetry), for web/index.html:
 *   1. checks each line is a complete JSON object (drops partial / noisy lines)
 *   2. telemetry lines (they contain "speed") go to /bike: only the newest, at most once per UPLOAD_MS
 *   3. adds Firebase server time "t", so the web page can tell when the board went offline
 *
 * Firebase -> STM32 (commands):
 *   1. polls /cmd every CMD_POLL_MS; a new command is {"c":"LED RED","id":<any value that changes>}
 *   2. checks the command is one the STM32 understands, with values in range, before sending it
 *   3. the STM32 reply ({"ack":..} or {"err":..}) is written to /ack, so the sender can see the result
 *   Commands typed in the Serial Monitor (115200, Newline) are checked and sent the same way.
 */
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include "secrets.h"   // copy secrets.example.h to secrets.h and fill it in (secrets.h is git-ignored)

constexpr int      STM_RX_PIN  = 18;    // <- STM32 PA9
constexpr int      STM_TX_PIN  = 17;    // -> STM32 PA10
constexpr uint32_t UPLOAD_MS   = 1000;  // Firebase telemetry upload period
constexpr uint32_t CMD_POLL_MS = 1000;  // how often /cmd is checked for a new command

WiFiClientSecure tls;
HTTPClient http;
String rxLine, latest;                  // STM32 line being received, newest telemetry frame
String usbLine;                         // command being typed in the Serial Monitor
String latestReply, replyCmd;           // reply waiting for upload to /ack, and the command it answers
String lastCmdId;                       // id of the last /cmd handled
bool   cmdIdKnown = false;              // false until /cmd has been read once
uint32_t lastUploadMs = 0, lastPollMs = 0, lastWifiLogMs = 0;
volatile uint8_t wifiFailReason = 0;    // last WiFi disconnect reason, set by the WiFi event task

/* WiFi diagnostics: list the 2.4 GHz networks the ESP32 can see and say whether WIFI_SSID is one of them */
void listNetworks() {
  Serial.println("Scanning WiFi...");
  int n = WiFi.scanNetworks();
  bool found = false;
  for (int i = 0; i < n; i++) {
    Serial.printf("  %-32s ch %2ld  %4ld dBm\n", WiFi.SSID(i).c_str(), (long)WiFi.channel(i), (long)WiFi.RSSI(i));
    if (WiFi.SSID(i) == WIFI_SSID) found = true;
  }
  Serial.printf("%d networks found. WIFI_SSID \"%s\" (%u chars): %s\n", n, WIFI_SSID, (unsigned)strlen(WIFI_SSID),
                found ? "FOUND" : "NOT FOUND - check the name exactly, and that it is 2.4 GHz");
  WiFi.scanDelete();

  // check WIFI_PASS without printing it: length, spaces at the ends, non-English characters
  size_t len = strlen(WIFI_PASS);
  bool nonAscii = false;
  for (size_t i = 0; i < len; i++)
    if ((uint8_t)WIFI_PASS[i] < 0x20 || (uint8_t)WIFI_PASS[i] > 0x7E) nonAscii = true;
  bool edgeSpace = len && (WIFI_PASS[0] == ' ' || WIFI_PASS[len - 1] == ' ');
  Serial.printf("WIFI_PASS: %u chars%s%s%s\n", (unsigned)len,
                len < 8 ? ", TOO SHORT (WPA2 needs 8+)" : "",
                edgeSpace ? ", SPACE at start/end" : "",
                nonAscii ? ", NON-ENGLISH character (Thai keyboard?)" : "");
}

const char *wifiStatusText(wl_status_t s) {
  switch (s) {
    case WL_NO_SSID_AVAIL:   return "SSID not found";
    case WL_CONNECT_FAILED:  return "connect failed";
    case WL_CONNECTION_LOST: return "connection lost";
    case WL_DISCONNECTED:    return "disconnected, retrying";
    case WL_IDLE_STATUS:     return "idle";
    default:                 return "other";
  }
}

void setup() {
  Serial.begin(115200);                       // USB log
  Serial1.setRxBufferSize(1024);              // an HTTPS upload blocks ~1 s; keep the UART bytes meanwhile
  Serial1.begin(115200, SERIAL_8N1, STM_RX_PIN, STM_TX_PIN);
  WiFi.mode(WIFI_STA);
  WiFi.onEvent([](WiFiEvent_t, WiFiEventInfo_t info) { wifiFailReason = info.wifi_sta_disconnected.reason; },
               ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
  delay(1500);                                // give the USB Serial Monitor time to reconnect after reset
  listNetworks();
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  WiFi.setTxPower(WIFI_POWER_8_5dBm);         // lower TX power: avoids brown-out / failed joins on many ESP32-S3 boards
  tls.setInsecure();                          // shortcut: no certificate check, fine for a class demo; pin Google's root CA for real use
  http.setReuse(true);                        // keep the HTTPS connection open between requests
  Serial.println("BikeBridge: waiting for WiFi and STM32 data");
}

/* escape a string so it can be put inside "..." in JSON */
String jsonEscape(const String &s) {
  String out;
  for (unsigned i = 0; i < s.length(); i++) {
    char c = s[i];
    if (c == '"' || c == '\\') out += '\\';
    if (c >= 0x20) out += c;                  // drop control characters
  }
  return out;
}

/* read one field from a flat JSON object such as {"c":"LED RED","id":1765000000000}
 * returns the text of the value without quotes, or "" if the field is missing */
String jsonField(const String &json, const char *key) {
  String k = String("\"") + key + "\":";
  int i = json.indexOf(k);
  if (i < 0) return "";
  i += k.length();
  while (i < (int)json.length() && json[i] == ' ') i++;
  if (i < (int)json.length() && json[i] == '"') {           // string value
    int end = json.indexOf('"', i + 1);
    return end < 0 ? "" : json.substring(i + 1, end);
  }
  int end = i;                                              // number / true / false
  while (end < (int)json.length() && json[end] != ',' && json[end] != '}') end++;
  String v = json.substring(i, end);
  v.trim();
  return v;
}

/* ESP32-side check: only commands the STM32 understands, with values in range.
 * Returns the cleaned command (upper case, one space) or "" if it is rejected. */
String checkCommand(String cmd) {
  cmd.trim();
  cmd.toUpperCase();
  int sp = cmd.indexOf(' ');
  String name = sp < 0 ? cmd : cmd.substring(0, sp);
  String arg  = sp < 0 ? "" : cmd.substring(sp + 1);
  arg.trim();

  if ((name == "PING" || name == "RESET") && arg.length() == 0)
    return name;
  if (name == "LED" && (arg == "AUTO" || arg == "RED" || arg == "GREEN" || arg == "OFF"))
    return name + " " + arg;
  if (name == "LIMIT" || name == "WHEEL") {
    if (arg.length() == 0 || arg.length() > 2) return "";
    for (unsigned i = 0; i < arg.length(); i++)
      if (!isDigit(arg[i])) return "";
    int v  = arg.toInt();
    int lo = (name == "LIMIT") ? 5 : 1;
    int hi = (name == "LIMIT") ? 99 : 5;
    if (v >= lo && v <= hi) return name + " " + String(v);
  }
  return "";
}

/* check a command and send it to the STM32 (one line ending in '\n') */
void sendCommand(const String &raw, const char *source) {
  String cmd = checkCommand(raw);
  if (cmd.length() == 0) {
    Serial.printf("CMD rejected (%s): %s\n", source, raw.c_str());
    latestReply = "{\"err\":\"rejected by ESP32\"}";      // reported in /ack like an STM32 reply
    replyCmd    = raw;
    return;
  }
  Serial1.print(cmd);
  Serial1.print('\n');
  replyCmd = cmd;
  Serial.printf("CMD -> STM32 (%s): %s\n", source, cmd.c_str());
}

/* collect bytes from the STM32 and sort complete JSON lines:
 * telemetry (has "speed") becomes `latest`, anything else is a command reply */
void readStm32() {
  while (Serial1.available()) {
    char c = Serial1.read();
    if (c == '\n') {
      rxLine.trim();
      if (rxLine.startsWith("{") && rxLine.endsWith("}")) {
        if (rxLine.indexOf("\"speed\"") >= 0) {
          latest = rxLine;
        } else {                              // {"ack":...} or {"err":...}
          Serial.printf("STM32 reply: %s\n", rxLine.c_str());
          latestReply = rxLine;
        }
      }
      rxLine = "";
    } else if (rxLine.length() < 200) {       // a line longer than this is garbage and fails the check above
      rxLine += c;
    }
  }
}

/* commands typed in the Serial Monitor (line ending: Newline) */
void readUsb() {
  while (Serial.available()) {
    char c = Serial.read();
    if (c == '\n' || c == '\r') {
      if (usbLine.length()) sendCommand(usbLine, "usb");
      usbLine = "";
    } else if (usbLine.length() < 40) {
      usbLine += c;
    }
  }
}

void upload(String json) {
  json.remove(json.length() - 1);             // drop the closing } to append the server timestamp
  json += ",\"t\":{\".sv\":\"timestamp\"}}";
  // print=silent: Firebase answers 204 without echoing the data back, which halves the free-plan download quota we use
  http.begin(tls, String(DB_URL) + "/bike.json?print=silent&auth=" + DB_SECRET);
  http.addHeader("Content-Type", "application/json");
  int code = http.PUT(json);
  http.end();
  Serial.printf("PUT %d  %s\n", code, json.c_str());  // 204 = OK, 401 = wrong DB_SECRET, <0 = network error
}

/* write the last command and its reply to /ack, e.g.
 * {"cmd":"LED RED","reply":{"ack":"LED","mode":"RED","led":"RED"},"t":1765000000000} */
void uploadReply() {
  String json = "{\"cmd\":\"" + jsonEscape(replyCmd) + "\",\"reply\":" + latestReply +
                ",\"t\":{\".sv\":\"timestamp\"}}";
  http.begin(tls, String(DB_URL) + "/ack.json?print=silent&auth=" + DB_SECRET);
  http.addHeader("Content-Type", "application/json");
  int code = http.PUT(json);
  http.end();
  Serial.printf("PUT /ack %d  %s\n", code, json.c_str());
}

/* read /cmd; send it to the STM32 if its id is new */
void pollCommand() {
  http.begin(tls, String(DB_URL) + "/cmd.json?auth=" + DB_SECRET);
  int code = http.GET();
  String body = (code == 200) ? http.getString() : "";
  http.end();
  if (code != 200) {
    Serial.printf("GET /cmd %d\n", code);
    return;
  }

  String id = jsonField(body, "id");          // body is "null" when there is no command
  if (!cmdIdKnown) {                          // first read after boot: don't replay an old command
    lastCmdId  = id;
    cmdIdKnown = true;
    return;
  }
  if (id.length() && id != lastCmdId) {
    lastCmdId = id;
    sendCommand(jsonField(body, "c"), "firebase");
  }
}

void loop() {
  static bool online = false;
  wl_status_t st = WiFi.status();
  if (!online && st == WL_CONNECTED) {
    online = true;
    Serial.printf("WiFi OK, IP %s\n", WiFi.localIP().toString().c_str());
  } else if (st != WL_CONNECTED) {
    online = false;
    if (millis() - lastWifiLogMs >= 5000) {   // every 5 s while offline: say why
      lastWifiLogMs = millis();
      uint8_t r = wifiFailReason;
      Serial.printf("WiFi: %s, last reason %u (%s)\n", wifiStatusText(st), r,
                    r ? WiFi.disconnectReasonName((wifi_err_reason_t)r) : "-");
    }
  }

  readStm32();
  readUsb();

  bool wifi = (WiFi.status() == WL_CONNECTED);
  if (latestReply.length()) {
    if (wifi) uploadReply();
    latestReply = "";
  }
  if (latest.length() && wifi && millis() - lastUploadMs >= UPLOAD_MS) {
    lastUploadMs = millis();
    upload(latest);
    latest = "";
  }
  if (wifi && millis() - lastPollMs >= CMD_POLL_MS) {
    lastPollMs = millis();
    pollCommand();
  }
}
