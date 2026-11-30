// Smart Room Digital Twin: ESP32 -> Wi-Fi -> MQTT  (version 3)
// Sensors: DHT11 (temperature, humidity), LDR (light), microphone (noise), PIR (motion), lamp (LED)
//
// All sensors are sent together in one cycle (every PUBLISH_MS) and printed as ONE line
// in the Serial Monitor, so the dashboard and the 3D room update together.

#include <WiFi.h>
#include <PubSubClient.h>
#include <DHT.h>

// ---------------- SETTINGS (fill these in) ----------------
const char* WIFI_SSID = "HUAWEI P smart+";
const char* WIFI_PASS = "qwerty123";
const char* MQTT_HOST = "10.154.93.11";   // IPv4 address of your PC on the Wi-Fi (command: ipconfig)
const int   MQTT_PORT = 1883;
const char* ROOM      = "living";         // do not change: must match server.py

// ---------------- PINS ----------------
const int PIN_DHT    = 25;   // DHT11, signal S
const int PIN_LDR    = 34;   // light module, signal S (ADC1)
const int PIN_MIC    = 35;   // microphone, output A0 (ADC1)
const int PIN_MIC_D0 = 33;   // microphone, output D0 (only used when NOISE_USE_D0 = true)
const int PIN_PIR    = 27;   // PIR, output OUT
const int PIN_PWR    = 32;   // outputs 3.3 V to the "+" rail for the DHT11, light and microphone modules
// Lamp: 2  = the board's built-in LED (nothing to connect, no resistor needed)
//       26 = external LED, ONLY through a 100-330 ohm resistor
//       -1 = no LED (the lamp only works in the 3D model)
const int PIN_LED = 2;

// ---------------- TIMING ----------------
const unsigned long PUBLISH_MS  = 500;    // all sensors are sent together this often
const unsigned long DHT_READ_MS = 2000;   // the DHT11 is slow: it is read this often, its last value is re-sent in between

// ---------------- CALIBRATION ----------------
const bool LIGHT_INVERT = false;   // true if the value goes DOWN when it gets brighter
// Light range in raw values. Look at "raw" in the Serial Monitor line, then:
//   1. Switch the room light OFF and cover the sensor with a hand -> write the raw value into LIGHT_RAW_DARK.
//   2. Switch the room light ON (or use a phone flashlight)        -> write the raw value into LIGHT_RAW_BRIGHT.
// The sensor is then stretched over the full 0-100 % range, even if it only moves a little.
const int  LIGHT_RAW_DARK   = 4030;      // raw value in darkness
const int  LIGHT_RAW_BRIGHT = 4095;   // raw value in bright light

// Noise mode: false = analog output A0 (better), true = digital output D0 (fallback if A0 does not work;
// the loudness threshold is then set with the blue potentiometer on the module).
const bool NOISE_USE_D0     = false;
const int  NOISE_WINDOW_MS  = 10;      // length of one measuring window
// A0 mode: noise = RMS (root-mean-square deviation) of the microphone signal.
const bool NOISE_AUTO_FLOOR = true;    // true = the silence level is detected automatically
const int  NOISE_FLOOR      = 0;       // silence level, used only when NOISE_AUTO_FLOOR = false
const int  NOISE_SPAN       = 300;     // RMS above silence that counts as 100 % (smaller = more sensitive)
// D0 mode:
const int  D0_ACTIVE        = LOW;     // level on D0 during loud sound (if it is reversed, use HIGH)
const int  D0_FULL_PERCENT  = 30;      // if it was "loud" in 30 % of the windows, noise = 100 %

const unsigned long PIR_WARMUP_MS = 30000;   // the PIR is ignored for the first 30 s (warm-up)
const bool DEBUG_SERIAL = true;              // print one status line per cycle

DHT dht(PIN_DHT, DHT11);
WiFiClient wifiClient;
PubSubClient mqtt(wifiClient);

bool lampOn = false;
int lastMotion = -1;
float temperature = NAN, humidity = NAN;      // last DHT11 values
float noiseShown = 0;                         // smoothed noise value that is sent
int noisePeak = 0;                            // loudest RMS since the last cycle (A0 mode)
float noiseFloor = 0;                         // current silence estimate (A0 mode, automatic)
bool floorInit = false;
int d0Hits = 0, d0Windows = 0;                // "loud" windows / all windows since the last cycle (D0 mode)
int dbgLightRaw = 0, dbgRms = 0;              // values for the status line
float dbgFloor = 0, dbgLoudPercent = 0;
unsigned long lastPublish = 0, lastDhtRead = 0, lastWifiTry = 0, lastMqttTry = 0;
char statusTopic[64], cmdTopic[64];

