// LampAndRemote_Lamp - the lamp in a kit of two devices: a lamp and a wall switch (the remote).
// A kit with two devices needs one sketch for each device, because each template device has its own widgets and the
// console refuses a slot that the device's template does not have. Build this sketch, export the .bin, and upload it
// as the firmware for the "lamp" role. The remote is the sketch LampAndRemote_Remote.
//
// Template device "lamp": one widget named exactly  relay (switch with the two states Off and On).
// The template also holds a reaction that sets the lamp's relay from the remote's button (see the developer docs).
// Board: any ESP32. Partition scheme: use the partitions.csv in this folder (two app slots).
#define WIDGETER_FW_VERSION "1.0.0"
#include <Widgeter.h>

WIDGETER_SLOTS("relay");

const int RELAY_PIN = 26;
const int LED_PIN = 2;
const int BUTTON_PIN = 0;  // BOOT button: hold 3 s = recovery, 10 s = factory reset

void setup() {
  pinMode(RELAY_PIN, OUTPUT);
  widgeter.onWidget("relay", [](const char* value) { digitalWrite(RELAY_PIN, widgeterIsOn(value) ? HIGH : LOW); });
  widgeter.setStatusLed(LED_PIN);
  widgeter.setResetButton(BUTTON_PIN);
  widgeter.setLocalControl(true);  // nearby phones may switch the lamp over Bluetooth
  Serial.begin(115200);
  widgeter.setDebug(Serial);  // prints what the library is doing; remove when you no longer need it
  widgeter.begin();

  // Tell the app what the lamp is doing right now (the text must match a state of the widget exactly).
  widgeter.publish("relay", "Off");
}

void loop() {
  widgeter.loop();
}
