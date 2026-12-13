// Widgeter - compile-time sizes and protocol constants shared by all modules.
#pragma once
#include <stddef.h>
#include <stdint.h>

#ifndef WDGR_MAX_SLOTS
#define WDGR_MAX_SLOTS 16        // widget slots per device
#endif
#ifndef WDGR_MAX_MESSAGE
#define WDGR_MAX_MESSAGE 2048    // largest reassembled Bluetooth message, bytes
#endif
#ifndef WDGR_MAX_SESSIONS
#define WDGR_MAX_SESSIONS 2      // simultaneous Bluetooth sessions
#endif
// One more link than sessions: a newcomer is admitted for a moment so the device can decide whether
// to displace an idle session or answer "busy" (see PROTOCOL.md, "Session slots").
#define WDGR_MAX_LINKS (WDGR_MAX_SESSIONS + 1)
#ifndef WDGR_IDLE_MS
#define WDGR_IDLE_MS 30000       // a session with no real activity for this long may be displaced
#endif

// Publishing to the cloud is rate limited per widget slot. A slot the sketch declares with WIDGETER_TELEMETRY uses the
// interval it declared (that is the update budget the product is priced on). Any other slot (a control: a switch, a
// colour) may only echo its state, at most once per WDGR_CONTROL_MIN_MS. A publish that comes too soon is not lost:
// the latest value is kept and sent when the interval is up. WIDGETER_EVENT adds a burst: the slot may send up to
// `burst` updates back to back, then one per interval (a token bucket).
#ifndef WDGR_CONTROL_MIN_MS
#define WDGR_CONTROL_MIN_MS 2000
#endif
#define WDGR_MAX_TELEMETRY 16
#define WDGR_MAX_BURST 1000

#define WDGR_LIB_VERSION "2.1.0"

// What this library can do, reported in `status` (Bluetooth) and in the MQTT status message as "feat", so the app can tell
// units apart by capability and not only by version number. Add a name when a feature ships ("rules" for device-side
// reactions, "relay" for passing messages on); never rename one. A unit that reports no "feat" is older than 2.1.0.
//   local          Bluetooth sessions with widget get/set and subscribe
//   cloud_switch   the cloud can be turned off and on from the phone (cloud_off / cloud_on)
#define WDGR_FEATURE_LIST { "local", "cloud_switch" }

namespace wdgr {

static const size_t DEVICE_ID_LEN = 11;   // 10 chars + NUL
static const size_t ID_LEN = 21;          // product / role / release ids
static const size_t KIT_ID_LEN = 9;
static const size_t USER_ID_LEN = 21;
static const size_t CONTROL_ID_LEN = 21;
static const size_t SLOT_LEN = 51;        // widget names are up to 50 characters
static const size_t HOST_LEN = 65;
static const size_t SSID_LEN = 33;
static const size_t WIFI_PASS_LEN = 65;
static const size_t MQTT_PASS_LEN = 65;
static const size_t VALUE_LEN = 65;       // widget values handled over Bluetooth
static const size_t UNIT_KEY_LEN = 16;

static const uint8_t PROTOCOL_VERSION = 2;
static const size_t POWER_LEN = 8;
static const uint8_t FRAME_FINAL = 0x80;

}  // namespace wdgr