// Sends one value in the format the server expects
void publishValue(const char* name, float value, const char* unit) {
  if (!mqtt.connected()) return;
  char topic[64], payload[64];
  snprintf(topic, sizeof(topic), "room/%s/sensors/%s", ROOM, name);
  snprintf(payload, sizeof(payload), "{\"value\": %.1f, \"unit\": \"%s\"}", value, unit);
  mqtt.publish(topic, payload);
}

void setLamp(bool on) {
  lampOn = on;
  if (PIN_LED >= 0) digitalWrite(PIN_LED, on ? HIGH : LOW);
  publishValue("lamp", on ? 1 : 0, "bool");   // confirm the new state
  Serial.printf("Lamp: %s\n", on ? "ON" : "OFF");
}

// Lamp on/off command from the web page
void onMessage(char* topic, byte* data, unsigned int len) {
  char msg[64];
  if (len > 63) len = 63;
  memcpy(msg, data, len);
  msg[len] = 0;
  if (strstr(msg, "\"on\"")) setLamp(true);
  else if (strstr(msg, "\"off\"")) setLamp(false);
}

void connectMqtt() {
  String id = "esp32-room-" + String((uint32_t)ESP.getEfuseMac(), HEX);
  Serial.print("Connecting to MQTT... ");
  if (mqtt.connect(id.c_str(), NULL, NULL, statusTopic, 1, true, "offline")) {
    Serial.println("connected");
    mqtt.publish(statusTopic, "online", true);
    mqtt.subscribe(cmdTopic);
    publishValue("lamp", lampOn ? 1 : 0, "bool");
  } else {
    Serial.printf("failed, rc=%d\n", mqtt.state());
  }
}

// Keeps Wi-Fi and MQTT alive without blocking. Returns true when the connection is up.
bool networkReady() {
  if (WiFi.status() != WL_CONNECTED) {
    if (millis() - lastWifiTry > 10000) {
      lastWifiTry = millis();
      Serial.println("No Wi-Fi, reconnecting...");
      WiFi.disconnect();
      WiFi.begin(WIFI_SSID, WIFI_PASS);
    }
    return false;
  }
  if (!mqtt.connected()) {
    if (millis() - lastMqttTry > 3000) {
      lastMqttTry = millis();
      connectMqtt();
    }
    return mqtt.connected();
  }
  mqtt.loop();
  return true;
}

// Light: average of 32 readings after a settling pause, in percent
float readLightPercent() {
  // The ADC is shared with the microphone: after switching channels the input needs time to settle.
  delay(5);
  for (int i = 0; i < 16; i++) { analogRead(PIN_LDR); delayMicroseconds(500); }
  long sum = 0;
  for (int i = 0; i < 32; i++) { sum += analogRead(PIN_LDR); delayMicroseconds(200); }
  dbgLightRaw = (int)(sum / 32);
  float p = (dbgLightRaw - LIGHT_RAW_DARK) * 100.0 / (LIGHT_RAW_BRIGHT - LIGHT_RAW_DARK);
  p = constrain(p, 0.0, 100.0);
  return LIGHT_INVERT ? 100.0 - p : p;
}

// One short noise measuring window. Called all the time from loop().
void sampleNoise() {
  if (NOISE_USE_D0) {                          // D0 mode: was there a "loud" signal during the window?
    bool hit = false;
    unsigned long t0 = millis();
    while (millis() - t0 < NOISE_WINDOW_MS) {
      if (digitalRead(PIN_MIC_D0) == D0_ACTIVE) hit = true;
    }
    d0Windows++;
    if (hit) d0Hits++;
    return;
  }
  // A0 mode: RMS of the signal over the window (more stable than peak-to-peak, independent of wave phase)
  uint32_t sum = 0, n = 0;
  analogRead(PIN_MIC);          // discard: the first readings after the light channel are unreliable
  analogRead(PIN_MIC);
  uint64_t sumsq = 0;
  unsigned long start = millis();
  while (millis() - start < NOISE_WINDOW_MS) {
    uint32_t v = analogRead(PIN_MIC);
    sum += v;
    sumsq += (uint64_t)v * v;
    n++;
  }
  if (n == 0) return;
  double mean = (double)sum / n;
  double var = (double)sumsq / n - mean * mean;
  int rms = (int)sqrt(var > 0 ? var : 0);
  if (rms > noisePeak) noisePeak = rms;        // remember the loudest moment

  if (NOISE_AUTO_FLOOR) {                      // automatic silence calibration
    if (!floorInit) { noiseFloor = rms; floorInit = true; }
    else if (rms < noiseFloor) noiseFloor = rms;           // quieter: take it immediately
    else noiseFloor += (rms - noiseFloor) * 0.00003;       // otherwise raise it extremely slowly (minutes)
  }
}

