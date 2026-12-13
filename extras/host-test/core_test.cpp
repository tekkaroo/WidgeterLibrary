// Runs the real Widgeter.cpp against in-memory fakes of Wi-Fi, MQTT, NVS and Bluetooth.
#include <assert.h>
#include <ArduinoJson.h>
#include <map>
#include <string>
#include <vector>
#include "../../src/Widgeter.h"
#include "../../src/wdgr_crypto.h"
#include "../../src/wdgr_ble.h"
#include "../../src/wdgr_storage.h"
#include "Preferences.h"
#include "WiFi.h"
#include "PubSubClient.h"
#include "esp_partition.h"
#include "NimBLEDevice.h"

WIDGETER_SLOTS("relay", "temp", "btn");
WIDGETER_TELEMETRY("temp", 60);
WIDGETER_EVENT("btn", 5, 60);

// ---- fakes
static uint32_t g_ms = 1000;
uint32_t millis() { return g_ms; }
void delay(uint32_t) {}
void pinMode(int, int) {}
static int g_pin[40];
void digitalWrite(int p, int v) { g_pin[p] = v; }
int digitalRead(int p) { return g_pin[p]; }
void esp_fill_random(void* o, size_t n) { memset(o, 7, n); }
static bool g_restarted = false;
void EspClass::restart() { g_restarted = true; }
EspClass ESP;
static std::map<std::string, std::string> g_nvs;
bool Preferences::begin(const char*, bool) { return true; }
size_t Preferences::getBytes(const char* k, void* b, size_t n) { auto it = g_nvs.find(k); if (it == g_nvs.end()) return 0; size_t m = it->second.size() < n ? it->second.size() : n; memcpy(b, it->second.data(), m); return m; }
size_t Preferences::putBytes(const char* k, const void* b, size_t n) { g_nvs[k] = std::string((const char*)b, n); return n; }
bool Preferences::remove(const char* k) { g_nvs.erase(k); return true; }
static wl_status_t g_wifi = WL_DISCONNECTED; static std::string g_wifiSsid; static int g_wifiBegins = 0;
void WiFiClass::mode(int) {} void WiFiClass::persistent(bool) {} void WiFiClass::setAutoReconnect(bool) {}
wl_status_t WiFiClass::status() { return g_wifi; }
void WiFiClass::begin(const char* s, const char*) { g_wifiSsid = s; g_wifiBegins++; }
void WiFiClass::disconnect(bool, bool) {} int WiFiClass::RSSI() { return -55; }
WiFiClass WiFi; void configTime(long, int, const char*, const char*) {}
void WiFiClientSecure::setCACert(const char*) {}
// MQTT
static bool g_mqttConnected = false; static int g_mqttState = 0; static std::string g_mqttPass;
static std::vector<std::pair<std::string, std::string>> g_pubs; static std::vector<std::string> g_subs;
static void (*g_cb)(char*, uint8_t*, unsigned) = nullptr; static bool g_acceptPass = true;
PubSubClient::PubSubClient(Client&) {} bool PubSubClient::setBufferSize(uint16_t) { return true; } PubSubClient& PubSubClient::setKeepAlive(uint16_t) { return *this; }
PubSubClient& PubSubClient::setCallback(void (*cb)(char*, uint8_t*, unsigned)) { g_cb = cb; return *this; }
PubSubClient& PubSubClient::setServer(const char*, uint16_t) { return *this; }
bool PubSubClient::connect(const char*, const char*, const char* pw) { g_mqttPass = pw; g_mqttConnected = g_acceptPass; g_mqttState = g_acceptPass ? 0 : 5; return g_acceptPass; }
bool PubSubClient::connect(const char* a, const char* b, const char* pw, const char*, uint8_t, bool, const char*) { return connect(a, b, pw); }
void PubSubClient::disconnect() { g_mqttConnected = false; } bool PubSubClient::connected() { return g_mqttConnected; } int PubSubClient::state() { return g_mqttState; } bool PubSubClient::loop() { return true; }
bool PubSubClient::subscribe(const char* t, uint8_t) { g_subs.push_back(t); return true; }
bool PubSubClient::publish(const char* t, const uint8_t* p, unsigned n, bool) { g_pubs.push_back({t, std::string((const char*)p, n)}); return true; }
// identity partition
static uint8_t g_ident[4096]; static esp_partition_t g_part;
const esp_partition_t* esp_partition_find_first(esp_partition_type_t, esp_partition_subtype_t, const char*) { return &g_part; }
esp_err_t esp_partition_read(const esp_partition_t*, size_t, void* b, size_t n) { memcpy(b, g_ident, n); return ESP_OK; }
// BLE: records what the device sends on each link and which links it disconnects; tests feed phone data in
// through the listener, exactly as the NimBLE transport would from poll().
struct FakeBle : wdgr::BleTransport { bool on = false; bool begun = false; wdgr::BleListener* L = nullptr;
  std::vector<std::vector<uint8_t>> outq[WDGR_MAX_LINKS]; std::vector<int> discs;
  bool begin(const char*, wdgr::BleListener* l) override { begun = true; L = l; return true; } void advertise(bool o) override { on = o; }
  bool send(int link, const uint8_t* d, size_t n) override { outq[link].push_back(std::vector<uint8_t>(d, d + n)); return true; }
  void disconnect(int link) override { discs.push_back(link); } void poll() override {} void end() override {} };
