#include "wdgr_identity.h"

#include <ArduinoJson.h>
#include <string.h>

#include "wdgr_crypto.h"

namespace wdgr {

static void copyStr(char* dst, const char* src, size_t cap) {
  if (!src) src = "";
  strncpy(dst, src, cap - 1);
  dst[cap - 1] = '\0';
}

bool parseIdentity(const uint8_t* block, size_t len, Identity& out) {
  memset((void*)&out, 0, sizeof(out));
  if (!block || len < 12 || memcmp(block, "WDGR", 4) != 0 || block[4] != 1) return false;
  size_t bodyLen = (size_t)block[6] | ((size_t)block[7] << 8);
  if (8 + bodyLen + 4 > len) return false;
  uint32_t want = (uint32_t)block[8 + bodyLen] | ((uint32_t)block[9 + bodyLen] << 8) |
                  ((uint32_t)block[10 + bodyLen] << 16) | ((uint32_t)block[11 + bodyLen] << 24);
  if (crc32(block, 8 + bodyLen) != want) return false;

  JsonDocument doc;
  if (deserializeJson(doc, (const char*)block + 8, bodyLen)) return false;
  const char* deviceId = doc["device_id"] | "";
  const char* unitKey = doc["unit_key"] | "";
  if (strlen(deviceId) != DEVICE_ID_LEN - 1) return false;
  if (fromHex(unitKey, out.unitKey, UNIT_KEY_LEN) != (int)UNIT_KEY_LEN) return false;
  copyStr(out.deviceId, deviceId, sizeof(out.deviceId));
  copyStr(out.productId, doc["product_id"] | "", sizeof(out.productId));
  copyStr(out.role, doc["role"] | "", sizeof(out.role));
  copyStr(out.kitId, doc["kit_id"] | "", sizeof(out.kitId));
  copyStr(out.releaseId, doc["release_id"] | "", sizeof(out.releaseId));
  copyStr(out.host, doc["host"] | "widgeter.io", sizeof(out.host));
  out.port = (uint16_t)(doc["port"] | 8883);
  copyStr(out.blePrefix, doc["ble_prefix"] | "WDGR", sizeof(out.blePrefix));
  out.valid = true;
  return true;
}

void bleName(const Identity& id, char* out, size_t cap) {
  size_t n = strlen(id.deviceId);
  const char* tail = id.deviceId + (n > 6 ? n - 6 : 0);
  size_t w = 0;
  for (const char* p = id.blePrefix; *p && w + 1 < cap; p++) out[w++] = *p;
  if (w + 1 < cap) out[w++] = '-';
  for (const char* p = tail; *p && w + 1 < cap; p++) out[w++] = (*p >= 'a' && *p <= 'z') ? *p - 32 : *p;
  out[w] = '\0';
}

}  // namespace wdgr
