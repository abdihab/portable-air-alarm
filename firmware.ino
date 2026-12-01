#include <Arduino.h>
#include <Wire.h>
#include <WiFi.h>
#include <WebServer.h>
#include <Preferences.h>

// Classroom prototype for students, occupants and safety staff: not a certified
// alarm, hazard assessment or evacuation system; it cannot detect every gas.
// Do not test with smoke, fuel or hazardous gases. Use simulation instead.
// Validate supply rails, USB-C budget, charger/battery configuration and driver
// load before powering. Audible output is not established. Wi-Fi and sensing
// affect battery life; runtime, tamper resistance and durability are unverified.
// Inspect wiring and sensor operation regularly; long-term calibration requires
// separate validation. This device is unsuitable for hazardous environments.
//
// Set unique credentials before uploading. HTTP Basic authentication is not
// encrypted; use only on an isolated classroom network, not for deployment.
const char *AP_PASSWORD = "••••••••";
const char *WEB_USER = "teacher";
const char *WEB_PASSWORD = "••••••••";

WebServer server(80);
Preferences prefs;
const uint8_t ADDRESS = 0x59, DRIVER = 25;
const unsigned WARM_SECONDS = 60, HISTORY_SIZE = 60;
uint16_t vocLimit = 20000, noxLimit = 10000;
uint16_t voc = 0, nox = 0;
bool valid = false, simulated = false, pending = false;
bool pendingConditioning = false, settingsWritable = false;
uint32_t nextSample = 0, commandTime = 0, lastSave = 0, token;
unsigned goodSeconds = 0;
String statusText = "Starting";
struct Entry {
  uint32_t seconds;
  uint16_t voc, nox;
  bool simulation, valid;
};
Entry history[HISTORY_SIZE];
unsigned head = 0, count = 0;

uint8_t crc(const uint8_t *p) {
  uint8_t c = 0xff;
  for (int i = 0; i < 2; ++i) {
    c ^= p[i];
    for (int b = 0; b < 8; ++b)
      c = (c & 0x80) ? (uint8_t)((c << 1) ^ 0x31) : (uint8_t)(c << 1);
  }
  return c;
}

bool sendMeasurement(bool conditioning) {
  // Datasheet defaults: 50% RH = 0x8000, 25 C = 0x6666.
  uint8_t data[] = {0x26, (uint8_t)(conditioning ? 0x12 : 0x19),
                    0x80, 0x00, 0, 0x66, 0x66, 0};
  data[4] = crc(data + 2);
  data[7] = crc(data + 5);
  Wire.beginTransmission(ADDRESS);
  Wire.write(data, sizeof(data));
  return Wire.endTransmission() == 0;
}

void record(bool ok, uint16_t v, uint16_t n, bool sim) {
  history[head] = {millis() / 1000, v, n, sim, ok};
  head = (head + 1) % HISTORY_SIZE;
  if (count < HISTORY_SIZE) ++count;
}

void updateDriver() {
  // Raw signals typically decrease as the corresponding response increases.
  // These raw thresholds are arbitrary demonstrations, not gas concentrations.
  bool alarm = valid && (voc <= vocLimit || nox <= noxLimit);
  digitalWrite(DRIVER, alarm ? HIGH : LOW);
}

void fault(const char *message) {
  valid = false;
  goodSeconds = 0;
  statusText = message;
  if (!simulated) {
    record(false, 0, 0, false);
    updateDriver();
  }
}

bool auth() {
  if (server.authenticate(WEB_USER, WEB_PASSWORD)) return true;
  server.requestAuthentication();
  return false;
}

bool number(const String &s, uint16_t &out) {
  if (!s.length() || s.length() > 5) return false;
  uint32_t v = 0;
  for (unsigned i = 0; i < s.length(); ++i) {
    if (s[i] < '0' || s[i] > '9') return false;
    v = v * 10 + s[i] - '0';
  }
  if (v < 1 || v > 65534) return false;
  out = v;
  return true;
}