static FakeBle* g_ble = nullptr;
wdgr::BleTransport* wdgr::createNimbleTransport() { return g_ble = new FakeBle(); }

static void makeIdentity(const char* devId = "ABCDEFGHJK") {
  std::string body = std::string("{\"v\":1,\"device_id\":\"") + devId + "\",\"unit_key\":\"000102030405060708090a0b0c0d0e0f\",\"product_id\":\"prod1\",\"role\":\"main\",\"kit_id\":\"KIT00001\",\"release_id\":\"rel1\",\"host\":\"mqtt.example.io\",\"port\":8883,\"ble_prefix\":\"WDGR\"}";
  memset(g_ident, 0xff, sizeof g_ident); memcpy(g_ident, "WDGR", 4); g_ident[4] = 1; g_ident[5] = 0; g_ident[6] = body.size() & 255; g_ident[7] = body.size() >> 8;
  memcpy(g_ident + 8, body.data(), body.size()); uint32_t c = wdgr::crc32(g_ident, 8 + body.size());
  for (int i = 0; i < 4; i++) g_ident[8 + body.size() + i] = c >> (8 * i);
}
static void inject(const std::string& topic, const std::string& payload) { g_cb((char*)topic.c_str(), (uint8_t*)payload.data(), payload.size()); }
static bool published(const std::string& topic, const std::string& payload) { for (auto& p : g_pubs) if (p.first == topic && p.second == payload) return true; return false; }
static bool subscribed(const std::string& t) { for (auto& s : g_subs) if (s == t) return true; return false; }
static void run(int ms) { for (int i = 0; i < ms / 100; i++) { g_ms += 100; widgeter.loop(); } }
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); return 1; } } while (0)

