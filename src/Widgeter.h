// Widgeter v2 - connect an ESP32 to the Widgeter app with a few lines of code.
//
//   #define WIDGETER_FW_VERSION "1.0.0"      // optional, before the include
//   #include <Widgeter.h>
//   WIDGETER_SLOTS("relay", "dimmer");        // the widgets this firmware drives
//
//   void setup() {
//     widgeter.onWidget("relay", [](const char* v) { digitalWrite(5, widgeterIsOn(v)); });
//     widgeter.setStatusLed(2);
//     widgeter.begin();
//   }
//   void loop() { widgeter.loop(); }
//
// Wi-Fi, certificates, claiming, recovery and Bluetooth control are handled by the library.
#pragma once

#include "wdgr_limits.h"

#ifndef WIDGETER_FW_VERSION
#define WIDGETER_FW_VERSION "0"
#endif

// ---- WIDGETER_SLOTS: embeds a manifest string in the binary. The upload page reads it to check the
// firmware against the template. Up to 16 string literals.
#if defined(CONFIG_IDF_TARGET_ESP32S3)
#define WDGR_CHIP "esp32s3"
#elif defined(CONFIG_IDF_TARGET_ESP32C3)
#define WDGR_CHIP "esp32c3"
#elif defined(CONFIG_IDF_TARGET_ESP32C6)
#define WDGR_CHIP "esp32c6"
#elif defined(CONFIG_IDF_TARGET_ESP32S2)
#define WDGR_CHIP "esp32s2"
#else
#define WDGR_CHIP "esp32"
#endif

#define WDGR_Q1(a) ",\"" a "\""
#define WDGR_M1(a) WDGR_Q1(a)
#define WDGR_M2(a, ...) WDGR_Q1(a) WDGR_M1(__VA_ARGS__)
#define WDGR_M3(a, ...) WDGR_Q1(a) WDGR_M2(__VA_ARGS__)
#define WDGR_M4(a, ...) WDGR_Q1(a) WDGR_M3(__VA_ARGS__)
#define WDGR_M5(a, ...) WDGR_Q1(a) WDGR_M4(__VA_ARGS__)
#define WDGR_M6(a, ...) WDGR_Q1(a) WDGR_M5(__VA_ARGS__)
#define WDGR_M7(a, ...) WDGR_Q1(a) WDGR_M6(__VA_ARGS__)
#define WDGR_M8(a, ...) WDGR_Q1(a) WDGR_M7(__VA_ARGS__)
#define WDGR_M9(a, ...) WDGR_Q1(a) WDGR_M8(__VA_ARGS__)
#define WDGR_M10(a, ...) WDGR_Q1(a) WDGR_M9(__VA_ARGS__)
#define WDGR_M11(a, ...) WDGR_Q1(a) WDGR_M10(__VA_ARGS__)
#define WDGR_M12(a, ...) WDGR_Q1(a) WDGR_M11(__VA_ARGS__)
#define WDGR_M13(a, ...) WDGR_Q1(a) WDGR_M12(__VA_ARGS__)
#define WDGR_M14(a, ...) WDGR_Q1(a) WDGR_M13(__VA_ARGS__)
#define WDGR_M15(a, ...) WDGR_Q1(a) WDGR_M14(__VA_ARGS__)
#define WDGR_M16(a, ...) WDGR_Q1(a) WDGR_M15(__VA_ARGS__)
#define WDGR_PICK(_1, _2, _3, _4, _5, _6, _7, _8, _9, _10, _11, _12, _13, _14, _15, _16, NAME, ...) NAME
#define WDGR_MAP(...) WDGR_PICK(__VA_ARGS__, WDGR_M16, WDGR_M15, WDGR_M14, WDGR_M13, WDGR_M12, WDGR_M11, WDGR_M10, WDGR_M9, WDGR_M8, WDGR_M7, WDGR_M6, WDGR_M5, WDGR_M4, WDGR_M3, WDGR_M2, WDGR_M1, unused)(__VA_ARGS__)

