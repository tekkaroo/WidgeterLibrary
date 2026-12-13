// LampAndRemote_Remote - the wall switch in a kit of two devices: a lamp and a remote.
// Build this sketch, export the .bin, and upload it as the firmware for the "remote" role. The lamp is the sketch
// LampAndRemote_Lamp. Each device of a kit has its own sketch, because each template device has its own widgets.
//
// Template device "remote": one widget named exactly  button (switch with the two states Off and On).
// Board: any ESP32. Partition scheme: use the partitions.csv in this folder (two app slots).
#define WIDGETER_FW_VERSION "1.0.0"
#include <Widgeter.h>

WIDGETER_SLOTS("button");
// WIDGETER_EVENT is for a widget a person drives: up to 30 presses go out at once, then one more every 60 s, so quick
// presses are never delayed. The console counts an event widget at half its worst case (about 22,300 updates a month,
// the lowest plan); a switch used a few times a day sends far less.
WIDGETER_EVENT("button", 30, 60);

const int BUTTON_PIN = 4;
const int LED_PIN = 2;

void setup() {
  pinMode(BUTTON_PIN, INPUT_PULLUP);
  widgeter.setStatusLed(LED_PIN);
  widgeter.setLocalControl(true);
  Serial.begin(115200);
  widgeter.setDebug(Serial);  // prints what the library is doing; remove when you no longer need it
  widgeter.begin();
  widgeter.publish("button", "Off");
}

void loop() {
  widgeter.loop();
  static bool lastPressed = false;
  bool pressed = digitalRead(BUTTON_PIN) == LOW;
  if (pressed != lastPressed) {
    lastPressed = pressed;
    widgeter.publish("button", pressed);
  }
}
