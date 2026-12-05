/* BikeBridge - ESP32-S3 WiFi bridge: STM32 (USART1) -> Firebase Realtime Database -> web/index.html
 *
 * Wiring:  STM32 PA9  (USART1 TX, Nucleo D8) -> ESP32-S3 GPIO18 (RX)
 *          STM32 GND                         -> ESP32-S3 GND
 *
 * What the ESP32 does with each frame:
 *   1. checks it is a complete JSON object (drops partial / noisy lines)
 *   2. keeps only the newest frame and uploads at most once per UPLOAD_MS
 *   3. adds Firebase server time "t", so the web page can tell when the board went offline
 */
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include "secrets.h"   // copy secrets.example.h to secrets.h and fill it in (secrets.h is git-ignored)

constexpr int      STM_RX_PIN = 18;    // <- STM32 PA9
constexpr int      STM_TX_PIN = 17;    // -> STM32 PA10 (not used yet)
constexpr uint32_t UPLOAD_MS  = 1000;  // Firebase upload period

WiFiClientSecure tls;
HTTPClient http;
String rxLine, latest;
uint32_t lastUploadMs = 0;

void setup() {
  Serial.begin(115200);                       // USB log
  Serial1.setRxBufferSize(1024);              // an HTTPS upload blocks ~1 s; keep the UART bytes meanwhile
  Serial1.begin(115200, SERIAL_8N1, STM_RX_PIN, STM_TX_PIN);
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  tls.setInsecure();                          // shortcut: no certificate check, fine for a class demo; pin Google's root CA for real use
  http.setReuse(true);                        // keep the HTTPS connection open between uploads
  Serial.println("BikeBridge: waiting for WiFi and STM32 data");
}

/* collect bytes from the STM32; a full line that looks like a JSON object becomes `latest` */
void readStm32() {
  while (Serial1.available()) {
    char c = Serial1.read();
    if (c == '\n') {
      rxLine.trim();
      if (rxLine.startsWith("{") && rxLine.endsWith("}")) latest = rxLine;
      rxLine = "";
    } else if (rxLine.length() < 200) {       // a line longer than this is garbage and fails the check above
      rxLine += c;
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

void loop() {
  static bool online = false;
  if (!online && WiFi.status() == WL_CONNECTED) {
    online = true;
    Serial.printf("WiFi OK, IP %s\n", WiFi.localIP().toString().c_str());
  }

  readStm32();
  if (latest.length() && WiFi.status() == WL_CONNECTED && millis() - lastUploadMs >= UPLOAD_MS) {
    lastUploadMs = millis();
    upload(latest);
    latest = "";
  }
}
