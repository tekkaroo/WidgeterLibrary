// Blinker - a test device for the ESP32-C3 that shows both directions of a Widgeter device:
//   app -> device:  "blink" (on/off) and "rate" (blinks per second) change how the LED flashes
//   device -> app:  "presses" counts presses of the BOOT button, "temp" reports the chip temperature
//
// LED: set for the DIYMall "ESP32-C3-Mini-V1" (a SuperMini-style board): the red LED is only the power
// light, and the blue LED is on GPIO8 and lights when the pin is LOW. Other boards:
//   - ESP32-C3-DevKitM-1 has one addressable RGB LED on GPIO8: set USE_RGB_LED to true.
//   - A plain LED of your own: wire it with a 330 ohm resistor from GPIO4 to GND, set LED_PIN to 4
//     and LED_ACTIVE_LOW to false.
//
// Board: ESP32C3 Dev Module. Partition scheme: the Widgeter one (extras/partitions/partitions.csv)
// or a custom 4 MB two-app-slot scheme. Flash it with the Widgeter web flasher.
#define WIDGETER_FW_VERSION "1.0.0"
#include <Widgeter.h>

// The widgets this firmware drives. Must match the template device's widget names.
WIDGETER_SLOTS("blink", "rate", "presses", "temp");
// The widgets the device publishes by itself, and the most often it may send each one. The library never goes faster
// (a publish that comes sooner is held and the newest value is sent when the time is up), and the console adds these up
// to work out the product's update budget: 2 slots at one update per 30 s is about 178,000 updates a month.
WIDGETER_TELEMETRY("presses", 30);
WIDGETER_TELEMETRY("temp", 30);

const bool USE_RGB_LED = false;  // true: addressable RGB LED (DevKitM-1); false: plain LED
const int LED_PIN = 8;
const bool LED_ACTIVE_LOW = true;   // plain LED only: true if it lights when the pin is LOW
const int BUTTON_PIN = 9;  // BOOT button on most ESP32-C3 boards: short press = counted, hold 3 s = recovery, 10 s = factory reset

bool blinking = true;
float rateHz = 1.0f;  // blinks per second
bool ledOn = false;
uint32_t lastToggle = 0;
int presses = 0;
bool buttonWasDown = false;
uint32_t buttonChangedAt = 0;

void writeLed(bool on) {
  ledOn = on;
  if (USE_RGB_LED) neopixelWrite(LED_PIN, 0, 0, on ? 40 : 0);  // blue, kept dim (these LEDs are very bright)
  else digitalWrite(LED_PIN, (on != LED_ACTIVE_LOW) ? HIGH : LOW);
}

void setup() {
  Serial.begin(115200);
  if (!USE_RGB_LED) pinMode(LED_PIN, OUTPUT);
  writeLed(false);

  widgeter.onWidget("blink", [](const char* value) {
    blinking = widgeterIsOn(value);
    if (!blinking) writeLed(false);
  });
  widgeter.onWidget("rate", [](const char* value) {
    float r = atof(value);
    if (r < 0.1f) r = 0.1f;
    if (r > 20.0f) r = 20.0f;
    rateHz = r;
  });

  widgeter.setResetButton(BUTTON_PIN);
  widgeter.setLocalControl(true);  // a nearby phone may control the LED over Bluetooth
  widgeter.setDebug(Serial);       // prints what the library is doing; remove when you no longer need it
  widgeter.begin();

  // Tell the app what the device is doing right now. Without this a new widget shows Error until the first press,
  // because the app has no value to show. The text must match one of the widget's states exactly (here "Off"/"On").
  widgeter.publish("blink", "On");   // this sketch starts out blinking
  widgeter.publish("rate", rateHz, 1);
  widgeter.publish("presses", 0);
}

void loop() {
  widgeter.loop();
  uint32_t now = millis();

  // Blink: one full on+off cycle every 1/rate seconds.
  if (blinking) {
    uint32_t halfPeriod = (uint32_t)(500.0f / rateHz);
    if (now - lastToggle >= halfPeriod) {
      lastToggle = now;
      writeLed(!ledOn);
    }
  }

  // Count short button presses (debounced) and send the total to the app.
  bool down = digitalRead(BUTTON_PIN) == LOW;
  if (down != buttonWasDown && now - buttonChangedAt > 40) {
    buttonChangedAt = now;
    buttonWasDown = down;
    if (down) {
      presses++;
      widgeter.publish("presses", presses);
    }
  }

  static uint32_t lastTemp = 0;
  if (now - lastTemp > 30000) {
    lastTemp = now;
    widgeter.publish("temp", temperatureRead(), 1);
  }
}
