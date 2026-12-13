// Widgeter - parsing and building of the small JSON messages the device exchanges with the
// server over MQTT (manifest, system commands, status), plus topic helpers. Pure C++.
#pragma once
#include "wdgr_limits.h"

namespace wdgr {

// ---- manifest: d/{deviceId}/manifest (retained). Tells the device who owns it and which
// control id belongs to which slot. {"v":1,"user_id","kit_id","role","widgets":{slot:controlId}}
struct Manifest {
  bool valid;
  char userId[USER_ID_LEN];
  char kitId[KIT_ID_LEN];
  char role[ID_LEN];
  uint8_t count;
  char slot[WDGR_MAX_SLOTS][SLOT_LEN];
  char controlId[WDGR_MAX_SLOTS][CONTROL_ID_LEN];
};
bool parseManifest(const char* json, size_t len, Manifest& out);
bool manifestSame(const Manifest& a, const Manifest& b);
int manifestFindSlot(const Manifest& m, const char* slot);  // index or -1
// Writes the manifest as JSON (for the NVS cache). Returns length, or 0 if it does not fit.
size_t manifestToJson(const Manifest& m, char* out, size_t cap);

// ---- topics
bool topicWidget(char* out, size_t cap, const Manifest& m, const char* deviceId, int slotIndex, bool updates);
bool topicSystem(char* out, size_t cap, const char* deviceId, const char* leaf);  // sys | manifest | status

// ---- system commands: d/{deviceId}/sys  {"cmd","id",...}
enum class SysCmd : uint8_t { Unknown, Release, Rekey, Recovery, Reboot, LocalControl, CloudOff, Update };
struct SysCommand {
  SysCmd cmd;
  char id[17];
  char cmdName[17];
  uint8_t unitKey[UNIT_KEY_LEN];  // rekey
  bool hasUnitKey;
  bool localControl;              // local_control
};
bool parseSysCommand(const char* json, size_t len, SysCommand& out);
// {"ack":"<id>","ok":true} or {"ack":"<id>","ok":false,"err":"<err>"}
size_t buildAck(const char* id, bool ok, const char* err, char* out, size_t cap);

// ---- status: d/{deviceId}/status (retained)
size_t buildStatus(bool online, const char* fw, const char* lib, const char* release, int rssi,
                   bool localControl, char* out, size_t cap);

}  // namespace wdgr
