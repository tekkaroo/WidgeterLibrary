# Widgeter (v2.1.0)

Library for ESP32 boards that connect to the Widgeter app. You write the control logic; the library handles Wi-Fi, TLS, MQTT, claiming over Bluetooth, recovery, and local Bluetooth control.

```cpp
#define WIDGETER_FW_VERSION "1.0.0"
#include <Widgeter.h>
WIDGETER_SLOTS("relay", "temp");
WIDGETER_TELEMETRY("temp", 60);   // the device sends "temp" by itself, at most once a minute

void setup() {
  widgeter.onWidget("relay", [](const char* v) { digitalWrite(26, widgeterIsOn(v)); });
  widgeter.setStatusLed(2);
  widgeter.begin();
}
void loop() {
  widgeter.loop();
  // widgeter.publish("temp", 21.5f);
}
```

## Installation
- **Arduino IDE (recommended):** open *Sketch, Include Library, Manage Libraries*, search for **Widgeter** and click *Install*. The three libraries it needs (ArduinoJson, PubSubClient and NimBLE-Arduino) are installed with it.
- **From a ZIP:** download the latest release from <https://github.com/tekkaroo/WidgeterLibrary/releases> and use *Sketch, Include Library, Add .ZIP Library*. Install ArduinoJson 7, PubSubClient and NimBLE-Arduino 2.x yourself.
- Then restart the IDE and look under *File, Examples, Widgeter*.

Documentation, the product console and the web flasher: <https://www.widgeter.io/developers/>.

## Your own connection (without the library)
The library is built for products: it claims devices over Bluetooth and is flashed with the web flasher. If you would rather write the connection yourself, you do not need it. Create a device in the app, copy its Device ID and MQTT secret, and connect to the broker directly. Three small sketches show how, each one in `File, Examples, Widgeter`:

- `OwnMqtt_Receive`: the app switches a relay (values from Widgeter).
- `OwnMqtt_Send`: the device reports a sensor reading (values to Widgeter).
- `OwnMqtt_TwoWay`: a lamp that the app and a physical button both switch, with the echo handled.

They use only PubSubClient and the Widgeter MQTT topics, and include the Let's Encrypt root certificate in a separate tab. The topics, login and payload rules are in the developer documentation under "MQTT connection".

## Starting values
Right after `widgeter.begin()`, publish the state each widget is in at power-up, for example `widgeter.publish("relay", "Off");`. Until a widget has a value the app shows it as "Not set" (it cannot know what the device is doing), and the first press has to guess. The text must be one of the widget's states exactly, such as "Off" and "On" for a button or "1" and "0" if the widget is set up that way. The library keeps the latest value per widget and sends it to the app (over Bluetooth) and the cloud as soon as it can.

## Update budget (telemetry)
Customers pay for the cloud by how many updates a month their devices send, so every product declares its budget in the firmware:

```cpp
WIDGETER_TELEMETRY("temperature", 60);   // the device publishes this widget, at most one update every 60 seconds
```

- Declare one line per widget the device publishes by itself (sensor readings, counters). The number of seconds must be a whole number written in the code, not a variable.
- The library enforces the interval on the device: a `publish()` that comes sooner is not lost, the newest value is held and sent when the time is up. The first publish after boot goes out at once.
- The console reads the declarations from the binary and adds them up per unit and per kit (the worst case over a 31-day month: 2,678,400 divided by the interval, for each telemetry widget). That total sets the plan tier and the maximum monthly price you can advertise.
- Widgets that are not declared are controls (a switch, a colour). They do not count toward the budget, and the library lets them echo their state at most once every 2 seconds.
- Values a customer sets over Bluetooth are not counted.
- A product with no `WIDGETER_TELEMETRY` line still needs the lowest plan to use the cloud.
- Shorter intervals cost more: 60 s is about 44,600 updates a month per widget, 30 s about 89,300, 10 s about 267,800.

### Switches and buttons: `WIDGETER_EVENT`
A wall switch or button is idle most of the time, but a person may press it several times in a row, and each press should show up at once. Declare it with a burst:

```cpp
WIDGETER_EVENT("button", 30, 60);   // up to 30 quick updates go out at once, then one more every 60 seconds
```