// Takes what was collected during the cycle, converts it to percent and starts over
float takeNoisePercent() {
  float p;
  if (NOISE_USE_D0) {
    int hits = d0Hits, windows = d0Windows;
    d0Hits = 0;
    d0Windows = 0;
    dbgLoudPercent = windows > 0 ? 100.0 * hits / windows : 0;
    p = dbgLoudPercent * 100.0 / D0_FULL_PERCENT;
  } else {
    dbgRms = noisePeak;
    noisePeak = 0;
    dbgFloor = NOISE_AUTO_FLOOR ? noiseFloor : NOISE_FLOOR;
    p = (dbgRms - dbgFloor) * 100.0 / NOISE_SPAN;
  }
  return constrain(p, 0.0, 100.0);
}

void setup() {
  Serial.begin(115200);

  pinMode(PIN_PWR, OUTPUT);          // power for the DHT11, light and microphone modules
  digitalWrite(PIN_PWR, HIGH);
  delay(1500);                       // let the sensors start up

  pinMode(PIN_PIR, INPUT);
  pinMode(PIN_MIC_D0, INPUT);
  if (PIN_LED >= 0) {
    pinMode(PIN_LED, OUTPUT);
    digitalWrite(PIN_LED, LOW);
  }
  analogReadResolution(12);
  analogSetPinAttenuation(PIN_LDR, ADC_11db);   // range 0-3.3 V
  analogSetPinAttenuation(PIN_MIC, ADC_11db);
  dht.begin();

  snprintf(statusTopic, sizeof(statusTopic), "room/%s/status", ROOM);
  snprintf(cmdTopic, sizeof(cmdTopic), "room/%s/cmd/light", ROOM);
  mqtt.setServer(MQTT_HOST, MQTT_PORT);
  mqtt.setCallback(onMessage);
  mqtt.setKeepAlive(30);

  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  Serial.print("Connecting to Wi-Fi");
  unsigned long t0 = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < 20000) {
    delay(500);
    Serial.print(".");
  }
  if (WiFi.status() == WL_CONNECTED) {
    Serial.print("\nWi-Fi connected, IP: ");
    Serial.println(WiFi.localIP());
  } else {
    Serial.println("\nWi-Fi not available yet, retrying in the background (check the network name and password)");
  }
}

void loop() {
  bool online = networkReady();
  sampleNoise();                             // listen to the microphone all the time

  // PIR: ignored right after power-up (warm-up)
  int motion = (millis() > PIR_WARMUP_MS) ? digitalRead(PIN_PIR) : 0;
  if (motion != lastMotion) {                // motion changes are sent immediately
    lastMotion = motion;
    publishValue("motion", motion, "bool");
  }

  // ONE cycle: every sensor is measured and sent together
  if (millis() - lastPublish >= PUBLISH_MS) {
    lastPublish = millis();

    if (millis() - lastDhtRead >= DHT_READ_MS) {     // the DHT11 cannot be read faster than about once a second
      lastDhtRead = millis();
      float t = dht.readTemperature();
      float h = dht.readHumidity();
      if (!isnan(t)) temperature = t;
      if (!isnan(h)) humidity = h;
    }
    float light = readLightPercent();
    float p = takeNoisePercent();
    noiseShown = (p > noiseShown) ? p : (noiseShown * 0.6 + p * 0.4);   // rises fast, falls smoothly

    if (!isnan(temperature)) publishValue("temperature", temperature, "C");
    if (!isnan(humidity))    publishValue("humidity", humidity, "%");
    publishValue("light", light, "%");
    publishValue("noise", noiseShown, "%");
    publishValue("motion", motion, "bool");
    publishValue("lamp", lampOn ? 1 : 0, "bool");

    if (DEBUG_SERIAL) {
      if (NOISE_USE_D0) {
        Serial.printf("T=%.1fC H=%.0f%% light=%.0f%% (raw %d) noise=%.0f%% (loud in %.0f%% of windows) motion=%d lamp=%d link=%s\n",
                      temperature, humidity, light, dbgLightRaw, noiseShown, dbgLoudPercent,
                      motion, lampOn, online ? "OK" : "DOWN");
      } else {
        Serial.printf("T=%.1fC H=%.0f%% light=%.0f%% (raw %d) noise=%.0f%% (rms %d, silence %.0f) motion=%d lamp=%d link=%s\n",
                      temperature, humidity, light, dbgLightRaw, noiseShown, dbgRms, dbgFloor,
                      motion, lampOn, online ? "OK" : "DOWN");
      }
    }
  }
}
