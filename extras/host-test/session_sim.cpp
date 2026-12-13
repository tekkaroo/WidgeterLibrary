// Desktop simulator of a Widgeter device's Bluetooth side. Line protocol on stdin/stdout:
//   C <s> <hex>   app chunk into session s (0/1)       -> emits "O <s> <hex>" per device chunk
//   R <s>         disconnect session s
//   T <ms>        set clock, runs tick()
//   P             finish the pending config test (scripted by SSID: "good", "nowifi", "badpass")
//   M <s> <slot> <val>  local widget change (pushValue to subscribed sessions)
//   Q             print state: "S committed=<n> relay=<v> ssid=<..>"
//   MODE <cfg> <local>  set allowConfig/allowLocal (0/1)
//   ST <unclaimed|local|cloud> <recovery> <online> <sessions>  device state; also sets allowConfig/allowLocal
//   ZC <0|1>    whether stored cloud credentials exist (for cloud_on)
//   A <s>         link connected: touch(now)           X <s>  print "S idle=<0|1>"
//   Y <s>         notifyDisplaced                      B <s>  markBusy         US <s>  pushStatus
#include <ArduinoJson.h>
#include <stdio.h>
#include <string.h>
#include <map>
#include <string>
#include "../../src/wdgr_session.h"
using namespace wdgr;

static uint8_t KEY[16] = {1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16};
struct Host;
struct Host : SessionHost {
  bool cfg = true, local = true;
  std::string st = "unclaimed";
  bool recov = false, onl = false, hasCreds = false;
  int nSessions = 0, localCommits = 0, cloudOffs = 0, cloudOns = 0;
  bool hasStaged = false; uint8_t staged[16]; Session* stagedBy = nullptr;
  bool modal = false;  // set by ST: from then on config/local permissions follow the state
  void recalc() { if (!modal) return; cfg = st != "cloud" || recov; local = st != "unclaimed"; }
  uint32_t rnd = 1;
  std::map<std::string, std::string> widgets{{"relay", "0"}, {"dimmer", "50"}};
  Session* pending = nullptr;
  ConfigRequest pendingReq;
  ConfigRequest tested;
  int committed = 0;
  std::string wifiName;
  void fillRandom(uint8_t* o, size_t n) override { for (size_t i = 0; i < n; i++) { rnd = rnd * 1664525u + 1013904223u; o[i] = rnd >> 24; } }
  const uint8_t* unitKey() override { return KEY; }
  const char* deviceId() override { return "ABCDEFGHJK"; }
  const char* role() override { return "main"; }
  const char* productId() override { return "prod1"; }
  const char* stateName() override { return st.c_str(); }
  bool recovery() override { return recov; }
  bool online() override { return onl; }
  const char* power() override { return "mains"; }
  int openSessions() override { return nSessions; }
  bool stageRekey(Session* s, const uint8_t k[UNIT_KEY_LEN], char*, size_t) override { memcpy(staged, k, 16); hasStaged = true; stagedBy = s; return true; }
  bool commitLocal(Session*, char* err, size_t cap) override {
    if (st == "unclaimed" && !hasStaged) { snprintf(err, cap, "rekey_required"); return false; }
    if (hasStaged) { memcpy(KEY, staged, 16); hasStaged = false; stagedBy = nullptr; }
    st = "local"; localCommits++; recalc(); return true;
  }
  bool cloudOff(char* err, size_t cap) override {
    if (st == "local") return true;
    if (st != "cloud") { snprintf(err, cap, "bad_state"); return false; }
    st = "local"; cloudOffs++; recalc(); return true;
  }
  bool cloudOn(char* err, size_t cap) override {
    if (st == "cloud") return true;
    if (st != "local" || !hasCreds) { snprintf(err, cap, "no_credentials"); return false; }
    st = "cloud"; cloudOns++; recalc(); return true;
  }
  void sessionEnded(Session* s, bool) override { if (stagedBy == s) { hasStaged = false; stagedBy = nullptr; } }
  bool allowConfig() override { return cfg; }
  bool allowLocal() override { return local; }
  bool allowWifi() override { return local; }
  const char* ssid() override { return wifiName.c_str(); }
  bool startConfigTest(Session* s, const ConfigRequest& r, char* err, size_t cap) override {
    if (r.hasMqtt && strlen(r.mqttPassword) < 4) { snprintf(err, cap, "short"); return false; }
    pending = s; pendingReq = r; return true;
  }
  bool commitConfig(Session*, char*, size_t) override {
    committed++; wifiName = tested.ssid;
    if (hasStaged) { memcpy(KEY, staged, 16); hasStaged = false; stagedBy = nullptr; }
    return true;
  }
  bool widgetSet(const char* slot, const char* v, char* err, size_t cap) override {
    auto it = widgets.find(slot);
    if (it == widgets.end()) { snprintf(err, cap, "unknown_slot"); return false; }
    it->second = v; return true;
  }
  bool widgetGet(const char* slot, char* out, size_t cap) override {
    auto it = widgets.find(slot); if (it == widgets.end()) return false;
    snprintf(out, cap, "%s", it->second.c_str()); return true;
  }
  void widgetList(WidgetVisitor f, void* c) override { for (auto& kv : widgets) f(c, kv.first.c_str(), kv.second.c_str()); }
};