// The first slot has no leading comma, so the list is built as "\"first\"" followed by the others.
#define WDGR_FIRST(a, ...) "\"" a "\""
#define WDGR_REST_1(a)
#define WDGR_REST_N(a, ...) WDGR_MAP(__VA_ARGS__)
#define WDGR_SEL(_1, _2, _3, _4, _5, _6, _7, _8, _9, _10, _11, _12, _13, _14, _15, _16, NAME, ...) NAME
#define WDGR_REST(...) WDGR_SEL(__VA_ARGS__, WDGR_REST_N, WDGR_REST_N, WDGR_REST_N, WDGR_REST_N, WDGR_REST_N, WDGR_REST_N, WDGR_REST_N, WDGR_REST_N, WDGR_REST_N, WDGR_REST_N, WDGR_REST_N, WDGR_REST_N, WDGR_REST_N, WDGR_REST_N, WDGR_REST_N, WDGR_REST_1, unused)(__VA_ARGS__)

// ---- WIDGETER_TELEMETRY(slot, seconds): declares that the device publishes this widget by itself (a sensor reading,
// a counter) and how often at most. Put it next to WIDGETER_SLOTS, one line per telemetry widget:
//   WIDGETER_TELEMETRY("temperature", 60);   // at most one update every 60 seconds
// `seconds` must be a whole number written in the code (not a variable). The library never publishes the slot faster
// than this (a publish that comes sooner is held and the newest value is sent when the time is up), and the upload page
// reads the declaration from the binary to work out how many updates a month the product uses. Widgets that are not
// declared are treated as controls and do not count toward the product's update budget.
//
// ---- WIDGETER_EVENT(slot, burst, refillSeconds): for a widget the PERSON drives from the device (a wall switch, a
// button) and that is idle most of the time. Put it next to WIDGETER_SLOTS like WIDGETER_TELEMETRY:
//   WIDGETER_EVENT("button", 30, 60);   // up to 30 quick updates go out at once, then one more every 60 seconds
// The slot starts with `burst` updates in hand and earns one more every `refillSeconds`, up to `burst` again. An update
// is sent at once while there is one in hand. When they are used up the newest value is held and sent as soon as the next
// one is earned (presses in between are not reported to the cloud; the device itself and Bluetooth still see all of
// them). The worst case in a month is about 2,678,400 / refillSeconds + burst; an event widget counts at half of that
// toward the plan (a person does not press all month), a telemetry widget counts in full. Use WIDGETER_EVENT only for
// things a person triggers at irregular times; use WIDGETER_TELEMETRY for anything that updates on a schedule.
// burst is 1 to 1000.
#define WDGR_STR2(x) #x
#define WDGR_STR(x) WDGR_STR2(x)
#define WDGR_CAT2(a, b) a##b
#define WDGR_CAT(a, b) WDGR_CAT2(a, b)

namespace wdgr {
bool declareTelemetry(const char* slot, unsigned long seconds, unsigned long burst = 1);  // by WIDGETER_TELEMETRY / _EVENT before setup()
unsigned long telemetryMinMs(const char* slot);                       // declared refill interval, or the control floor
unsigned long telemetryBurst(const char* slot);                       // declared burst, or 1
}  // namespace wdgr

#if defined(__has_attribute)
#if __has_attribute(retain)
#define WDGR_KEEP __attribute__((used, retain))
#endif
#endif
#ifndef WDGR_KEEP
#define WDGR_KEEP __attribute__((used))
#endif

#define WIDGETER_SLOTS(...)                                                                     \
  extern "C" WDGR_KEEP const char wdgr_manifest[] =                                 \
      "WDGR-MANIFEST-1{\"lib\":\"" WDGR_LIB_VERSION "\",\"fw\":\"" WIDGETER_FW_VERSION         \
      "\",\"chip\":\"" WDGR_CHIP "\",\"slots\":[" WDGR_FIRST(__VA_ARGS__, 0) WDGR_REST(__VA_ARGS__) "]}"

#define WIDGETER_EVENT(slot, burst, seconds)                                                                       \
  extern "C" WDGR_KEEP const char WDGR_CAT(wdgr_telemetry_, __COUNTER__)[] =                                       \
      "WDGR-TELEMETRY-1{\"slot\":\"" slot "\",\"s\":" WDGR_STR(seconds) ",\"b\":" WDGR_STR(burst) "}";                 \
  static const bool WDGR_CAT(wdgr_telemetry_reg_, __COUNTER__) __attribute__((unused)) = wdgr::declareTelemetry(slot, seconds, burst)

