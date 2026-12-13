// Lamp - the smallest Widgeter product: one relay widget and one temperature widget.
// Board: any ESP32. Partition scheme: "Widgeter" (see extras/partitions/partitions.csv).
#define WIDGETER_FW_VERSION "1.0.0"
#include <Widgeter.h>

// The widgets this firmware drives. Must match the template device's widget names.
WIDGETER_SLOTS("relay", "temp");

const int RELAY_PIN = 26;
const int LED_PIN = 2;
const int BUTTON_PIN = 0;  // BOOT button: hold 3 s = recovery, 10 s = factory reset

void setup() {
  pinMode(RELAY_PIN, OUTPUT);

  widgeter.onWidget("relay", [](const char* value) {
    digitalWrite(RELAY_PIN, widgeterIsOn(value) ? HIGH : LOW);
  });
  widgeter.setStatusLed(LED_PIN);
  widgeter.setResetButton(BUTTON_PIN);
  widgeter.setLocalControl(true);  // nearby phones may switch the lamp over Bluetooth
  Serial.begin(115200);
  widgeter.setDebug(Serial);  // prints what the library is doing; remove when you no longer need it
  widgeter.begin();

  // Tell the app what the device is doing right now. Without this a new widget shows Error until the first press,
  // because the app has no value to show. The text must match one of the widget's states exactly (here "Off"/"On").
  widgeter.publish("relay", "Off");
}

void loop() {
  widgeter.loop();

  static uint32_t last = 0;
  if (millis() - last > 30000) {
    last = millis();
    widgeter.publish("temp", temperatureRead(), 1);  // ESP32 internal sensor
  }
}