bool csrf() {
  return server.hasArg("token") && server.arg("token") == String(token, HEX);
}

void page() {
  if (!auth()) return;
  String s;
  s.reserve(9000);
  s += "<!doctype html><meta name='viewport' content='width=device-width'>"
       "<title>Air classroom prototype</title><h1>Air classroom prototype</h1>"
       "<p><b>NOT a safety alarm.</b> No smoke, CO or particulate measurement. "
       "Do not use for hazard or evacuation decisions. No audible alarm assured.</p>"
       "<p>Mode: <b>";
  s += simulated ? "SIMULATED - NOT SENSOR DATA" : "REAL SGP41 RAW SIGNALS";
  s += "</b><br>Sensor status: " + statusText;
  s += "<br>Compensation: fixed defaults 25 C and 50% RH, not measured.";
  s += "<br>Displayed values: ";
  if (valid) {
    s += "VOC raw " + String(voc) + ", NOx raw " + String(nox);
    s += "<br>Driver IO25: ";
    s += (voc <= vocLimit || nox <= noxLimit) ? "ON" : "OFF";
  } else {
    s += "invalid or warming up; driver OFF";
  }
  s += "</p><p>Raw ticks, not concentrations or standardized indices. Lower "
       "values trigger these arbitrary demonstration thresholds; behavior and "
       "cross-sensitivity depend on conditions. Faults do not trigger the driver.</p>";
  s += "<form method='post' action='/settings'>"
       "<input type='hidden' name='token' value='" + String(token, HEX) + "'>"
       "VOC raw threshold: <input name='voc' type='number' min='1' max='65534' value='" +
       String(vocLimit) + "'><br>NOx raw threshold: <input name='nox' type='number' min='1' max='65534' value='" +
       String(noxLimit) + "'><br><button>Save thresholds</button></form>";
  s += "<form method='post' action='/mode'><input type='hidden' name='token' value='" +
       String(token, HEX) + "'><button name='sim' value='" +
       String(simulated ? "0" : "1") + "'>";
  s += simulated ? "Return to real sensor" : "Start synthetic demonstration";
  s += "</button></form><h2>Last 60 samples (RAM only)</h2>"
       "<table><tr><th>Uptime s</th><th>Source</th><th>VOC raw</th><th>NOx raw</th></tr>";
  for (unsigned i = 0; i < count; ++i) {
    Entry &e = history[(head + HISTORY_SIZE - count + i) % HISTORY_SIZE];
    s += "<tr><td>" + String(e.seconds) + "</td><td>";
    s += e.simulation ? "SIMULATED" : "sensor";
    s += "</td><td>";
    s += e.valid ? String(e.voc) : "invalid";
    s += "</td><td>";
    s += e.valid ? String(e.nox) : "invalid";
    s += "</td></tr>";
  }
  s += "</table><p>Refresh for current data. Inspect and maintain the prototype "
       "regularly; readings are not calibrated safety decisions.</p>";
  server.sendHeader("Cache-Control", "no-store");
  server.send(200, "text/html", s);
}

void settings() {
  if (!auth()) return;
  uint16_t v, n;
  if (!csrf() || !number(server.arg("voc"), v) || !number(server.arg("nox"), n)) {
    server.send(400, "text/plain", "Invalid request");
    return;
  }
  if (!settingsWritable) {
    server.send(503, "text/plain", "Preferences unavailable");
    return;
  }
  if (v != vocLimit || n != noxLimit) {
    if (lastSave && (uint32_t)(millis() - lastSave) < 60000) {
      server.send(429, "text/plain", "Wait 60 seconds between changes");
      return;
    }
    // One blob keeps the two thresholds together and limits flash writes.
    uint16_t limits[] = {v, n};
    if (prefs.putBytes("limits", limits, sizeof(limits)) != sizeof(limits)) {
      server.send(500, "text/plain", "Storage write failed");
      return;
    }
    vocLimit = v;
    noxLimit = n;
    lastSave = millis() ? millis() : 1;
    updateDriver();
  }
  server.sendHeader("Location", "/");
  server.send(303);
}

