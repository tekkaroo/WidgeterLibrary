#include "wdgr_model.h"

#include <ArduinoJson.h>
#include <stdio.h>
#include <string.h>

#include "wdgr_crypto.h"

namespace wdgr {

static void copyStr(char* dst, const char* src, size_t cap) {
  if (!src) src = "";
  strncpy(dst, src, cap - 1);
  dst[cap - 1] = '\0';
}

// Ids that end up inside MQTT topics must not contain topic separators or wildcards.
static bool safeId(const char* s) {
  if (!s || !*s) return false;
  for (; *s; s++) {
    char c = *s;
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '-' || c == '_')) return false;
  }
  return true;
}

bool parseManifest(const char* json, size_t len, Manifest& out) {
  memset((void*)&out, 0, sizeof(out));
  JsonDocument doc;
  if (deserializeJson(doc, json, len) || !doc.is<JsonObject>()) return false;
  if ((doc["v"] | 0) != 1) return false;
  const char* user = doc["user_id"] | "";
  if (!safeId(user) || strlen(user) >= USER_ID_LEN) return false;
  copyStr(out.userId, user, sizeof(out.userId));
  copyStr(out.kitId, doc["kit_id"] | "", sizeof(out.kitId));
  copyStr(out.role, doc["role"] | "", sizeof(out.role));
  JsonObject w = doc["widgets"].as<JsonObject>();
  if (w.isNull()) return false;
  for (JsonPair kv : w) {
    if (out.count >= WDGR_MAX_SLOTS) break;
    const char* id = kv.value().as<const char*>();
    if (!id || !safeId(id) || strlen(id) >= CONTROL_ID_LEN || strlen(kv.key().c_str()) >= SLOT_LEN) return false;
    copyStr(out.slot[out.count], kv.key().c_str(), SLOT_LEN);
    copyStr(out.controlId[out.count], id, CONTROL_ID_LEN);
    out.count++;
  }
  out.valid = true;
  return true;
}

bool manifestSame(const Manifest& a, const Manifest& b) {
  if (a.valid != b.valid || a.count != b.count || strcmp(a.userId, b.userId) != 0) return false;
  for (uint8_t i = 0; i < a.count; i++) {
    if (strcmp(a.slot[i], b.slot[i]) != 0 || strcmp(a.controlId[i], b.controlId[i]) != 0) return false;
  }
  return true;
}

int manifestFindSlot(const Manifest& m, const char* slot) {
  for (uint8_t i = 0; i < m.count; i++) {
    if (strcmp(m.slot[i], slot) == 0) return i;
  }
  return -1;
}

size_t manifestToJson(const Manifest& m, char* out, size_t cap) {
  JsonDocument doc;
  doc["v"] = 1;
  doc["user_id"] = m.userId;
  doc["kit_id"] = m.kitId;
  doc["role"] = m.role;
  JsonObject w = doc["widgets"].to<JsonObject>();
  for (uint8_t i = 0; i < m.count; i++) w[m.slot[i]] = m.controlId[i];
  size_t need = measureJson(doc);
  if (need + 1 > cap) return 0;
  return serializeJson(doc, out, cap);
}

bool topicWidget(char* out, size_t cap, const Manifest& m, const char* deviceId, int slotIndex, bool updates) {
  if (slotIndex < 0 || slotIndex >= m.count || !m.valid || !safeId(deviceId)) return false;
  int n = snprintf(out, cap, "u/%s/d/%s/w/%s/%s", m.userId, deviceId, m.controlId[slotIndex], updates ? "updates" : "config");
  return n > 0 && (size_t)n < cap;
}

bool topicSystem(char* out, size_t cap, const char* deviceId, const char* leaf) {
  if (!safeId(deviceId)) return false;
  int n = snprintf(out, cap, "d/%s/%s", deviceId, leaf);
  return n > 0 && (size_t)n < cap;
}

bool parseSysCommand(const char* json, size_t len, SysCommand& out) {
  memset((void*)&out, 0, sizeof(out));
  out.cmd = SysCmd::Unknown;
  JsonDocument doc;
  if (deserializeJson(doc, json, len) || !doc.is<JsonObject>()) return false;
  const char* cmd = doc["cmd"] | "";
  copyStr(out.cmdName, cmd, sizeof(out.cmdName));
  copyStr(out.id, doc["id"] | "", sizeof(out.id));
  if (!strcmp(cmd, "release")) out.cmd = SysCmd::Release;
  else if (!strcmp(cmd, "rekey")) {
    out.cmd = SysCmd::Rekey;
    out.hasUnitKey = fromHex(doc["unit_key"] | "", out.unitKey, UNIT_KEY_LEN) == (int)UNIT_KEY_LEN;
  }
  else if (!strcmp(cmd, "recovery")) out.cmd = SysCmd::Recovery;
  else if (!strcmp(cmd, "reboot")) out.cmd = SysCmd::Reboot;
  else if (!strcmp(cmd, "local_control")) {
    out.cmd = SysCmd::LocalControl;
    out.localControl = doc["enabled"] | true;
  }
  else if (!strcmp(cmd, "cloud_off")) out.cmd = SysCmd::CloudOff;
  else if (!strcmp(cmd, "update")) out.cmd = SysCmd::Update;
  return true;
}

size_t buildAck(const char* id, bool ok, const char* err, char* out, size_t cap) {
  JsonDocument doc;
  doc["ack"] = id;
  doc["ok"] = ok;
  if (!ok && err) doc["err"] = err;
  if (measureJson(doc) + 1 > cap) return 0;
  return serializeJson(doc, out, cap);
}

size_t buildStatus(bool online, const char* fw, const char* lib, const char* release, int rssi,
                   bool localControl, char* out, size_t cap) {
  JsonDocument doc;
  doc["online"] = online;
  if (online) {
    doc["fw"] = fw;
    doc["lib"] = lib;
    doc["release"] = release;
    doc["rssi"] = rssi;
    doc["local"] = localControl;
    static const char* const feats[] = WDGR_FEATURE_LIST;
    JsonArray fa = doc["feat"].to<JsonArray>();
    for (const char* f : feats) fa.add(f);
  }
  if (measureJson(doc) + 1 > cap) return 0;
  return serializeJson(doc, out, cap);
}

}  // namespace wdgr