int main() {
  makeIdentity();
  // Unclaimed device: no config stored -> provisioning, Bluetooth advertising, no MQTT.
  std::string last; widgeter.onEvent([&](WidgeterEvent e) { last += std::to_string((int)e) + ","; });
  std::string relay; widgeter.onWidget("relay", [&](const char* v) { relay = v; });
  widgeter.setStatusLed(2);
  CHECK(widgeter.begin());
  run(500);
  CHECK(!widgeter.claimed() && g_ble && g_ble->begun && g_ble->on && !g_mqttConnected);
  CHECK(!strcmp(widgeter.deviceId(), "ABCDEFGHJK"));

  // Pre-store a claimed config and reboot into running mode.
  wdgr::Persist p; wdgr::persistClear(p); p.hasWifi = p.hasMqtt = true; strcpy(p.ssid, "home"); strcpy(p.wifiPass, "pw"); strcpy(p.mqttPassword, "mqttsecret");
  uint8_t blob[wdgr::PERSIST_BLOB_MAX]; size_t n = wdgr::persistSerialize(p, blob, sizeof blob); g_nvs["p"] = std::string((char*)blob, n);
  // new core instance = reboot: placement-new the global
  widgeter.~Widgeter(); new (&widgeter) Widgeter(); g_pubs.clear(); g_subs.clear(); g_ble = nullptr;
  std::string relay2; int events = 0; widgeter.onEvent([&](WidgeterEvent) { events++; });
  widgeter.onWidget("relay", [&](const char* v) { relay2 = v; });
  CHECK(widgeter.begin());
  run(300);
  CHECK(widgeter.claimed() && !widgeter.online() && g_wifiBegins >= 1 && g_wifiSsid == "home");
  g_wifi = WL_CONNECTED; run(300);
  CHECK(widgeter.online() && g_mqttPass == "mqttsecret");
  CHECK(subscribed("d/ABCDEFGHJK/sys") && subscribed("d/ABCDEFGHJK/manifest"));
  CHECK(published("d/ABCDEFGHJK/status", "") == false);
  bool sawOnline = false; for (auto& pb : g_pubs) if (pb.first == "d/ABCDEFGHJK/status" && pb.second.find("\"online\":true") != std::string::npos) sawOnline = true;
  if (!sawOnline) { for (auto& pb : g_pubs) printf("pub %s %s\n", pb.first.c_str(), pb.second.c_str()); }
  CHECK(sawOnline);

  // Publish before the manifest arrives: held, then flushed.
  widgeter.publish("temp", 21.55f, 1);
  CHECK(g_pubs.size() == 1);
  inject("d/ABCDEFGHJK/manifest", "{\"v\":1,\"user_id\":\"USER1\",\"kit_id\":\"KIT00001\",\"role\":\"main\",\"widgets\":{\"relay\":\"CTRL_RELAY\",\"temp\":\"CTRL_TEMP\",\"btn\":\"CTRL_BTN\"}}");
  CHECK(published("u/USER1/d/ABCDEFGHJK/w/CTRL_TEMP/updates", "21.6") || published("u/USER1/d/ABCDEFGHJK/w/CTRL_TEMP/updates", "21.5"));
  CHECK(subscribed("u/USER1/d/ABCDEFGHJK/w/CTRL_RELAY/config"));
  // Cloud sets the relay.
  inject("u/USER1/d/ABCDEFGHJK/w/CTRL_RELAY/config", "1");
  CHECK(relay2 == "1");
  // Rate limit: a telemetry slot (declared 60 s) is sent at most once per interval, the newest value wins; a control slot
  // (not declared) may echo at most once per 2 s.
  {
    const std::string tt = "u/USER1/d/ABCDEFGHJK/w/CTRL_TEMP/updates", rt = "u/USER1/d/ABCDEFGHJK/w/CTRL_RELAY/updates";
    auto count = [&](const std::string& topic) { int c = 0; for (auto& pb : g_pubs) if (pb.first == topic) c++; return c; };
    CHECK(wdgr::telemetryMinMs("temp") == 60000UL && wdgr::telemetryMinMs("relay") == (unsigned long)WDGR_CONTROL_MIN_MS);
    CHECK(count(tt) == 1);                                                 // the held value went out when the manifest arrived
    widgeter.publish("temp", "22.0"); widgeter.publish("temp", "23.0"); widgeter.publish("temp", "24.0");
    CHECK(count(tt) == 1);                                                 // too soon: held
    run(30000); CHECK(count(tt) == 1);                                     // still inside the 60 s
    run(31000);
    CHECK(count(tt) == 2 && published(tt, "24.0") && !published(tt, "22.0") && !published(tt, "23.0"));   // one send, the newest value
    run(5000); CHECK(count(tt) == 2);                                      // nothing more to send
    widgeter.publish("temp", "25.0"); CHECK(count(tt) == 2);               // 5 s after the last send: held
    run(56000); CHECK(count(tt) == 3 && published(tt, "25.0"));
    widgeter.publish("relay", "1"); CHECK(count(rt) == 1);                 // first publish of a control goes out at once
    widgeter.publish("relay", "0"); widgeter.publish("relay", "1");
    CHECK(count(rt) == 1);                                                 // an echo within 2 s is held
    run(2100); CHECK(count(rt) == 2 && published(rt, "1"));                // one send, the newest value
    // Event slot (burst 5, one more every 60 s): quick presses go out at once until the burst is used up.
    const std::string bt = "u/USER1/d/ABCDEFGHJK/w/CTRL_BTN/updates";
    CHECK(wdgr::telemetryMinMs("btn") == 60000UL && wdgr::telemetryBurst("btn") == 5UL && wdgr::telemetryBurst("temp") == 1UL && wdgr::telemetryBurst("relay") == 1UL);
    CHECK(count(bt) == 0);
    for (int i = 1; i <= 5; i++) { widgeter.publish("btn", i % 2 ? "1" : "0"); run(200); }
    CHECK(count(bt) == 5);                                                 // five presses in one second: all sent at once
    widgeter.publish("btn", "0"); widgeter.publish("btn", "1"); widgeter.publish("btn", "0");
    CHECK(count(bt) == 5);                                                 // burst used up: held
    run(30000); CHECK(count(bt) == 5);                                     // not earned yet
    run(31000);
    CHECK(count(bt) == 6 && published(bt, "0"));                           // one earned: the newest value goes out
    widgeter.publish("btn", "1"); CHECK(count(bt) == 6);                   // still no spare send
    run(61000); CHECK(count(bt) == 7 && published(bt, "1"));
    run(5 * 60000 + 1000);                                                 // idle long enough to fill up again
    for (int i = 1; i <= 5; i++) { widgeter.publish("btn", i % 2 ? "0" : "1"); run(100); }
    CHECK(count(bt) == 12);                                                // a full burst again
    widgeter.publish("btn", "0"); CHECK(count(bt) == 12);
    run(10 * 60000);
    CHECK(count(bt) == 13);                                                // the held value went out once, nothing more
    run(10 * 60000); CHECK(count(bt) == 13);
  }
  // Commands.
  inject("d/ABCDEFGHJK/sys", "{\"cmd\":\"local_control\",\"id\":\"c1\",\"enabled\":true}");
  CHECK(published("d/ABCDEFGHJK/status", "{\"ack\":\"c1\",\"ok\":true}"));
  inject("d/ABCDEFGHJK/sys", "{\"cmd\":\"rekey\",\"id\":\"c2\",\"unit_key\":\"ffeeddccbbaa99887766554433221100\"}");
  CHECK(published("d/ABCDEFGHJK/status", "{\"ack\":\"c2\",\"ok\":true}"));
  run(300); CHECK(g_ble && g_ble->on);  // local control enabled => Bluetooth advertising while running
  inject("d/ABCDEFGHJK/sys", "{\"cmd\":\"release\",\"id\":\"c3\"}");
  CHECK(published("d/ABCDEFGHJK/status", "{\"ack\":\"c3\",\"ok\":true}"));
  run(1500); CHECK(g_restarted);
  // After release the stored password is gone, Wi-Fi kept, rotated key kept.
  wdgr::Persist q; CHECK(wdgr::persistParse((const uint8_t*)g_nvs["p"].data(), g_nvs["p"].size(), q));
  CHECK(!q.hasMqtt && q.hasWifi && q.hasUnitKey && q.unitKey[0] == 0xff && q.localControl && !q.owned && !q.cloudEnabled);  // local control defaults on

  // Rejected credentials three times -> local mode: still owned, Wi-Fi kept, server password dropped.
  widgeter.~Widgeter(); new (&widgeter) Widgeter(); g_restarted = false; g_pubs.clear(); g_subs.clear(); g_mqttConnected = false; g_ble = nullptr;
  p.hasUnitKey = false; n = wdgr::persistSerialize(p, blob, sizeof blob); g_nvs["p"] = std::string((char*)blob, n);
  g_acceptPass = false; widgeter.begin(); run(300); CHECK(widgeter.claimed() && widgeter.cloudEnabled());
  run(30000); CHECK(widgeter.claimed() && !widgeter.cloudEnabled());
  wdgr::Persist r; CHECK(wdgr::persistParse((const uint8_t*)g_nvs["p"].data(), g_nvs["p"].size(), r)); CHECK(!r.hasMqtt && r.hasWifi && r.owned && !r.cloudEnabled);
  // Server-driven cloud_off: acknowledged, then Local (owner and Wi-Fi kept, server password forgotten, cloud_on refused).
  widgeter.~Widgeter(); new (&widgeter) Widgeter(); g_restarted = false; g_pubs.clear(); g_subs.clear(); g_mqttConnected = false; g_ble = nullptr; g_wifi = WL_DISCONNECTED;
  p.hasUnitKey = false; n = wdgr::persistSerialize(p, blob, sizeof blob); g_nvs["p"] = std::string((char*)blob, n);
  g_acceptPass = true; widgeter.begin(); run(300); g_wifi = WL_CONNECTED; run(300);
  CHECK(widgeter.online() && widgeter.cloudEnabled());
  inject("d/ABCDEFGHJK/sys", "{\"cmd\":\"cloud_off\",\"id\":\"c9\"}");
  CHECK(published("d/ABCDEFGHJK/status", "{\"ack\":\"c9\",\"ok\":true}"));
  run(300); CHECK(widgeter.claimed() && !widgeter.cloudEnabled() && !widgeter.online());
  wdgr::Persist co; CHECK(wdgr::persistParse((const uint8_t*)g_nvs["p"].data(), g_nvs["p"].size(), co)); CHECK(!co.hasMqtt && co.hasWifi && co.owned && !co.cloudEnabled);
  // Reflashing as a new unit starts fresh; the same identity keeps its setup; data from before the marker existed is kept.
  {
    auto reboot = [&]() { widgeter.~Widgeter(); new (&widgeter) Widgeter(); g_pubs.clear(); g_subs.clear(); g_ble = nullptr; g_wifi = WL_DISCONNECTED; };
    wdgr::Persist q2; wdgr::persistClear(q2); q2.hasWifi = q2.hasMqtt = true; strcpy(q2.ssid, "home"); strcpy(q2.wifiPass, "pw"); strcpy(q2.mqttPassword, "s");
    uint8_t b2[wdgr::PERSIST_BLOB_MAX]; size_t m2 = wdgr::persistSerialize(q2, b2, sizeof b2);
    auto store = [&]() { g_nvs["p"] = std::string((char*)b2, m2); };
    makeIdentity(); store(); g_nvs["i"] = std::string("ABCDEFGHJK", 11);
    reboot(); CHECK(widgeter.begin()); run(200); CHECK(widgeter.claimed());                       // same identity: kept
    g_nvs.erase("i"); store();
    reboot(); CHECK(widgeter.begin()); run(200); CHECK(widgeter.claimed() && g_nvs.count("i"));      // no marker yet: kept, marker written
    makeIdentity("KLMNPQRSTV");
    reboot(); CHECK(widgeter.begin()); run(200);
    CHECK(!widgeter.claimed() && !g_nvs.count("p") && g_nvs["i"] == std::string("KLMNPQRSTV", 11));  // new identity: fresh
  }

  // ================= local / cloud modes, end to end over the fake Bluetooth link =================
  g_acceptPass = true;
  {
    // ---- a phone, as the app would drive it (handshake, encrypted envelopes), on a given link
    struct Cli {
      int link; uint8_t ku[16], enc[32], mac[32]; uint32_t cnt = 0, dcnt = 0; std::string rx; std::string chal;
      void raw(const std::string& j) {
        size_t per = 39, off = 0; uint8_t seq = 0, chunk[64];
        do { size_t n = j.size() - off < per ? j.size() - off : per; bool last = off + n >= j.size();
          chunk[0] = seq | (last ? 0x80 : 0); memcpy(chunk + 1, j.data() + off, n); g_ble->L->bleData(link, chunk, n + 1);
          off += n; seq = seq >= 127 ? 1 : seq + 1; } while (off < j.size());
      }
      std::vector<std::string> msgs() {  // reassemble what the device sent since the last call
        std::vector<std::string> out; auto& q = g_ble->outq[link];
        for (auto& c : q) { rx.append((const char*)c.data() + 1, c.size() - 1); if (c[0] & 0x80) { out.push_back(rx); rx.clear(); } }
        q.clear(); return out;
      }
      std::string open(const std::string& m) {  // decrypt a device envelope; plain messages pass through
        JsonDocument d; if (deserializeJson(d, m)) return "BADJSON";
        if (strcmp(d["op"] | "", "s")) return m;
        std::vector<uint8_t> ct(m.size()); int n = wdgr::fromHex(d["ct"] | "", ct.data(), ct.size()); if (n < 0) return "BADHEX";
        uint8_t want[32], got[32]; uint32_t c = d["c"] | 0u; wdgr::messageTag(mac, 1, c, ct.data(), n, want);
        if (wdgr::fromHex(d["tag"] | "", got, 32) != 32 || !wdgr::ctEqual(got, want, 32) || c <= dcnt) return "BADTAG";
        dcnt = c; wdgr::messageXor(enc, 1, c, ct.data(), n); return std::string((char*)ct.data(), n);
      }
      std::vector<std::string> inbox() { std::vector<std::string> o; for (auto& m : msgs()) o.push_back(open(m)); return o; }
      // Returns "" when authenticated, else the error code (or "?").
      std::string connect(const uint8_t* key, int mtuChunk = 40) {
        memcpy(ku, key, 16); cnt = dcnt = 0; rx.clear(); msgs();
        g_ble->L->bleConnected(link, mtuChunk);
        uint8_t na[16]; memset(na, 0x11, 16); char nah[33]; wdgr::toHex(na, 16, nah);
        raw(std::string("{\"op\":\"hello\",\"v\":2,\"na\":\"") + nah + "\"}");
        auto m = msgs(); if (m.empty()) return "?";
        JsonDocument d; deserializeJson(d, m[0]);
        if (strcmp(d["op"] | "", "challenge")) return d["code"] | "?";
        chal = m[0]; uint8_t nd[16]; wdgr::fromHex(d["nd"] | "", nd, 16);
        uint8_t dp[32], got[32]; wdgr::hmacLabel(ku, 16, "WDGR2/dev", na, 16, nd, 16, dp);
        if (wdgr::fromHex(d["dp"] | "", got, 32) != 32 || !wdgr::ctEqual(dp, got, 32)) return "device_proof";
        uint8_t ap[32]; wdgr::hmacLabel(ku, 16, "WDGR2/app", na, 16, nd, 16, ap); char aph[65]; wdgr::toHex(ap, 32, aph);
        raw(std::string("{\"op\":\"auth\",\"ap\":\"") + aph + "\"}");
        m = msgs(); if (m.empty()) return "?";
        deserializeJson(d, m[0]); if (strcmp(d["op"] | "", "auth_ok")) return d["code"] | "?";
        wdgr::hmacLabel(ku, 16, "WDGR2/enc", na, 16, nd, 16, enc); wdgr::hmacLabel(ku, 16, "WDGR2/mac", na, 16, nd, 16, mac);
        return "";
      }
      std::vector<std::string> req(const std::string& inner) {
        uint32_t c = ++cnt; std::vector<uint8_t> ct(inner.begin(), inner.end()); wdgr::messageXor(enc, 0, c, ct.data(), ct.size());
        uint8_t tag[32]; wdgr::messageTag(mac, 0, c, ct.data(), ct.size(), tag);
        std::string cth(ct.size() * 2 + 1, 0), tagh(65, 0); wdgr::toHex(ct.data(), ct.size(), &cth[0]); wdgr::toHex(tag, 32, &tagh[0]);
        raw("{\"op\":\"s\",\"c\":" + std::to_string(c) + ",\"ct\":\"" + cth.c_str() + "\",\"tag\":\"" + tagh.c_str() + "\"}");
        return inbox();
      }
      bool got(const std::vector<std::string>& v, const char* needle) { for (auto& s : v) if (s.find(needle) != std::string::npos) return true; return false; }
    };
    auto hexkey = [](uint8_t b, uint8_t* out) { for (int i = 0; i < 16; i++) out[i] = b; };
    uint8_t flashKey[16]; for (int i = 0; i < 16; i++) flashKey[i] = i;      // from the identity block
    uint8_t newKey[16]; hexkey(0xa0, newKey);
    std::string newKeyHex(32, 'a'); for (int i = 0; i < 32; i += 2) { newKeyHex[i] = 'a'; newKeyHex[i + 1] = '0'; }
    std::string relayVal; std::string evlog;
    auto boot = [&]() {
      widgeter.~Widgeter(); new (&widgeter) Widgeter(); g_pubs.clear(); g_subs.clear(); g_ble = nullptr; g_restarted = false;
      g_mqttConnected = false; relayVal.clear(); evlog.clear();
      widgeter.onWidget("relay", [&](const char* v) { relayVal = v; });
      widgeter.onEvent([&](WidgeterEvent e) { evlog += std::to_string((int)e) + ","; });
      return widgeter.begin();
    };
    makeIdentity(); g_nvs.clear(); g_nvs["i"] = std::string("ABCDEFGHJK", 11);

    // ---- A. fresh device claimed without the cloud: rekey, then a Wi-Fi-less commit
    g_wifi = WL_DISCONNECTED; int beginsBefore = g_wifiBegins;
    CHECK(boot()); run(300);
    CHECK(!widgeter.claimed() && g_ble && g_ble->on);
    Cli p0; p0.link = 0;
    CHECK(p0.connect(flashKey) == "");
    CHECK(p0.chal.find("\"state\":\"unclaimed\"") != std::string::npos && p0.chal.find("\"local\":false") != std::string::npos && p0.chal.find("\"power\":\"mains\"") != std::string::npos);
    CHECK(p0.got(p0.req("{\"op\":\"widget_set\",\"slot\":\"relay\",\"value\":\"1\"}"), "not_allowed"));  // not controllable before it is claimed
    CHECK(p0.got(p0.req("{\"op\":\"commit\",\"local\":true}"), "rekey_required"));
    CHECK(p0.got(p0.req("{\"op\":\"rekey\",\"key\":\"" + newKeyHex + "\"}"), "rekey_ok"));
    CHECK(p0.got(p0.req("{\"op\":\"commit\",\"local\":true}"), "commit_ok"));
    run(3000); CHECK(g_restarted);
    { wdgr::Persist z; CHECK(wdgr::persistParse((const uint8_t*)g_nvs["p"].data(), g_nvs["p"].size(), z));
      CHECK(z.owned && !z.cloudEnabled && !z.hasWifi && !z.hasMqtt && z.hasUnitKey && z.unitKey[0] == 0xa0 && z.localControl); }
    g_ble->L->bleDisconnected(0);

    // ---- A2. after the reboot: local mode, no Wi-Fi or server activity, Bluetooth control with the new key only
    CHECK(boot()); g_wifi = WL_CONNECTED; run(1000);
    CHECK(widgeter.claimed() && !widgeter.cloudEnabled() && g_ble && g_ble->on);
    CHECK(g_wifiBegins == beginsBefore && !g_mqttConnected);
    CHECK(evlog == "6,");                                                                // LocalMode
    Cli p1; p1.link = 0;
    CHECK(p1.connect(flashKey) != ""); g_ble->L->bleDisconnected(0);                       // the flashed key no longer works
    CHECK(p1.connect(newKey) == "");
    CHECK(p1.chal.find("\"state\":\"local\"") != std::string::npos && p1.chal.find("\"local\":true") != std::string::npos);
    CHECK(p1.got(p1.req("{\"op\":\"widget_set\",\"slot\":\"relay\",\"value\":\"1\"}"), "\"ok\"") && relayVal == "1");
    CHECK(p1.got(p1.req("{\"op\":\"status\"}"), "\"online\":false"));

    // ---- B. turn the cloud on with new credentials (config -> test -> commit), device restarts into the cloud
    CHECK(p1.got(p1.req("{\"op\":\"cloud_on\"}"), "no_credentials"));
    CHECK(p1.got(p1.req("{\"op\":\"config\",\"wifi\":{\"ssid\":\"home\",\"pass\":\"pw\"},\"mqtt\":{\"password\":\"srvpass\"}}"), "config_ok"));
    run(1000);
    { auto m = p1.inbox(); CHECK(p1.got(m, "test_ok")); }
    CHECK(p1.got(p1.req("{\"op\":\"commit\"}"), "commit_ok"));
    run(3000); CHECK(g_restarted);
    g_ble->L->bleDisconnected(0);
    CHECK(boot()); g_wifi = WL_CONNECTED; run(600);
    CHECK(widgeter.cloudEnabled() && widgeter.online() && g_mqttPass == "srvpass");
    { wdgr::Persist z; CHECK(wdgr::persistParse((const uint8_t*)g_nvs["p"].data(), g_nvs["p"].size(), z)); CHECK(z.owned && z.cloudEnabled && z.hasWifi && z.hasMqtt && z.unitKey[0] == 0xa0); }

    // ---- C. cloud_off over Bluetooth (works with or without internet), credentials kept; cloud_on needs none re-entered
    Cli p2; p2.link = 0;
    CHECK(p2.connect(newKey) == "");
    CHECK(p2.chal.find("\"state\":\"cloud\"") != std::string::npos && p2.chal.find("\"config\":false") != std::string::npos);
    CHECK(p2.chal.find("\"wifi\":true") != std::string::npos);
    CHECK(p2.got(p2.req("{\"op\":\"config\",\"mqtt\":{\"password\":\"x\"}}"), "not_allowed"));  // server settings are closed on the cloud
    CHECK(p2.got(p2.req("{\"op\":\"rekey\",\"key\":\"" + newKeyHex + "\"}"), "not_allowed"));
    CHECK(p2.got(p2.req("{\"op\":\"subscribe\"}"), "\"ok\""));
    g_pubs.clear();
    CHECK(p2.got(p2.req("{\"op\":\"cloud_off\"}"), "cloud_off_ok"));
    CHECK(!widgeter.cloudEnabled() && !widgeter.online() && widgeter.claimed());
    CHECK(published("d/ABCDEFGHJK/status", "") == false);
    { bool off = false; for (auto& pb : g_pubs) if (pb.first == "d/ABCDEFGHJK/status" && pb.second.find("\"online\":false") != std::string::npos) off = true; CHECK(off); }
    run(300); { auto m = p2.inbox(); CHECK(p2.got(m, "\"op\":\"status\"") && p2.got(m, "\"state\":\"local\"")); }   // subscribed phone is told
    { wdgr::Persist z; CHECK(wdgr::persistParse((const uint8_t*)g_nvs["p"].data(), g_nvs["p"].size(), z)); CHECK(z.owned && !z.cloudEnabled && z.hasWifi && z.hasMqtt); }
    run(5000); CHECK(!g_mqttConnected);                                                    // and it stays off
    CHECK(p2.got(p2.req("{\"op\":\"widget_set\",\"slot\":\"relay\",\"value\":\"0\"}"), "\"ok\"") && relayVal == "0");
    CHECK(p2.got(p2.req("{\"op\":\"cloud_on\"}"), "cloud_on_ok"));
    run(1200); CHECK(widgeter.cloudEnabled() && widgeter.online());
    { auto m = p2.inbox(); CHECK(p2.got(m, "\"state\":\"cloud\"") && p2.got(m, "\"online\":true")); }
    g_ble->L->bleDisconnected(0);

    // ---- D. the server rejects the device's login: it drops to local mode, owner kept, Bluetooth control still works
    CHECK(boot()); g_wifi = WL_CONNECTED; g_acceptPass = false; run(30000);
    CHECK(widgeter.claimed() && !widgeter.cloudEnabled());
    CHECK(evlog.find("7,") != std::string::npos);                                          // CloudRejected
    { wdgr::Persist z; CHECK(wdgr::persistParse((const uint8_t*)g_nvs["p"].data(), g_nvs["p"].size(), z)); CHECK(z.owned && !z.cloudEnabled && z.hasWifi && !z.hasMqtt && z.unitKey[0] == 0xa0); }
    Cli p3; p3.link = 0; CHECK(p3.connect(newKey) == "");
    CHECK(p3.chal.find("\"state\":\"local\"") != std::string::npos);
    CHECK(p3.got(p3.req("{\"op\":\"widget_set\",\"slot\":\"relay\",\"value\":\"1\"}"), "\"ok\""));
    CHECK(p3.got(p3.req("{\"op\":\"cloud_on\"}"), "no_credentials"));                      // needs a fresh server password
    g_acceptPass = true; g_ble->L->bleDisconnected(0);

    // ---- F. Wi-Fi-only updates: allowed whenever the owner can reach the device; they never change owner or cloud state
    auto storeState = [&](bool cloud, bool withMqtt) {
      wdgr::Persist z; wdgr::persistClear(z); z.owned = true; z.cloudEnabled = cloud; z.hasWifi = true; strcpy(z.ssid, "oldnet"); strcpy(z.wifiPass, "oldpw");
      if (withMqtt) { z.hasMqtt = true; strcpy(z.mqttPassword, "mqttsecret"); }
      z.hasUnitKey = true; memcpy(z.unitKey, newKey, 16); z.localControl = true;
      uint8_t b[wdgr::PERSIST_BLOB_MAX]; size_t n2 = wdgr::persistSerialize(z, b, sizeof b); g_nvs["p"] = std::string((char*)b, n2);
    };
    auto loadState = [&](wdgr::Persist& z) { return wdgr::persistParse((const uint8_t*)g_nvs["p"].data(), g_nvs["p"].size(), z); };
    // F1. healthy cloud device: new network tested (including the server), saved, device restarts and comes back online
    storeState(true, true); g_acceptPass = true; g_wifi = WL_DISCONNECTED;
    CHECK(boot()); run(300); g_wifi = WL_CONNECTED; run(600); CHECK(widgeter.cloudEnabled() && widgeter.online() && g_wifiSsid == "oldnet");
    Cli w; w.link = 0; CHECK(w.connect(newKey) == "");
    CHECK(w.chal.find("\"config\":false") != std::string::npos && w.chal.find("\"wifi\":true") != std::string::npos);
    CHECK(w.got(w.req("{\"op\":\"status\"}"), "\"ssid\":\"oldnet\""));
    CHECK(w.got(w.req("{\"op\":\"config\",\"wifi\":{\"ssid\":\"newnet\",\"pass\":\"newpw\"},\"mqtt\":{\"password\":\"x\"}}"), "not_allowed"));
    CHECK(w.got(w.req("{\"op\":\"config\",\"wifi\":{\"ssid\":\"newnet\",\"pass\":\"newpw\"}}"), "config_ok"));
    run(1500); { auto m = w.inbox(); CHECK(w.got(m, "\"step\":\"mqtt\"") && w.got(m, "test_ok")); }
    { wdgr::Persist z; CHECK(loadState(z) && !strcmp(z.ssid, "oldnet")); }                  // nothing saved until commit
    CHECK(w.got(w.req("{\"op\":\"commit\"}"), "commit_ok")); run(3000); CHECK(g_restarted);
    { wdgr::Persist z; CHECK(loadState(z) && !strcmp(z.ssid, "newnet") && z.owned && z.cloudEnabled && !strcmp(z.mqttPassword, "mqttsecret") && z.unitKey[0] == 0xa0); }
    g_ble->L->bleDisconnected(0);
    g_wifi = WL_DISCONNECTED; CHECK(boot()); run(300); g_wifi = WL_CONNECTED; run(600); CHECK(widgeter.cloudEnabled() && widgeter.online() && g_wifiSsid == "newnet");
    // F2. a wrong password fails the test and the device stays on the old network and online
    Cli w2; w2.link = 0; CHECK(w2.connect(newKey) == "");
    g_wifi = WL_CONNECT_FAILED;
    CHECK(w2.got(w2.req("{\"op\":\"config\",\"wifi\":{\"ssid\":\"badnet\",\"pass\":\"nope\"}}"), "config_ok"));
    run(1000); { auto m = w2.inbox(); CHECK(w2.got(m, "wifi_auth_failed")); }
    CHECK(w2.got(w2.req("{\"op\":\"commit\"}"), "bad_state"));                           // cannot commit a failed test
    run(16000); CHECK(g_wifiSsid == "newnet");                                              // retries the saved network
    g_wifi = WL_CONNECTED; run(15000);
    CHECK(widgeter.cloudEnabled() && widgeter.online() && g_wifiSsid == "newnet");
    { wdgr::Persist z; CHECK(loadState(z) && !strcmp(z.ssid, "newnet")); }
    g_ble->L->bleDisconnected(0);
    // F3. cloud switched off with credentials kept: the Wi-Fi changes without the server being tested or turned on
    storeState(false, true); g_acceptPass = false; g_wifi = WL_CONNECTED;
    CHECK(boot()); run(600); CHECK(widgeter.claimed() && !widgeter.cloudEnabled() && !g_mqttConnected);
    Cli w3; w3.link = 0; CHECK(w3.connect(newKey) == "");
    CHECK(w3.got(w3.req("{\"op\":\"config\",\"wifi\":{\"ssid\":\"net3\",\"pass\":\"pw3\"}}"), "config_ok"));
    run(1500); { auto m = w3.inbox(); CHECK(w3.got(m, "test_ok") && !w3.got(m, "\"step\":\"mqtt\"")); }  // server not needed
    CHECK(w3.got(w3.req("{\"op\":\"commit\"}"), "commit_ok")); run(3000); CHECK(g_restarted);
    { wdgr::Persist z; CHECK(loadState(z) && !strcmp(z.ssid, "net3") && z.owned && !z.cloudEnabled && z.hasMqtt); }
    g_ble->L->bleDisconnected(0);
    CHECK(boot()); run(2000); CHECK(widgeter.claimed() && !widgeter.cloudEnabled() && !g_mqttConnected);
    g_acceptPass = true;

    // ---- E. session slots: the phone idle the longest is displaced; with none idle the newcomer gets "busy"
    CHECK(boot()); g_wifi = WL_CONNECTED; run(300);
    Cli s0, s1, s2; s0.link = 0; s1.link = 1; s2.link = 2;
    CHECK(s0.connect(newKey) == ""); run(1000);
    CHECK(s1.connect(newKey) == "");
    run(WDGR_IDLE_MS + 1000);                                                              // both sessions idle
    CHECK(s2.connect(newKey) == "");                                                       // a third phone connects: gets in
    { auto m = s0.inbox(); CHECK(s0.got(m, "displaced")); }                                // s0 was idle the longest
    { auto m = s1.inbox(); CHECK(!s1.got(m, "displaced")); }
    CHECK(evlog.find("8,") != std::string::npos);                                          // SessionDisplaced
    CHECK(g_ble->discs.empty()); run(400); CHECK(g_ble->discs.size() == 1 && g_ble->discs[0] == 0);
    g_ble->L->bleDisconnected(0);
    CHECK(s1.got(s1.req("{\"op\":\"widget_get\",\"slot\":\"relay\"}"), "\"value\""));      // real activity on both remaining sessions
    CHECK(s2.got(s2.req("{\"op\":\"widget_get\",\"slot\":\"relay\"}"), "\"value\""));
    g_ble->discs.clear();
    CHECK(s0.connect(newKey) == "busy");                                                   // nobody is idle
    CHECK(g_ble->discs.empty()); run(3200); CHECK(g_ble->discs.size() == 1 && g_ble->discs[0] == 0);
    g_ble->L->bleDisconnected(0);
    CHECK(s1.got(s1.req("{\"op\":\"ping\"}"), "pong"));                                    // the two real sessions are unaffected
    CHECK(s2.got(s2.req("{\"op\":\"ping\"}"), "pong"));
  }
  puts("core ok");
  return 0;
}