void mode() {
  if (!auth()) return;
  if (!csrf() || (server.arg("sim") != "0" && server.arg("sim") != "1")) {
    server.send(400, "text/plain", "Invalid request");
    return;
  }
  simulated = server.arg("sim") == "1";
  valid = false;
  digitalWrite(DRIVER, LOW);
  server.sendHeader("Location", "/");
  server.send(303);
}

void setup() {
  digitalWrite(DRIVER, LOW);
  pinMode(DRIVER, OUTPUT);
  Wire.begin(21, 22);
  Wire.setTimeOut(25);
  settingsWritable = prefs.begin("airdemo", false);
  uint16_t limits[2];
  if (settingsWritable &&
      prefs.getBytesLength("limits") == sizeof(limits) &&
      prefs.getBytes("limits", limits, sizeof(limits)) == sizeof(limits) &&
      limits[0] && limits[0] < 65535 && limits[1] && limits[1] < 65535) {
    vocLimit = limits[0];
    noxLimit = limits[1];
  }
  token = esp_random();
  // Do not expose the interface using known example credentials.
  if (strcmp(AP_PASSWORD, "CHANGE_THIS_AP_PASSWORD") &&
      strcmp(WEB_PASSWORD, "CHANGE_THIS_WEB_PASSWORD") &&
      strlen(AP_PASSWORD) >= 12 && strlen(AP_PASSWORD) <= 63 &&
      strlen(WEB_PASSWORD) >= 12) {
    WiFi.mode(WIFI_AP);
    if (WiFi.softAP("AirClassroom", AP_PASSWORD)) {
      server.on("/", HTTP_GET, page);
      server.on("/settings", HTTP_POST, settings);
      server.on("/mode", HTTP_POST, mode);
      server.begin();
    }
  }
}

void loop() {
  server.handleClient();
  uint32_t now = millis();

  if (pending && (uint32_t)(now - commandTime) >= 50) {
    pending = false;
    uint8_t data[6];
    int expected = pendingConditioning ? 3 : 6;
    int got = Wire.requestFrom((int)ADDRESS, expected);
    for (int i = 0; i < got && i < expected; ++i) data[i] = Wire.read();
    if (got != expected) {
      fault("Communication fault: short read");
    } else if (crc(data) != data[2] ||
               (!pendingConditioning && crc(data + 3) != data[5])) {
      fault("Communication fault: CRC mismatch");
    } else {
      uint16_t v = ((uint16_t)data[0] << 8) | data[1];
      uint16_t n = pendingConditioning ? 0 :
                   ((uint16_t)data[3] << 8) | data[4];
      if (!v || v == 65535 || (!pendingConditioning && (!n || n == 65535))) {
        fault("Invalid sensor response");
      } else {
        if (goodSeconds < WARM_SECONDS) ++goodSeconds;
        statusText = goodSeconds < WARM_SECONDS
          ? "Warm-up: " + String(goodSeconds) + "/" + String(WARM_SECONDS) + " successful samples"
          : "Ready; raw signals only";
        if (!simulated) {
          valid = !pendingConditioning && goodSeconds >= WARM_SECONDS;
          if (valid) { voc = v; nox = n; }
          record(valid, v, n, false);
          updateDriver();
        }
      }
    }
  }

  if (!pending && (int32_t)(now - nextSample) >= 0) {
    nextSample = now + 1000;
    if (simulated) {
      // Synthetic, deliberately labeled and independent of physical exposure.
      uint32_t phase = (now / 1000) % 30;
      voc = phase < 15 ? 30000 : 15000;
      nox = phase < 15 ? 20000 : 8000;
      valid = true;
      record(true, voc, nox, true);
      updateDriver();
    }
    pendingConditioning = goodSeconds < 10;
    if (sendMeasurement(pendingConditioning)) {
      pending = true;
      commandTime = millis();
    } else {
      fault("Communication fault: command failed");
    }
  }
}
