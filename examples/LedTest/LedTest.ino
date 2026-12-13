// LedTest - a bench-test device for the ESP32-C3 using only the board's built-in LED.
//   app -> device:  "led" (on/off) switches the LED, "blink" (on/off) makes it flash once a second
//   device -> app:  "temp" reports the chip temperature every 30 seconds
//
// Made for the DIYMall "ESP32-C3-Mini-V1" (SuperMini-style): the red LED is only the power light;
// the blue LED is on GPIO8 and lights when the pin is LOW. The BOOT button (GPIO9) is only used for
// the library's own reset: hold 3 s = recovery (new Wi-Fi), hold 10 s = factory reset.
//
// Template device (in the app): three widgets named exactly  led (switch), blink (switch), temp (number).
// Board: ESP32C3 Dev Module, USB CDC On Boot: Enabled (so Serial works), Partition scheme: use the
// partitions.csv in this folder (or "Widgeter" if installed). Flash with the Widgeter web flasher.
#define WIDGETER_FW_VERSION "1.0.0"
#include <Widgeter.h>

WIDGETER_SLOTS("led", "blink", "temp");
WIDGETER_TELEMETRY("temp", 30);   // the chip temperature goes out at most every 30 seconds; the loop below matches

const int LED_PIN = 8;          // built-in blue LED
const bool LED_ACTIVE_LOW = true;
const int BUTTON_PIN = 9;       // BOOT button

bool ledOn = false;     // value of the "led" widget
bool blinking = false;  // value of the "blink" widget
bool blinkPhase = false;
uint32_t lastBlink = 0;

void writeLed(bool on) {
  digitalWrite(LED_PIN, (on != LED_ACTIVE_LOW) ? HIGH : LOW);
}

void setup() {
  Serial.begin(115200);
  pinMode(LED_PIN, OUTPUT);
  writeLed(false);

  widgeter.onWidget("led", [](const char* value) {
    ledOn = widgeterIsOn(value);
    if (!blinking) writeLed(ledOn);
  });
  widgeter.onWidget("blink", [](const char* value) {
    blinking = widgeterIsOn(value);
    if (!blinking) writeLed(ledOn);  // back to the "led" value
  });

  widgeter.setResetButton(BUTTON_PIN);
  widgeter.setLocalControl(true);  // a nearby phone may control the LED over Bluetooth
  widgeter.setDebug(Serial);       // prints what the library is doing; remove when you no longer need it
  widgeter.begin();

  // Tell the app what the device is doing right now. Without this a new widget shows Error until the first press,
  // because the app has no value to show. The text must match one of the widget's states exactly (here "Off"/"On").
  widgeter.publish("led", "Off");
  widgeter.publish("blink", "Off");
}

void loop() {
  widgeter.loop();
  uint32_t now = millis();

  if (blinking && now - lastBlink >= 500) {
    lastBlink = now;
    blinkPhase = !blinkPhase;
    writeLed(blinkPhase);
  }

  static uint32_t lastTemp = 0;
  if (lastTemp == 0 || now - lastTemp > 30000) {
    lastTemp = now ? now : 1;
    widgeter.publish("temp", temperatureRead(), 1);
  }
}
