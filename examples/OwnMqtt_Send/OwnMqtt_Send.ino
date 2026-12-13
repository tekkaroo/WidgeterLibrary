// OwnMqtt_Send - the smallest sensor: the device reports a reading to the app once a minute.
//
// This sketch does NOT use the Widgeter library (no claiming over Bluetooth, no web flasher, no console). It talks to
// the broker directly with the Device ID and MQTT secret you copy from the app. See "MQTT connection" in the
// developer documentation: https://www.widgeter.io/developers/
//
// Before you begin, in the app:
//   1. Create a device and copy its MQTT secret (it is shown once).
//   2. Add a sensor widget (for example a number or a gauge) to the device.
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
const char* WIDGET_ID   = "your-widget-id";    // the sensor widget that shows the reading

const char* BROKER_HOST = "vps.widgeter.io";
const int   BROKER_PORT = 8883;
const uint32_t SEND_EVERY_MS = 60000;  // send at a sensible interval, not in a tight loop

WiFiClientSecure net;
PubSubClient mqtt(net);
char updatesTopic[96];

// Connects when needed, trying again every 5 seconds without blocking loop().
void keepConnected() {
  if (WiFi.status() != WL_CONNECTED || mqtt.connected()) return;
  static uint32_t lastTry = 0;
  if (lastTry != 0 && millis() - lastTry < 5000) return;
  lastTry = millis();
  if (mqtt.connect(DEVICE_ID, DEVICE_ID, MQTT_SECRET)) Serial.println("Connected to Widgeter");
  else Serial.printf("MQTT connect failed, state %d\n", mqtt.state());
}

void setup() {
  Serial.begin(115200);

  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  while (WiFi.status() != WL_CONNECTED) delay(500);

  // The certificate check needs the correct date, so set the clock first.
  configTime(0, 0, "pool.ntp.org");
  while (time(nullptr) < 1700000000) delay(500);

  net.setCACert(ROOT_CA);
  mqtt.setServer(BROKER_HOST, BROKER_PORT);
  mqtt.setKeepAlive(60);

  // Values to Widgeter go to the widget's "updates" topic.
  snprintf(updatesTopic, sizeof(updatesTopic), "u/%s/d/%s/w/%s/updates", USER_ID, DEVICE_ID, WIDGET_ID);
}

void loop() {
  keepConnected();
  mqtt.loop();

  static uint32_t lastSend = 0;
  if (mqtt.connected() && (lastSend == 0 || millis() - lastSend >= SEND_EVERY_MS)) {
    lastSend = millis();
    char value[16];
    snprintf(value, sizeof(value), "%.1f", temperatureRead());  // ESP32 internal sensor; replace with your own reading
    mqtt.publish(updatesTopic, value);  // the payload is just the value as text, in the format the widget uses
    Serial.printf("Sent %s\n", value);
  }
}