static Host host;
static Throttle throttle = {0, 0};
static Session sess[2];
static void sink(void* ctx, const uint8_t* d, size_t n) {
  printf("O %d ", (int)(intptr_t)ctx);
  for (size_t i = 0; i < n; i++) printf("%02x", d[i]);
  printf("\n");
}
static uint32_t now = 0;

int main() {
  for (int i = 0; i < 2; i++) { sess[i].init(&host, &throttle, sink, (void*)(intptr_t)i); sess[i].setMaxChunk(40); }
  char line[8192];
  while (fgets(line, sizeof line, stdin)) {
    line[strcspn(line, "\r\n")] = 0;
    if (line[0] == 'C') {
      int s; static char hex[8000]; sscanf(line, "C %d %7999s", &s, hex);
      uint8_t buf[4000]; int n = fromHex(hex, buf, sizeof buf);
      sess[s].onChunk(buf, n, now);
    } else if (line[0] == 'R') { int s; sscanf(line, "R %d", &s); sess[s].reset(); }
    else if (line[0] == 'T') { sscanf(line, "T %u", &now); sess[0].tick(now); sess[1].tick(now); }
    else if (line[0] == 'P') {
      if (host.pending) {
        Session* s = host.pending; host.pending = nullptr;
        const char* ss = host.pendingReq.ssid;
        if (host.pendingReq.hasWifi) {
          s->testProgress("wifi");
          if (!strcmp(ss, "nowifi")) { s->testResult(false, "wifi_not_found"); printf("D\n"); fflush(stdout); continue; }
          if (!strcmp(ss, "badpass")) { s->testResult(false, "wifi_auth_failed"); printf("D\n"); fflush(stdout); continue; }
          s->testProgress("time");
        }
        if (host.pendingReq.hasMqtt) s->testProgress("mqtt");
        host.tested = host.pendingReq;
        s->testResult(true, nullptr);
      }
      printf("D\n");
    } else if (line[0] == 'M' && line[1] == ' ') {
      int s; char slot[40], val[40]; sscanf(line, "M %d %39s %39s", &s, slot, val);
      host.widgets[slot] = val;
      for (int i = 0; i < 2; i++) if (i != s) sess[i].pushValue(slot, val);
    } else if (!strncmp(line, "MODE", 4)) { int a, b; sscanf(line, "MODE %d %d", &a, &b); host.cfg = a; host.local = b; }
    else if (!strncmp(line, "ST ", 3)) {
      char name[16]; int r, o, n; sscanf(line, "ST %15s %d %d %d", name, &r, &o, &n);
      host.st = name; host.recov = r; host.onl = o; host.nSessions = n;
      host.modal = true; host.recalc();
    }
    else if (!strncmp(line, "ZC ", 3)) { int a; sscanf(line, "ZC %d", &a); host.hasCreds = a; }
    else if (line[0] == 'A' && line[1] == ' ') { int s; sscanf(line, "A %d", &s); sess[s].touch(now); }
    else if (line[0] == 'X' && line[1] == ' ') { int s; sscanf(line, "X %d", &s); printf("S idle=%d\n", (int)sess[s].idle(now)); }
    else if (line[0] == 'Y' && line[1] == ' ') { int s; sscanf(line, "Y %d", &s); sess[s].notifyDisplaced(); }
    else if (line[0] == 'B' && line[1] == ' ') { int s; sscanf(line, "B %d", &s); sess[s].markBusy(); }
    else if (!strncmp(line, "US ", 3)) { int s; sscanf(line, "US %d", &s); sess[s].pushStatus(); }
    else if (line[0] == 'W' && line[1] == ' ') { char n[64] = ""; sscanf(line, "W %63s", n); host.wifiName = strcmp(n, "-") ? n : ""; }   // test aid: set the saved Wi-Fi name ("-" = none)
    else if (line[0] == 'K' && line[1] == ' ') { char hex[64]; if (sscanf(line, "K %63s", hex) == 1) fromHex(hex, KEY, 16); }   // test aid: set the device's unit key
    else if (line[0] == 'Q') printf("S committed=%d relay=%s ssid=%s local=%d st=%s off=%d on=%d staged=%d key=%02x\n", host.committed, host.widgets["relay"].c_str(), host.wifiName.c_str(), host.localCommits, host.st.c_str(), host.cloudOffs, host.cloudOns, (int)host.hasStaged, KEY[0]);
    fflush(stdout);
  }
}
