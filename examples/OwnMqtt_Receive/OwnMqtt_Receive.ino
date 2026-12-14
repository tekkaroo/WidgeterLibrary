// OwnMqtt_Receive - the smallest "own connection" sketch: the app controls a relay.
//
// This sketch does NOT use the Widgeter library (no claiming over Bluetooth, no web flasher, no console). It talks to
// the broker directly with the Device ID and MQTT secret you copy from the app, so it works on any ESP32. See
// "MQTT connection" in the developer documentation: https://www.widgeter.io/developers/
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
const char* WIDGET_ID   = "your-widget-id";    // the button widget the app uses to switch the relay

const char* BROKER_HOST = "vps.widgeter.io";
const int   BROKER_PORT = 8883;
const int   RELAY_PIN   = 26;     // ESP32 dev boards. ESP32-C3 mini boards: GPIO8 is the blue LED
const bool  RELAY_ACTIVE_LOW = false;  // true if the output switches ON when the pin is LOW (the C3 mini's LED does)

WiFiClientSecure net;
PubSubClient mqtt(net);
char updatesTopic[96];
char configTopic[96];
bool relayOn = false;  // what the relay is doing right now (it starts off)

// True for the usual spellings of "on": 1, on, true, yes, high (any case).
bool isOn(const char* v) {
  return !strcasecmp(v, "1") || !strcasecmp(v, "on") || !strcasecmp(v, "true") || !strcasecmp(v, "yes") || !strcasecmp(v, "high");
}

void writeRelay() { digitalWrite(RELAY_PIN, (relayOn != RELAY_ACTIVE_LOW) ? HIGH : LOW); }

// Called whenever Widgeter sends a value for the widget (from the app, or a reaction).
void onMessage(char* topic, uint8_t* payload, unsigned int length) {
  char value[32];
  unsigned int n = length < sizeof(value) - 1 ? length : sizeof(value) - 1;
  memcpy(value, payload, n);
  value[n] = 0;
  Serial.printf("Widget value: %s\n", value);
  relayOn = isOn(value);
  writeRelay();
}

// Connects when needed, trying again every 5 seconds without blocking loop().
void keepConnected() {
  if (WiFi.status() != WL_CONNECTED || mqtt.connected()) return;
  static uint32_t lastTry = 0;
  if (lastTry != 0 && millis() - lastTry < 5000) return;
  lastTry = millis();
  if (mqtt.connect(DEVICE_ID, DEVICE_ID, MQTT_SECRET)) {
    // Tell the app what the relay is doing right now, so a new widget does not show an error until the first press.
    // The text must match one of the widget's states exactly.
    mqtt.publish(updatesTopic, relayOn ? "On" : "Off");
    mqtt.subscribe(configTopic, 1);  // QoS 1: a value sent while we were offline still arrives
    Serial.println("Connected to Widgeter");
  } else {
    Serial.printf("MQTT connect failed, state %d\n", mqtt.state());
  }
}

void setup() {
  Serial.begin(115200);
  pinMode(RELAY_PIN, OUTPUT);
  writeRelay();  // start off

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

  // Values to Widgeter go to the widget's "updates" topic, values from Widgeter arrive on its "config" topic.
  snprintf(updatesTopic, sizeof(updatesTopic), "u/%s/d/%s/w/%s/updates", USER_ID, DEVICE_ID, WIDGET_ID);
  snprintf(configTopic, sizeof(configTopic), "u/%s/d/%s/w/%s/config", USER_ID, DEVICE_ID, WIDGET_ID);
}

void loop() {
  keepConnected();
  mqtt.loop();
}