#define WIDGETER_TELEMETRY(slot, seconds)                                                                          \
  extern "C" WDGR_KEEP const char WDGR_CAT(wdgr_telemetry_, __COUNTER__)[] =                                       \
      "WDGR-TELEMETRY-1{\"slot\":\"" slot "\",\"s\":" WDGR_STR(seconds) "}";                                    \
  static const bool WDGR_CAT(wdgr_telemetry_reg_, __COUNTER__) __attribute__((unused)) = wdgr::declareTelemetry(slot, seconds)

#if defined(ARDUINO_ARCH_ESP32) || defined(WDGR_HOST_STUBS)

#include <Arduino.h>
#include <functional>

typedef std::function<void(const char* value)> WidgeterCallback;

// Widget values arrive as text in whatever format the widget is configured with (for example "On" / "Off"
// for a button, or "1" / "0"). This is true for the usual spellings of "on": 1, on, true, yes, high (any case).
inline bool widgeterIsOn(const char* v) {
  if (!v) return false;
  auto eq = [](const char* a, const char* b) {
    for (; *a && *b; a++, b++) {
      char x = (*a >= 'A' && *a <= 'Z') ? (char)(*a + 32) : *a;
      if (x != *b) return false;
    }
    return *a == *b;
  };
  return eq(v, "1") || eq(v, "on") || eq(v, "true") || eq(v, "yes") || eq(v, "high");
}

enum class WidgeterEvent : uint8_t {
  Unclaimed,        // waiting to be claimed (Bluetooth open)
  Connecting,       // Wi-Fi / cloud connection in progress
  Online,           // connected to the cloud
  Offline,          // connection lost (the device keeps retrying)
  Recovery,         // recovery window opened (Bluetooth open)
  Released,         // the owner released this device; back to unclaimed
  LocalMode,        // owned, cloud off: controlled over Bluetooth only
  CloudRejected,    // the server refused this device's login; dropped to local mode (owner kept)
  SessionDisplaced  // an idle phone connection was dropped to make room for another phone
};
enum class WidgeterPower : uint8_t { Mains, Battery };
typedef std::function<void(WidgeterEvent)> WidgeterEventCallback;

namespace wdgr { class WidgeterCore; }

class Widgeter {
 public:
  Widgeter();
  ~Widgeter();

  // Register the handler for a widget slot. It runs on the loop() task whenever the app (or a
  // nearby phone over Bluetooth) changes the widget.
  void onWidget(const char* slot, WidgeterCallback cb);

  // Send a value to a widget. Safe to call often; the last value per slot is kept while offline. A widget
  // declared with WIDGETER_TELEMETRY is sent at most once per its declared interval; other widgets at most once
  // every 2 seconds. A publish that comes too soon is held and the newest value goes out when the time is up.
  void publish(const char* slot, const char* value);
  void publish(const char* slot, int value);
  void publish(const char* slot, long value);
  void publish(const char* slot, float value, int decimals = 1);
  void publish(const char* slot, bool value);

  void setStatusLed(int pin, bool activeHigh = true);
  void setResetButton(int pin, bool activeLow = true);  // hold 3 s: recovery, 10 s: factory reset
  void setLocalControl(bool enabledByDefault = true);   // phones nearby may control the device over Bluetooth (default on)
  void setPower(WidgeterPower p);                       // Battery: the app does not offer automatic Bluetooth connection
  void onEvent(WidgeterEventCallback cb);
  void setDebug(Print& out);                            // e.g. widgeter.setDebug(Serial); prints what the library is doing

  bool begin();
  void loop();

  bool online() const;
  bool claimed() const;       // owned: claimed by someone (same as owned())
  bool owned() const;
  bool cloudEnabled() const;  // owned and connecting to the cloud
  const char* deviceId() const;

 private:
  wdgr::WidgeterCore* core_;
};

// One global instance, like Serial.
extern Widgeter widgeter;

#endif  // ARDUINO_ARCH_ESP32
