#include "wdgr_storage.h"
#include "wdgr_crypto.h"
#include <ArduinoJson.h>
#include <string.h>

namespace wdgr {

void persistClear(Persist& p) { memset(&p, 0, sizeof(p)); }

size_t persistSerialize(const Persist& p, uint8_t* out, size_t cap) {
  JsonDocument doc;
  if (p.hasWifi) { doc["ssid"] = p.ssid; doc["wp"] = p.wifiPass; }
  if (p.hasMqtt) { doc["mp"] = p.mqttPassword; if (p.mqttHost[0]) doc["mh"] = p.mqttHost; if (p.mqttPort) doc["mt"] = p.mqttPort; }
  if (p.hasUnitKey) { char hex[UNIT_KEY_LEN * 2 + 1]; toHex(p.unitKey, UNIT_KEY_LEN, hex); doc["uk"] = hex; }
  if (p.localControl) doc["lc"] = 1;
  if (p.owned) doc["ow"] = 1;
  if (p.cloudEnabled) doc["ce"] = 1;
  if (cap < 9) return 0;
  size_t n = serializeJson(doc, (char*)out + 5, cap - 9);
  if (n == 0 || n >= cap - 9) return 0;
  out[0] = 'W'; out[1] = 'P'; out[2] = 1; out[3] = (uint8_t)n; out[4] = (uint8_t)(n >> 8);
  uint32_t crc = crc32(out, 5 + n);
  for (int i = 0; i < 4; i++) out[5 + n + i] = (uint8_t)(crc >> (8 * i));
  return 5 + n + 4;
}

static bool copyField(JsonVariantConst v, char* dst, size_t cap) {
  const char* s = v | "";
  if (strlen(s) >= cap) return false;
  strcpy(dst, s);
  return true;
}

bool persistParse(const uint8_t* b, size_t len, Persist& out) {
  persistClear(out);
  if (len < 9 || b[0] != 'W' || b[1] != 'P' || b[2] != 1) return false;
  size_t n = b[3] | (b[4] << 8);
  if (5 + n + 4 > len) return false;
  uint32_t crc = b[5 + n] | (b[6 + n] << 8) | (b[7 + n] << 16) | ((uint32_t)b[8 + n] << 24);
  if (crc != crc32(b, 5 + n)) return false;
  JsonDocument doc;
  if (deserializeJson(doc, (const char*)b + 5, n)) return false;
  Persist p;
  persistClear(p);
  if (!doc["ssid"].isNull()) {
    if (!copyField(doc["ssid"], p.ssid, sizeof(p.ssid)) || !copyField(doc["wp"], p.wifiPass, sizeof(p.wifiPass))) return false;
    p.hasWifi = p.ssid[0] != '\0';
  }
  if (!doc["mp"].isNull()) {
    if (!copyField(doc["mp"], p.mqttPassword, sizeof(p.mqttPassword)) || !copyField(doc["mh"], p.mqttHost, sizeof(p.mqttHost))) return false;
    p.mqttPort = (uint16_t)(doc["mt"] | 0);
    p.hasMqtt = p.mqttPassword[0] != '\0';
  }
  if (!doc["uk"].isNull()) {
    const char* hex = doc["uk"] | "";
    p.hasUnitKey = fromHex(hex, p.unitKey, UNIT_KEY_LEN) == (int)UNIT_KEY_LEN;
  }
  p.localControl = (doc["lc"] | 0) != 0;
  if (doc["ow"].isNull()) {
    // Saved before the owned/cloud flags existed: a device with both credentials was claimed and on the cloud.
    p.owned = p.cloudEnabled = p.hasWifi && p.hasMqtt;
  } else {
    p.owned = (doc["ow"] | 0) != 0;
    p.cloudEnabled = p.owned && (doc["ce"] | 0) != 0 && p.hasWifi && p.hasMqtt;
  }
  out = p;
  return true;
}

}  // namespace wdgr
