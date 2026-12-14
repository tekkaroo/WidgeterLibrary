// OwnMqtt_TwoWay - a lamp that the app AND a physical button can switch, and both stay in step.
//
// This sketch does NOT use the Widgeter library (no claiming over Bluetooth, no web flasher, no console). It talks to
// the broker directly with the Device ID and MQTT secret you copy from the app. See "MQTT connection" in the
// developer documentation: https://www.widgeter.io/developers/
//
// Before you begin, in the app:
//   1. Create a device and copy its MQTT secret (it is shown once).
//   2. Add a button widget to the device, with the states "On" and "Off".
//   3. Note your User ID, the Device ID and the Widget ID (see the documentation for where each one is).
// Board: any ESP32. No special partition scheme. Needs the PubSubClient library (installed with Widgeter).
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <PubSubClient.h>
#include "root_ca.h"  // ISRG Root X1, in the next tab

// ----- Your settings -----
const char* WIFI_SSID   = "your-wifi-name";
const char* WIFI_PASS   = "your-wifi-password";
const char* USER_ID     = "your-user-id";
const char* DEVICE_ID   = "your-device-id";    // also the MQTT username and client ID
const char* MQTT_SECRET = "your-mqtt-secret";  // the MQTT password: keep it out of anything you share
const char* WIDGET_ID   = "your-widget-id";    // the button widget shared by the app and the physical button

const char* BROKER_HOST = "vps.widgeter.io";
const int   BROKER_PORT = 8883;
const int   RELAY_PIN   = 26;     // ESP32 dev boards. ESP32-C3 mini boards: GPIO8 is the blue LED
const bool  RELAY_ACTIVE_LOW = false;  // true if the output switches ON when the pin is LOW (the C3 mini's LED does)
const int   BUTTON_PIN  = 0;      // BOOT button; press to toggle. ESP32-C3 boards: the BOOT button is GPIO9

WiFiClientSecure net;
PubSubClient mqtt(net);
char updatesTopic[96];
char configTopic[96];
char currentValue[32] = "";  // the last value we know the widget has
bool lampOn = false;

// True for the usual spellings of "on": 1, on, true, yes, high (any case).
bool isOn(const char* v) {
  return !strcasecmp(v, "1") || !strcasecmp(v, "on") || !strcasecmp(v, "true") || !strcasecmp(v, "yes") || !strcasecmp(v, "high");
}

void applyLamp(bool on) {
  lampOn = on;
  digitalWrite(RELAY_PIN, (on != RELAY_ACTIVE_LOW) ? HIGH : LOW);
}

// Called whenever Widgeter sends a value for the widget: from the app, a reaction, or an echo of our own update.
void onMessage(char* topic, uint8_t* payload, unsigned int length) {
  char value[32];
  unsigned int n = length < sizeof(value) - 1 ? length : sizeof(value) - 1;
  memcpy(value, payload, n);
  value[n] = 0;
  if (!strcmp(value, currentValue)) return;  // same as we already have (for example our own update coming back)
  strcpy(currentValue, value);
  Serial.printf("Widget value: %s\n", value);
  applyLamp(isOn(value));
}

// Tell Widgeter the lamp changed on the device. The text must match one of the widget's states exactly.
void publishLamp(bool on) {
  strcpy(currentValue, on ? "On" : "Off");  // remember it first, so the echo from Widgeter is ignored
  mqtt.publish(updatesTopic, currentValue);
}

// Connects when needed, trying again every 5 seconds without blocking loop().
void keepConnected() {
  if (WiFi.status() != WL_CONNECTED || mqtt.connected()) return;
  static uint32_t lastTry = 0;
  if (lastTry != 0 && millis() - lastTry < 5000) return;
  lastTry = millis();
  if (mqtt.connect(DEVICE_ID, DEVICE_ID, MQTT_SECRET)) {
    // The device is the source of truth: tell the app what the lamp is doing right now (this replaces the value the
    // app last set), then listen for changes. The echo of this update is ignored in onMessage().
    publishLamp(lampOn);
    mqtt.subscribe(configTopic, 1);
    Serial.println("Connected to Widgeter");
  } else {
    Serial.printf("MQTT connect failed, state %d\n", mqtt.state());
  }
}

void setup() {
  Serial.begin(115200);
  pinMode(RELAY_PIN, OUTPUT);
  applyLamp(false);  // start off
  pinMode(BUTTON_PIN, INPUT_PULLUP);

  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  while (WiFi.status() != WL_CONNECTED) delay(500);

  // The certificate check needs the correct date, so set the clock first.
  configTime(0, 0, "pool.ntp.org");
  while (time(nullptr) < 1700000000) delay(500);

  net.setCACert(ROOT_CA);
  mqtt.setServer(BROKER_HOST, BROKER_PORT);
  mqtt.setCallback(onMessage);
  mqtt.setKeepAlive(60);

  snprintf(updatesTopic, sizeof(updatesTopic), "u/%s/d/%s/w/%s/updates", USER_ID, DEVICE_ID, WIDGET_ID);
  snprintf(configTopic, sizeof(configTopic), "u/%s/d/%s/w/%s/config", USER_ID, DEVICE_ID, WIDGET_ID);
}

void loop() {
  keepConnected();
  mqtt.loop();

  // Button: a press (debounced) toggles the lamp and tells the app.
  static bool wasDown = false;
  static uint32_t changedAt = 0;
  bool down = digitalRead(BUTTON_PIN) == LOW;
  if (down != wasDown && millis() - changedAt > 40) {
    changedAt = millis();
    wasDown = down;
    if (down) {
      applyLamp(!lampOn);
      if (mqtt.connected()) publishLamp(lampOn);  // offline presses still work locally
    }
  }
}
