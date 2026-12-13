// Widgeter - the identity block written by the web flasher into the `wdgr_id` flash partition.
//   bytes 0-3  "WDGR"        bytes 4  format version (1)      byte 5  reserved
//   bytes 6-7  JSON length (little endian)   then the JSON body, then CRC32 (little endian)
//   of everything before it; the rest of the 4096-byte partition is 0xFF.
// The JSON body is {"v":1,"device_id","unit_key","product_id","role","kit_id","release_id",
// "host","port","ble_prefix"}. See the products design doc, section 4.
#pragma once
#include "wdgr_limits.h"

namespace wdgr {

struct Identity {
  bool valid;
  char deviceId[DEVICE_ID_LEN];
  uint8_t unitKey[UNIT_KEY_LEN];
  char productId[ID_LEN];
  char role[ID_LEN];
  char kitId[KIT_ID_LEN];
  char releaseId[ID_LEN];
  char host[HOST_LEN];
  uint16_t port;
  char blePrefix[9];
};

// Parses and verifies (magic, version, length, CRC) an identity block. out.valid is false on failure.
bool parseIdentity(const uint8_t* block, size_t len, Identity& out);

// BLE / device name: prefix + "-" + last 6 characters of the device id, upper-cased.
void bleName(const Identity& id, char* out, size_t cap);

}  // namespace wdgr
