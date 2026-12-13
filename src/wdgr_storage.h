// Widgeter - persistent settings (everything the device learns after flashing).
// Portable: a Persist is a plain struct with (de)serialization to a compact blob (CRC protected).
// The ESP32 glue stores the blob in NVS; the host tests keep it in RAM.
#pragma once
#include "wdgr_limits.h"

namespace wdgr {

struct Persist {
  bool hasWifi;
  char ssid[SSID_LEN];
  char wifiPass[WIFI_PASS_LEN];
  bool hasMqtt;
  char mqttPassword[MQTT_PASS_LEN];
  char mqttHost[HOST_LEN];   // empty = use the identity block
  uint16_t mqttPort;         // 0 = use the identity block
  bool hasUnitKey;           // a rotated unit key replaces the flashed one
  uint8_t unitKey[UNIT_KEY_LEN];
  bool localControl;
  bool owned;                // claimed; survives cloud changes, cleared by release / factory reset
  bool cloudEnabled;         // connect to Wi-Fi and the server (needs hasWifi && hasMqtt)
};

void persistClear(Persist& p);
// Blob format: "WP" ver(1) len(u16 LE) JSON crc32(LE). Returns bytes written, 0 if cap too small.
size_t persistSerialize(const Persist& p, uint8_t* out, size_t cap);
bool persistParse(const uint8_t* blob, size_t len, Persist& out);
static const size_t PERSIST_BLOB_MAX = 640;

}  // namespace wdgr