- The widget starts with `burst` updates in hand and earns one more every `refillSeconds`, up to `burst` again. While it has one, an update is sent immediately. A person flipping the switch 10 times in a minute is never delayed.
- When the burst is used up the newest value is held and sent as soon as the next update is earned (here within 60 seconds). Presses in between are not reported to the cloud, so the cloud always ends up showing the true state. The device itself and Bluetooth still see every press.
- The worst case is 2,678,400 divided by `refillSeconds`, plus the burst less one. Because a person does not press all month, **an event widget counts at half its worst case** toward the plan (a `WIDGETER_TELEMETRY` widget counts in full). A burst of 5 refilling every 30 s is 89,284 at worst and counts 44,642, which fits the lowest plan (up to 50,000); a 60 s refill counts 22,322 and a 300 s refill 4,466. A switch used a few times a day sends nothing like that.
- Use `WIDGETER_EVENT` only for things a person triggers at irregular times. Anything that updates on a schedule (a sensor, a counter) is `WIDGETER_TELEMETRY` and counts in full.
- Choose `refillSeconds` as the longest the cloud may lag behind after a flurry of presses. `burst` is 1 to 1000. `WIDGETER_TELEMETRY(slot, seconds)` is the same as a burst of 1.
- A switch that publishes on both press and release uses two updates per press.

## Troubleshooting
Call `Serial.begin(115200); widgeter.setDebug(Serial);` before `widgeter.begin()` and open the Serial Monitor. The library prints whether it found its identity, what state it is in, and whether Bluetooth started and is advertising.

## Requirements
- ESP32 family (ESP32, S3, C3, C6) with the Arduino-ESP32 core 3.x.
- Libraries: ArduinoJson 7, PubSubClient, NimBLE-Arduino 2.x.
- Partition table with a 4 KB data partition `wdgr_id` of subtype `0x99` (see `extras/partitions/partitions.csv`, copied into each example). Select "Custom" or place `partitions.csv` in the sketch folder.

## Workflow
1. Build the sketch, export the binary (Sketch > Export Compiled Binary).
2. Upload it to your product in the Widgeter console. The upload page reads the embedded `WIDGETER_SLOTS` manifest and checks it against the template, and reads the `WIDGETER_TELEMETRY` declarations to work out the update budget and plan tier.
3. Flash units with the web flasher. It writes your binary plus a unique identity for each unit.
4. Hand over the kit. Customers claim it with the Widgeter app over Bluetooth.

An unflashed board (no identity) blinks very fast and does nothing; use the web flasher.

## Behaviour
A device is **unclaimed**, **local** (claimed, cloud off) or **cloud** (claimed, connected). See `PROTOCOL.md`.
- Unclaimed: Bluetooth open, status LED blinks at 1 Hz. The app claims it over Bluetooth, with or without the cloud.
- Local: no Wi-Fi or server connection; Bluetooth control always works. The saved Wi-Fi and server credentials (if any) are kept, so the app can turn the cloud back on.
- Cloud: connected over TLS; LED solid. If the connection drops the device keeps retrying and Bluetooth control keeps working. Bluetooth stays open when local control is enabled (the default; `setLocalControl(false)` changes the default).
- Offline for 5 minutes: Bluetooth recovery window opens so the owner can fix Wi-Fi.
- Button held 3 s: recovery window for 5 minutes. Held 10 s: factory reset (forgets owner and Wi-Fi, keeps identity).
- Rejected by the server three times in a row: the device stays owned, drops to local mode and keeps its Wi-Fi; the owner can turn the cloud on again with a new server password.
- An owner can change just the Wi-Fi over Bluetooth at any time (the app can update every device at once); a failed test leaves the old network in place.
- At most 2 phones at a time; a third displaces a phone that has been idle for 30 s, otherwise it is told "busy".

## Tests
`extras/host-test/build.sh` runs the protocol engine against a JavaScript reference client and the whole library against simulated Wi-Fi/MQTT/NVS/Bluetooth. The NimBLE transport and ESP-IDF calls are only syntax-checked on a desktop; test on hardware.

See `PROTOCOL.md` for the Bluetooth protocol.
