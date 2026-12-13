// Widgeter v2 - ESP32 glue: identity, Wi-Fi, MQTT, claim / recovery state machine, local control.
#if defined(ARDUINO_ARCH_ESP32) || defined(WDGR_HOST_STUBS)

#include "Widgeter.h"

#include <ArduinoJson.h>
#include <Preferences.h>
#include <PubSubClient.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <esp_partition.h>
#include <string.h>
#include <time.h>

#include "wdgr_ble.h"
#include "wdgr_ca.h"
#include "wdgr_identity.h"
#include "wdgr_model.h"
#include "wdgr_session.h"
#include "wdgr_storage.h"

using namespace wdgr;

// WIDGETER_SLOTS(...) in the sketch defines this string (the strong definition wins). The library
// reads it once in begin() so the linker can never drop it as unused; the upload page needs it.
extern "C" __attribute__((weak)) const char wdgr_manifest[] = "";

namespace wdgr {

namespace {
const uint32_t WIFI_RETRY_MS = 15000;
const uint32_t OFFLINE_RECOVERY_MS = 5UL * 60 * 1000;
const uint32_t BUTTON_RECOVERY_MS = 5UL * 60 * 1000;
const uint32_t HOLD_RECOVERY = 3000;
const uint32_t HOLD_RESET = 10000;
const uint8_t AUTH_REJECTS_BEFORE_RELEASE = 3;
const uint32_t MQTT_BACKOFF_MIN = 3000;
const uint32_t MQTT_BACKOFF_MAX = 60000;
const uint32_t WIFI_TEST_MS = 20000;
const uint32_t TIME_TEST_MS = 12000;
const time_t TIME_VALID_AFTER = 1700000000;
}  // namespace

enum class State : uint8_t { NoIdentity, Unclaimed, Local, Cloud };

class WidgeterCore;
static WidgeterCore* g_core = nullptr;

// Telemetry declarations (WIDGETER_TELEMETRY): slot name -> least seconds between cloud updates.
struct TelemetryDecl { char name[SLOT_LEN]; uint32_t seconds; uint32_t burst; };
static TelemetryDecl g_telemetry[WDGR_MAX_TELEMETRY];
static int g_nTelemetry = 0;

bool declareTelemetry(const char* slot, unsigned long seconds, unsigned long burst) {
  if (!slot || strlen(slot) >= SLOT_LEN) return false;
  if (seconds < 1) seconds = 1;
  if (seconds > 86400UL * 365) seconds = 86400UL * 365;
  if (burst < 1) burst = 1;
  if (burst > WDGR_MAX_BURST) burst = WDGR_MAX_BURST;
  for (int i = 0; i < g_nTelemetry; i++) if (!strcmp(g_telemetry[i].name, slot)) { g_telemetry[i].seconds = (uint32_t)seconds; g_telemetry[i].burst = (uint32_t)burst; return true; }
  if (g_nTelemetry >= WDGR_MAX_TELEMETRY) return false;
  strcpy(g_telemetry[g_nTelemetry].name, slot);
  g_telemetry[g_nTelemetry].seconds = (uint32_t)seconds;
  g_telemetry[g_nTelemetry].burst = (uint32_t)burst;
  g_nTelemetry++;
  return true;
}

unsigned long telemetryBurst(const char* slot) {
  for (int i = 0; i < g_nTelemetry; i++) if (!strcmp(g_telemetry[i].name, slot)) return g_telemetry[i].burst;
  return 1;
}

unsigned long telemetryMinMs(const char* slot) {
  for (int i = 0; i < g_nTelemetry; i++) if (!strcmp(g_telemetry[i].name, slot)) return (unsigned long)g_telemetry[i].seconds * 1000UL;
  return WDGR_CONTROL_MIN_MS;
}

struct Slot {
  char name[SLOT_LEN] = {0};
  WidgeterCallback cb;
  char value[VALUE_LEN] = {0};
  bool hasValue = false;
  bool dirty = false;  // value not yet sent to the cloud
  uint32_t minMs = WDGR_CONTROL_MIN_MS;  // time to earn one more send (refill interval)
  uint32_t burst = 1;                    // most sends in hand at once
  uint32_t tokensM = 1000;               // sends in hand, in thousandths; starts full
  uint32_t lastRefillMs = 0;
  bool refillStarted = false;
};

class WidgeterCore : public SessionHost, public BleListener {
 public:
  WidgeterCore() : mqtt_(net_) {}
  ~WidgeterCore() { delete ble_; }

  // ---- configuration API
  Slot* findSlot(const char* name) {
    for (int i = 0; i < nSlots_; i++) if (!strcmp(slots_[i].name, name)) return &slots_[i];
    return nullptr;
  }
  Slot* addSlot(const char* name) {
    Slot* s = findSlot(name);
    if (s) return s;
    if (nSlots_ >= WDGR_MAX_SLOTS || strlen(name) >= SLOT_LEN) return nullptr;
    s = &slots_[nSlots_++];
    strcpy(s->name, name);
    s->minMs = (uint32_t)telemetryMinMs(name);
    s->burst = (uint32_t)telemetryBurst(name);
    s->tokensM = s->burst * 1000UL;
    return s;
  }

  bool begin();
  void loop();

  void publish(const char* slot, const char* value);
  void emit(WidgeterEvent e) { if (eventCb_) eventCb_(e); }

  // ---- SessionHost
  void fillRandom(uint8_t* out, size_t n) override { esp_fill_random(out, n); }
  const uint8_t* unitKey() override { return persist_.hasUnitKey ? persist_.unitKey : id_.unitKey; }
  const char* deviceId() override { return id_.deviceId; }
  const char* role() override { return id_.role; }
  const char* productId() override { return id_.productId; }
  const char* stateName() override { return state_ == State::Cloud ? "cloud" : (state_ == State::Local ? "local" : "unclaimed"); }
  bool recovery() override { return recoveryOpen(); }
  bool online() override { return mqtt_.connected(); }
  const char* power() override { return power_ == WidgeterPower::Battery ? "battery" : "mains"; }
  int openSessions() override { int n = 0; for (int i = 0; i < WDGR_MAX_LINKS; i++) if (linkOpen_[i]) n++; return n; }
  // Config (claim, Wi-Fi/server settings, key change): unclaimed, local, or cloud while the recovery window is open.
  bool allowConfig() override { return state_ == State::Unclaimed || state_ == State::Local || (state_ == State::Cloud && recoveryOpen()); }
  // Local control: always for a local-mode device (Bluetooth is its only path), and on the cloud unless switched off.
  bool allowLocal() override { return state_ == State::Local || (state_ == State::Cloud && persist_.localControl); }
  // An owner can change just the Wi-Fi whenever they can reach the device (the app can update every device at once).
  bool allowWifi() override { return allowLocal(); }
  const char* ssid() override { return persist_.hasWifi ? persist_.ssid : ""; }
  bool startConfigTest(Session* s, const ConfigRequest& req, char* err, size_t cap) override;
  bool commitConfig(Session* s, char* err, size_t cap) override;
  bool stageRekey(Session* s, const uint8_t key[UNIT_KEY_LEN], char* err, size_t cap) override;
  bool commitLocal(Session* s, char* err, size_t cap) override;
  bool cloudOff(char* err, size_t cap) override;
  bool cloudOn(char* err, size_t cap) override;
  void sessionEnded(Session* s, bool committed) override;
  bool widgetSet(const char* slot, const char* value, char* err, size_t cap) override;
  bool widgetGet(const char* slot, char* out, size_t cap) override;
  void widgetList(WidgetVisitor visit, void* ctx) override;

  // ---- BleListener
  void bleConnected(int link, size_t maxChunk) override {
    if (link < 0 || link >= WDGR_MAX_LINKS) return;
    uint32_t now = millis();
    sessions_[link].reset();
    sessions_[link].setMaxChunk(maxChunk);
    sessions_[link].touch(now);
    linkOpen_[link] = true;
    dropAt_[link] = 0;
    admit(link, now);
  }
  void bleMtu(int link, size_t maxChunk) override { if (link >= 0 && link < WDGR_MAX_LINKS) sessions_[link].setMaxChunk(maxChunk); }
  void bleDisconnected(int link) override {
    if (link < 0 || link >= WDGR_MAX_LINKS) return;
    if (testSession_ == &sessions_[link]) testActive_ = false;
    linkOpen_[link] = false;
    dropAt_[link] = 0;
    sessions_[link].reset();
  }
  void bleData(int link, const uint8_t* d, size_t n) override {
    if (link >= 0 && link < WDGR_MAX_LINKS) sessions_[link].onChunk(d, n, millis());
  }

  // public state used by the Widgeter facade
  State state_ = State::NoIdentity;
  Identity id_;
  Persist persist_;
  Manifest manifest_;
  Slot slots_[WDGR_MAX_SLOTS];
  int nSlots_ = 0;
  WidgeterEventCallback eventCb_;
  Print* dbg_ = nullptr;
  int ledPin_ = -1;
  bool ledActiveHigh_ = true;
  int btnPin_ = -1;
  bool btnActiveLow_ = true;
  bool localDefault_ = true;
  bool began_ = false;
  WidgeterPower power_ = WidgeterPower::Mains;

  bool mqttUp() { return mqtt_.connected(); }

 private:
  bool recoveryOpen() const { return recoveryUntil_ != 0 || offlineRecovery_; }
  void refreshState() {
    if (state_ == State::NoIdentity) return;
    state_ = !persist_.owned ? State::Unclaimed : (persist_.cloudEnabled ? State::Cloud : State::Local);
  }
  void enterLocal();
  void admit(int link, uint32_t now);
  void clearStaged() { memset(stagedKey_, 0, sizeof(stagedKey_)); hasStaged_ = false; stagedBy_ = nullptr; }
  void applyStaged(Persist& p) { if (hasStaged_) { p.hasUnitKey = true; memcpy(p.unitKey, stagedKey_, UNIT_KEY_LEN); } }
  bool readIdentity();
  void loadPersist();
  bool savePersist();
  void loadManifestCache();
  void saveManifestCache();
  void applyManifest(const Manifest& m, bool fromCache);
  void updateBle(uint32_t now);
  void updateLed(uint32_t now);
  void updateButton(uint32_t now);
  void runNetwork(uint32_t now);
  void connectMqtt(uint32_t now);
  void onMqttMessage(char* topic, uint8_t* payload, unsigned int len);
  void handleSys(const char* json, size_t len);
  void sendAck(const SysCommand& c, bool ok, const char* err);
  void publishStatus(bool online);
  void publishSlot(Slot& s);
  void flushDirty();
  void pushToSessions(const char* slot, const char* value);
  void setSlotValue(Slot& s, const char* value, bool fromCloud, bool toCloud);
  void subscribeWidgets();
  void factoryReset(bool keepWifi);
  void openRecovery(uint32_t now, uint32_t ms);
  void stepTest(uint32_t now);
  void finishTest(bool ok, const char* code);
  bool tlsConnectTest(const char* password, const char* host, uint16_t port, const char** errCode);
  void scheduleRestart(uint32_t now, uint32_t delayMs) { restartAt_ = now + delayMs; if (!restartAt_) restartAt_ = 1; }

  WiFiClientSecure net_;
  PubSubClient mqtt_;
  Preferences prefs_;
  BleTransport* ble_ = nullptr;
  Session sessions_[WDGR_MAX_LINKS];
  bool linkOpen_[WDGR_MAX_LINKS] = {false};
  uint32_t dropAt_[WDGR_MAX_LINKS] = {0};  // disconnect this link at this time (displaced or busy)
  uint8_t lastSig_ = 0xff;
  uint8_t stagedKey_[UNIT_KEY_LEN] = {0};
  bool hasStaged_ = false;
  Session* stagedBy_ = nullptr;
  Throttle throttle_ = {0, 0};
  bool bleOn_ = false;
  bool bleStarted_ = false;

  // network state
  bool wifiBegun_ = false;
  uint32_t wifiAttemptAt_ = 0;
  bool timeRequested_ = false;
  uint32_t mqttAttemptAt_ = 0;
  uint32_t mqttBackoff_ = MQTT_BACKOFF_MIN;
  uint8_t authRejects_ = 0;
  uint32_t offlineSince_ = 0;
  bool wasOnline_ = false;
  bool connectingEvent_ = false;
  bool manifestSubscribed_ = false;

  // recovery / reset
  uint32_t recoveryUntil_ = 0;
  bool offlineRecovery_ = false;
  uint32_t restartAt_ = 0;
  uint32_t btnDownAt_ = 0;
  bool btnWasDown_ = false;

  // config test
  bool testActive_ = false;
  Session* testSession_ = nullptr;
  ConfigRequest testReq_;
  Persist testResult_;
  uint8_t testStep_ = 0;  // 0 wifi, 1 time, 2 mqtt
  uint32_t testStepAt_ = 0;
  bool testPending_ = false;  // a request arrived; start on the next loop
  bool testWifiNeeded_ = false;
  bool testHadMqtt_ = false;  // the tested request carried a server password (a claim or cloud-on), not just Wi-Fi
  bool tested_ = false;
  Persist committed_;

  char rxTopic_[100];
  uint32_t ledNext_ = 0;
  bool ledState_ = false;
  uint8_t ledPhase_ = 0;
};

// ======================================================================= setup

#define DBG(...) do { if (dbg_) dbg_->printf(__VA_ARGS__); } while (0)

bool WidgeterCore::readIdentity() {
  const esp_partition_t* part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, (esp_partition_subtype_t)0x99, "wdgr_id");
  if (!part) { DBG("[widgeter] no 'wdgr_id' partition: the board has the wrong partition table. Flash with the web flasher (or choose the Widgeter partition scheme).\n"); return false; }
  uint8_t* buf = (uint8_t*)malloc(4096);
  if (!buf) return false;
  bool rd = esp_partition_read(part, 0, buf, 4096) == ESP_OK;
  bool ok = rd && parseIdentity(buf, 4096, id_);
  if (!ok) DBG("[widgeter] identity partition found but %s (flash with the web flasher so it writes the identity).\n", rd ? "holds no valid identity" : "could not be read");
  memset(buf, 0, 4096);
  free(buf);
  return ok;
}

void WidgeterCore::loadPersist() {
  persistClear(persist_);
  uint8_t blob[PERSIST_BLOB_MAX];
  size_t n = prefs_.getBytes("p", blob, sizeof(blob));
  if (n == 0 || !persistParse(blob, n, persist_)) {
    persistClear(persist_);
    persist_.localControl = localDefault_;
  }
  memset(blob, 0, sizeof(blob));
}

bool WidgeterCore::savePersist() {
  uint8_t blob[PERSIST_BLOB_MAX];
  size_t n = persistSerialize(persist_, blob, sizeof(blob));
  bool ok = n > 0 && prefs_.putBytes("p", blob, n) == n;
  memset(blob, 0, sizeof(blob));
  return ok;
}

void WidgeterCore::loadManifestCache() {
  char buf[1700];
  size_t n = prefs_.getBytes("m", buf, sizeof(buf) - 1);
  if (n == 0) return;
  buf[n] = '\0';
  Manifest m;
  if (parseManifest(buf, n, m) && !strcmp(m.kitId, id_.kitId)) applyManifest(m, true);
}

void WidgeterCore::saveManifestCache() {
  static char buf[1700];
  size_t n = manifestToJson(manifest_, buf, sizeof(buf));
  if (n) prefs_.putBytes("m", buf, n);
}

bool WidgeterCore::begin() {
  if (began_) return state_ != State::NoIdentity;
  began_ = true;
  g_core = this;
  { const char* volatile keep = wdgr_manifest; (void)keep[0]; }
  if (ledPin_ >= 0) pinMode(ledPin_, OUTPUT);
  if (btnPin_ >= 0) pinMode(btnPin_, btnActiveLow_ ? INPUT_PULLUP : INPUT_PULLDOWN);
  prefs_.begin("wdgr", false);
  if (!readIdentity()) {
    state_ = State::NoIdentity;  // flash this firmware with the Widgeter web flasher
    DBG("[widgeter] no identity: not starting.\n");
    return false;
  }
  // A different identity means the board was flashed as a new unit: forget the Wi-Fi, owner link and
  // cached manifest saved for the previous one, so it starts as a fresh, unclaimed device. (A board whose
  // saved data predates this marker keeps it; the marker is written for next time.)
  {
    char saved[DEVICE_ID_LEN];
    memset(saved, 0, sizeof(saved));
    size_t n = prefs_.getBytes("i", saved, sizeof(saved) - 1);
    bool differs = n > 0 && strcmp(saved, id_.deviceId) != 0;
    if (differs) {
      prefs_.remove("p");
      prefs_.remove("m");
      DBG("[widgeter] new identity %s (was %s): cleared the old setup\n", id_.deviceId, saved);
    }
    if (n == 0 || differs) prefs_.putBytes("i", id_.deviceId, strlen(id_.deviceId) + 1);
  }
  loadPersist();
  memset(&manifest_, 0, sizeof(manifest_));
  // Each session gets its own small context so its sink knows which Bluetooth link to use.
  static struct Link { WidgeterCore* core; int idx; } links[WDGR_MAX_LINKS];
  for (int i = 0; i < WDGR_MAX_LINKS; i++) {
    links[i].core = this;
    links[i].idx = i;
    sessions_[i].init(this, &throttle_, [](void* ctx, const uint8_t* d, size_t n) {
      Link* l = (Link*)ctx;
      if (l->core->ble_) l->core->ble_->send(l->idx, d, n);
    }, &links[i]);
  }
  if (persist_.cloudEnabled && !(persist_.hasWifi && persist_.hasMqtt)) persist_.cloudEnabled = false;
  state_ = State::Unclaimed;
  refreshState();
  loadManifestCache();
  net_.setCACert(WDGR_ROOT_CA);
  mqtt_.setBufferSize(2048);
  mqtt_.setKeepAlive(30);
  mqtt_.setCallback([](char* t, uint8_t* p, unsigned int n) { if (g_core) g_core->onMqttMessage(t, p, n); });
  WiFi.mode(WIFI_STA);
  WiFi.persistent(false);
  WiFi.setAutoReconnect(true);
  DBG("[widgeter] device %s kit %s state=%s localControl=%d\n", id_.deviceId, id_.kitId, stateName(), (int)persist_.localControl);
  emit(state_ == State::Unclaimed ? WidgeterEvent::Unclaimed : (state_ == State::Cloud ? WidgeterEvent::Connecting : WidgeterEvent::LocalMode));
  return true;
}

// ======================================================================= main loop

void WidgeterCore::loop() {
  uint32_t now = millis();
  updateButton(now);
  updateLed(now);
  if (restartAt_ && (int32_t)(now - restartAt_) >= 0) {
    mqtt_.loop();
    delay(50);
    ESP.restart();
  }
  if (state_ == State::NoIdentity) return;

  if (bleStarted_) {
    ble_->poll();
    for (int i = 0; i < WDGR_MAX_LINKS; i++) sessions_[i].tick(now);
  }
  if (recoveryUntil_ && (int32_t)(now - recoveryUntil_) >= 0) recoveryUntil_ = 0;
  for (int i = 0; i < WDGR_MAX_LINKS; i++) {
    if (dropAt_[i] && (int32_t)(now - dropAt_[i]) >= 0) {
      dropAt_[i] = 0;
      if (ble_) ble_->disconnect(i);
    }
  }
  updateBle(now);
  {
    // Tell subscribed phones when the device's mode, recovery window or cloud connection changes.
    uint8_t sig = (uint8_t)state_ | (recoveryOpen() ? 0x10 : 0) | (mqtt_.connected() ? 0x20 : 0);
    if (sig != lastSig_) {
      lastSig_ = sig;
      for (int i = 0; i < WDGR_MAX_LINKS; i++) sessions_[i].pushStatus();
    }
  }

  if (testPending_ || testActive_) {
    stepTest(now);
    return;  // the test owns Wi-Fi and the network client while it runs
  }
  if (state_ == State::Cloud) runNetwork(now);
  else if (mqtt_.connected()) mqtt_.disconnect();
  if (state_ == State::Cloud && mqtt_.connected()) flushDirty();   // sends values that were held back by the rate limit
}

void WidgeterCore::updateBle(uint32_t now) {
  (void)now;
  bool want = state_ == State::Unclaimed || state_ == State::Local || recoveryOpen() || (state_ == State::Cloud && persist_.localControl);
  if (want && !bleStarted_) {
    char name[24];
    bleName(id_, name, sizeof(name));
    ble_ = createNimbleTransport();
    if (!ble_ || !ble_->begin(name, this)) { DBG("[widgeter] Bluetooth failed to start\n"); delete ble_; ble_ = nullptr; return; }
    bleStarted_ = true;
    DBG("[widgeter] Bluetooth started as %s\n", name);
  }
  if (bleStarted_ && want != bleOn_) {
    ble_->advertise(want);
    bleOn_ = want;
    DBG("[widgeter] Bluetooth advertising %s\n", want ? "on" : "off");
    if (!want) {
      for (int i = 0; i < WDGR_MAX_LINKS; i++) ble_->disconnect(i);
    }
  }
}

void WidgeterCore::openRecovery(uint32_t now, uint32_t ms) {
  recoveryUntil_ = now + ms;
  if (!recoveryUntil_) recoveryUntil_ = 1;
  emit(WidgeterEvent::Recovery);
}

void WidgeterCore::factoryReset(bool keepWifi) {
  // Keeps the flashed identity and any rotated unit key; forgets Wi-Fi, owner link and local control.
  Persist keep;
  persistClear(keep);
  keep.hasUnitKey = persist_.hasUnitKey;
  memcpy(keep.unitKey, persist_.unitKey, UNIT_KEY_LEN);
  if (keepWifi) { keep.hasWifi = persist_.hasWifi; strcpy(keep.ssid, persist_.ssid); strcpy(keep.wifiPass, persist_.wifiPass); }
  keep.localControl = localDefault_;
  persist_ = keep;
  savePersist();
  prefs_.remove("m");
  memset(&manifest_, 0, sizeof(manifest_));
}

// ======================================================================= button and LED

void WidgeterCore::updateButton(uint32_t now) {
  if (btnPin_ < 0) return;
  bool down = (digitalRead(btnPin_) == (btnActiveLow_ ? LOW : HIGH));
  if (down && !btnWasDown_) btnDownAt_ = now;
  if (down && btnWasDown_ && now - btnDownAt_ >= HOLD_RESET) {
    btnWasDown_ = false;  // act once
    btnDownAt_ = 0;
    factoryReset(false);
    scheduleRestart(now, 300);
    return;
  }
  if (!down && btnWasDown_ && btnDownAt_ && now - btnDownAt_ >= HOLD_RECOVERY && state_ != State::NoIdentity) {
    openRecovery(now, BUTTON_RECOVERY_MS);
  }
  btnWasDown_ = down;
}

void WidgeterCore::updateLed(uint32_t now) {
  if (ledPin_ < 0) return;
  uint32_t period;
  bool solid = false;
  if (state_ == State::NoIdentity) period = 80;
  else if (btnWasDown_ && btnDownAt_ && now - btnDownAt_ >= HOLD_RESET - 1500) period = 60;
  else if (state_ == State::Unclaimed || recoveryOpen()) period = 500;
  else if (state_ == State::Local) period = 1500;
  else if (mqtt_.connected()) solid = true, period = 1000;
  else period = 150;
  if (solid) { digitalWrite(ledPin_, ledActiveHigh_ ? HIGH : LOW); return; }
  if ((int32_t)(now - ledNext_) >= 0) {
    ledNext_ = now + period;
    ledState_ = !ledState_;
    digitalWrite(ledPin_, (ledState_ == ledActiveHigh_) ? HIGH : LOW);
  }
}

// ======================================================================= network

void WidgeterCore::runNetwork(uint32_t now) {
  if (WiFi.status() != WL_CONNECTED) {
    if (mqtt_.connected()) mqtt_.disconnect();
    if (!connectingEvent_) { connectingEvent_ = true; emit(WidgeterEvent::Connecting); }
    if (!offlineSince_) offlineSince_ = now ? now : 1;
    if (!wifiBegun_ || now - wifiAttemptAt_ >= WIFI_RETRY_MS) {
      WiFi.begin(persist_.ssid, persist_.wifiPass);
      wifiBegun_ = true;
      wifiAttemptAt_ = now;
    }
  } else {
    if (!timeRequested_) { configTime(0, 0, "pool.ntp.org", "time.google.com"); timeRequested_ = true; }
    if (time(nullptr) > TIME_VALID_AFTER) {
      if (!mqtt_.connected()) {
        if (wasOnline_) { wasOnline_ = false; emit(WidgeterEvent::Offline); }
        if (now - mqttAttemptAt_ >= mqttBackoff_ || mqttAttemptAt_ == 0) connectMqtt(now);
      } else {
        mqtt_.loop();
      }
    }
  }
  if (mqtt_.connected()) {
    offlineSince_ = 0;
    offlineRecovery_ = false;
    connectingEvent_ = false;
  } else if (offlineSince_ && now - offlineSince_ >= OFFLINE_RECOVERY_MS && !offlineRecovery_) {
    offlineRecovery_ = true;
    emit(WidgeterEvent::Recovery);
  }
  if (!offlineSince_ && !mqtt_.connected()) offlineSince_ = now ? now : 1;
}

void WidgeterCore::connectMqtt(uint32_t now) {
  mqttAttemptAt_ = now ? now : 1;
  const char* host = persist_.mqttHost[0] ? persist_.mqttHost : id_.host;
  uint16_t port = persist_.mqttPort ? persist_.mqttPort : id_.port;
  mqtt_.setServer(host, port);
  char statusTopic[48], will[160];
  topicSystem(statusTopic, sizeof(statusTopic), id_.deviceId, "status");
  buildStatus(false, WIDGETER_FW_VERSION, WDGR_LIB_VERSION, id_.releaseId, 0, persist_.localControl, will, sizeof(will));
  bool ok = mqtt_.connect(id_.deviceId, id_.deviceId, persist_.mqttPassword, statusTopic, 1, true, will);
  if (!ok) {
    int st = mqtt_.state();
    if (st == MQTT_CONNECT_BAD_CREDENTIALS || st == MQTT_CONNECT_UNAUTHORIZED) {
      if (++authRejects_ >= AUTH_REJECTS_BEFORE_RELEASE) {
        // The server no longer accepts this password. The device stays owned and drops to local mode: Bluetooth
        // control keeps working, Wi-Fi is kept, and the owner can turn the cloud back on with a new server password.
        authRejects_ = 0;
        persist_.hasMqtt = false;
        persist_.mqttPassword[0] = '\0';
        enterLocal();
        emit(WidgeterEvent::CloudRejected);
        emit(WidgeterEvent::LocalMode);
        return;
      }
    }
    mqttBackoff_ = mqttBackoff_ * 2 > MQTT_BACKOFF_MAX ? MQTT_BACKOFF_MAX : mqttBackoff_ * 2;
    return;
  }
  authRejects_ = 0;
  mqttBackoff_ = MQTT_BACKOFF_MIN;
  manifestSubscribed_ = false;
  char t[48];
  topicSystem(t, sizeof(t), id_.deviceId, "sys");
  mqtt_.subscribe(t, 1);
  topicSystem(t, sizeof(t), id_.deviceId, "manifest");
  mqtt_.subscribe(t, 1);
  subscribeWidgets();
  publishStatus(true);
  flushDirty();
  wasOnline_ = true;
  emit(WidgeterEvent::Online);
}

void WidgeterCore::publishStatus(bool online) {
  char topic[48], body[280];
  topicSystem(topic, sizeof(topic), id_.deviceId, "status");
  size_t n = buildStatus(online, WIDGETER_FW_VERSION, WDGR_LIB_VERSION, id_.releaseId, WiFi.RSSI(), persist_.localControl, body, sizeof(body));
  if (n) mqtt_.publish(topic, (const uint8_t*)body, n, true);
}

void WidgeterCore::subscribeWidgets() {
  if (!manifest_.valid || !mqtt_.connected()) return;
  for (int i = 0; i < nSlots_; i++) {
    if (!slots_[i].cb) continue;
    int idx = manifestFindSlot(manifest_, slots_[i].name);
    char t[110];
    if (idx >= 0 && topicWidget(t, sizeof(t), manifest_, id_.deviceId, idx, false)) mqtt_.subscribe(t, 1);
  }
}

void WidgeterCore::applyManifest(const Manifest& m, bool fromCache) {
  bool changed = !manifest_.valid || !manifestSame(manifest_, m);
  manifest_ = m;
  if (!changed) return;
  if (!fromCache) saveManifestCache();
  subscribeWidgets();
  flushDirty();
}

void WidgeterCore::onMqttMessage(char* topic, uint8_t* payload, unsigned int len) {
  char sysT[48], manT[48];
  topicSystem(sysT, sizeof(sysT), id_.deviceId, "sys");
  topicSystem(manT, sizeof(manT), id_.deviceId, "manifest");
  static char buf[2049];
  if (len > 2048) return;
  memcpy(buf, payload, len);
  buf[len] = '\0';
  if (!strcmp(topic, sysT)) return handleSys(buf, len);
  if (!strcmp(topic, manT)) {
    Manifest m;
    if (len == 0) {  // retained manifest cleared: the kit was released
      memset(&manifest_, 0, sizeof(manifest_));
      prefs_.remove("m");
      return;
    }
    if (parseManifest(buf, len, m)) applyManifest(m, false);
    return;
  }
  // widget config topic: u/{user}/d/{dev}/w/{control}/config
  if (!manifest_.valid) return;
  for (int i = 0; i < nSlots_; i++) {
    int idx = manifestFindSlot(manifest_, slots_[i].name);
    char t[110];
    if (idx < 0 || !topicWidget(t, sizeof(t), manifest_, id_.deviceId, idx, false)) continue;
    if (!strcmp(t, topic)) {
      setSlotValue(slots_[i], buf, true, false);
      return;
    }
  }
}

void WidgeterCore::handleSys(const char* json, size_t len) {
  SysCommand c;
  if (!parseSysCommand(json, len, c)) return;
  uint32_t now = millis();
  switch (c.cmd) {
    case SysCmd::Release:
      sendAck(c, true, nullptr);
      mqtt_.loop();
      factoryReset(true);  // keeps Wi-Fi so the next owner only needs to claim
      persist_.hasMqtt = false;
      savePersist();
      scheduleRestart(now, 800);
      break;
    case SysCmd::Rekey:
      if (!c.hasUnitKey) return sendAck(c, false, "no_key");
      persist_.hasUnitKey = true;
      memcpy(persist_.unitKey, c.unitKey, UNIT_KEY_LEN);
      sendAck(c, savePersist(), "storage");
      break;
    case SysCmd::Recovery:
      openRecovery(now, BUTTON_RECOVERY_MS);
      sendAck(c, true, nullptr);
      break;
    case SysCmd::Reboot:
      sendAck(c, true, nullptr);
      scheduleRestart(now, 800);
      break;
    case SysCmd::CloudOff: {
      // The server took this unit out of the cloud profile and revoked its password: acknowledge while still connected,
      // forget the password (so the app has to send fresh credentials to turn the cloud on again) and carry on over
      // Bluetooth. Owner, Wi-Fi and key are kept.
      sendAck(c, true, nullptr);
      mqtt_.loop();
      persist_.hasMqtt = false;
      char err[24];
      cloudOff(err, sizeof(err));
      savePersist();
      break;
    }
    case SysCmd::LocalControl:
      persist_.localControl = c.localControl;
      sendAck(c, savePersist(), "storage");
      publishStatus(true);
      break;
    default:
      sendAck(c, false, "unsupported");
  }
}

void WidgeterCore::sendAck(const SysCommand& c, bool ok, const char* err) {
  char topic[48], body[96];
  // Acks go to the status topic's sibling; the server matches them by id.
  topicSystem(topic, sizeof(topic), id_.deviceId, "status");
  size_t n = buildAck(c.id, ok, ok ? nullptr : err, body, sizeof(body));
  if (n) mqtt_.publish(topic, (const uint8_t*)body, n, false);
}

// ======================================================================= widget values

void WidgeterCore::pushToSessions(const char* slot, const char* value) {
  for (int i = 0; i < WDGR_MAX_LINKS; i++) sessions_[i].pushValue(slot, value);
}

void WidgeterCore::publishSlot(Slot& s) {
  if (!mqtt_.connected() || !manifest_.valid || !s.hasValue) return;
  int idx = manifestFindSlot(manifest_, s.name);
  char t[110];
  if (idx < 0 || !topicWidget(t, sizeof(t), manifest_, id_.deviceId, idx, true)) return;
  // Rate limit (token bucket): a send needs one token; tokens are earned one per minMs up to `burst`. Without a token
  // the newest value is kept and loop() sends it when the next token is earned.
  uint32_t now = millis();
  uint64_t cap = (uint64_t)s.burst * 1000ULL;
  if (!s.refillStarted) { s.refillStarted = true; s.lastRefillMs = now; }
  uint32_t elapsed = now - s.lastRefillMs;
  uint64_t add = (uint64_t)elapsed * 1000ULL / s.minMs;
  if (add > 0) {
    uint64_t t2 = s.tokensM + add;
    if (t2 >= cap) { t2 = cap; s.lastRefillMs = now; }
    else s.lastRefillMs += (uint32_t)(add * s.minMs / 1000ULL);   // keep the fraction of a token already earned
    s.tokensM = (uint32_t)t2;
  } else if (s.tokensM >= cap) {
    s.lastRefillMs = now;
  }
  if (s.tokensM < 1000) return;
  if (mqtt_.publish(t, (const uint8_t*)s.value, strlen(s.value), true)) {
    s.dirty = false;
    if (s.tokensM >= cap) s.lastRefillMs = now;   // a full bucket starts earning from this send
    s.tokensM -= 1000;
  }
}

void WidgeterCore::flushDirty() {
  for (int i = 0; i < nSlots_; i++) if (slots_[i].dirty) publishSlot(slots_[i]);
}

// fromCloud: the value arrived from the app; toCloud: it must be sent to the app.
void WidgeterCore::setSlotValue(Slot& s, const char* value, bool fromCloud, bool toCloud) {
  strncpy(s.value, value, VALUE_LEN - 1);
  s.value[VALUE_LEN - 1] = '\0';
  s.hasValue = true;
  if (fromCloud || toCloud) pushToSessions(s.name, s.value);
  if (fromCloud && s.cb) s.cb(s.value);
  if (toCloud) {
    s.dirty = true;
    publishSlot(s);
  }
}

void WidgeterCore::publish(const char* slot, const char* value) {
  Slot* s = addSlot(slot);
  if (s) setSlotValue(*s, value, false, true);
}

bool WidgeterCore::widgetSet(const char* slot, const char* value, char* err, size_t cap) {
  Slot* s = findSlot(slot);
  if (!s || !s->cb) { snprintf(err, cap, "unknown_slot"); return false; }
  // A phone changed the widget: act on it and tell the cloud (and other phones) too.
  strncpy(s->value, value, VALUE_LEN - 1);
  s->value[VALUE_LEN - 1] = '\0';
  s->hasValue = true;
  s->cb(s->value);
  s->dirty = true;
  publishSlot(*s);
  for (int i = 0; i < WDGR_MAX_LINKS; i++) sessions_[i].pushValue(s->name, s->value);
  return true;
}

bool WidgeterCore::widgetGet(const char* slot, char* out, size_t cap) {
  Slot* s = findSlot(slot);
  if (!s) return false;
  snprintf(out, cap, "%s", s->hasValue ? s->value : "");
  return true;
}

void WidgeterCore::widgetList(WidgetVisitor visit, void* ctx) {
  for (int i = 0; i < nSlots_; i++) visit(ctx, slots_[i].name, slots_[i].hasValue ? slots_[i].value : "");
}

// ======================================================================= config test and commit

bool WidgeterCore::startConfigTest(Session* s, const ConfigRequest& req, char* err, size_t cap) {
  if (testActive_ || testPending_) { snprintf(err, cap, "busy"); return false; }
  if (!req.hasWifi && !persist_.hasWifi) { snprintf(err, cap, "wifi_required"); return false; }
  testReq_ = req;
  testSession_ = s;
  testPending_ = true;
  tested_ = false;
  return true;
}

bool WidgeterCore::tlsConnectTest(const char* password, const char* host, uint16_t port, const char** errCode) {
  mqtt_.setServer(host, port);
  bool ok = mqtt_.connect(id_.deviceId, id_.deviceId, password);
  if (ok) { mqtt_.disconnect(); return true; }
  int st = mqtt_.state();
  *errCode = (st == MQTT_CONNECT_BAD_CREDENTIALS || st == MQTT_CONNECT_UNAUTHORIZED) ? "mqtt_auth_failed" : "mqtt_unreachable";
  return false;
}

void WidgeterCore::finishTest(bool ok, const char* code) {
  Session* s = testSession_;
  testActive_ = false;
  testPending_ = false;
  testSession_ = nullptr;
  tested_ = ok;
  testHadMqtt_ = testReq_.hasMqtt;
  if (ok) {
    testResult_ = persist_;
    if (testReq_.hasWifi) { testResult_.hasWifi = true; strcpy(testResult_.ssid, testReq_.ssid); strcpy(testResult_.wifiPass, testReq_.pass); }
    if (testReq_.hasMqtt) {
      testResult_.hasMqtt = true;
      strcpy(testResult_.mqttPassword, testReq_.mqttPassword);
      strcpy(testResult_.mqttHost, testReq_.mqttHost);
      testResult_.mqttPort = testReq_.mqttPort;
    }
  }
  memset(&testReq_, 0, sizeof(testReq_));
  if (s) s->testResult(ok, code);
}

void WidgeterCore::stepTest(uint32_t now) {
  if (testPending_) {  // start
    testPending_ = false;
    testActive_ = true;
    testStep_ = 0;
    testStepAt_ = now;
    if (mqtt_.connected()) mqtt_.disconnect();
    if (testReq_.hasWifi) {
      WiFi.disconnect(false, false);
      WiFi.begin(testReq_.ssid, testReq_.pass);
      testWifiNeeded_ = true;
    } else {
      testWifiNeeded_ = WiFi.status() != WL_CONNECTED;
      if (testWifiNeeded_) WiFi.begin(persist_.ssid, persist_.wifiPass);
    }
    if (testSession_) testSession_->testProgress("wifi");
    return;
  }
  if (!testActive_) return;

  if (testStep_ == 0) {
    wl_status_t st = WiFi.status();
    if (st == WL_CONNECTED) {
      testStep_ = 1;
      testStepAt_ = now;
      configTime(0, 0, "pool.ntp.org", "time.google.com");
      if (testSession_) testSession_->testProgress("time");
    } else if (st == WL_NO_SSID_AVAIL && now - testStepAt_ > 6000) {
      return finishTest(false, "wifi_not_found");
    } else if (st == WL_CONNECT_FAILED) {
      return finishTest(false, "wifi_auth_failed");
    } else if (now - testStepAt_ > WIFI_TEST_MS) {
      return finishTest(false, st == WL_NO_SSID_AVAIL ? "wifi_not_found" : "wifi_no_ip");
    }
    return;
  }
  if (testStep_ == 1) {
    if (time(nullptr) > TIME_VALID_AFTER) {
      testStep_ = 2;
      // The server is tested when it is being set up, or when the device is using it. A local-mode device keeping
      // an old password for later does not need it to pass just to change its Wi-Fi.
      if (testReq_.hasMqtt || (persist_.hasMqtt && state_ == State::Cloud)) { if (testSession_) testSession_->testProgress("mqtt"); }
      else return finishTest(true, nullptr);
    } else if (now - testStepAt_ > TIME_TEST_MS) {
      return finishTest(false, "time_failed");
    }
    return;
  }
  // step 2: MQTT with the new or the stored password
  const char* pw = testReq_.hasMqtt ? testReq_.mqttPassword : persist_.mqttPassword;
  const char* host = testReq_.hasMqtt && testReq_.mqttHost[0] ? testReq_.mqttHost : (persist_.mqttHost[0] ? persist_.mqttHost : id_.host);
  uint16_t port = testReq_.hasMqtt && testReq_.mqttPort ? testReq_.mqttPort : (persist_.mqttPort ? persist_.mqttPort : id_.port);
  const char* code = nullptr;
  if (tlsConnectTest(pw, host, port, &code)) finishTest(true, nullptr);
  else finishTest(false, code);
}

bool WidgeterCore::commitConfig(Session* s, char* err, size_t cap) {
  (void)s;
  if (!tested_) { snprintf(err, cap, "not_tested"); return false; }
  Persist before = persist_;
  persist_ = testResult_;
  // Wi-Fi plus a server password that passed the test: the device is claimed and on the cloud. A Wi-Fi-only change
  // just saves the Wi-Fi and leaves owned / cloud as they were.
  if (testHadMqtt_ && persist_.hasWifi && persist_.hasMqtt) { persist_.owned = true; persist_.cloudEnabled = true; }
  applyStaged(persist_);
  if (!savePersist()) { persist_ = before; snprintf(err, cap, "nvs_write"); return false; }
  clearStaged();
  tested_ = false;
  // Restart so the device comes up cleanly with the new settings once the app has its commit_ok.
  scheduleRestart(millis(), 2500);
  return true;
}

bool WidgeterCore::stageRekey(Session* s, const uint8_t key[UNIT_KEY_LEN], char* err, size_t cap) {
  (void)err; (void)cap;
  memcpy(stagedKey_, key, UNIT_KEY_LEN);
  hasStaged_ = true;
  stagedBy_ = s;
  return true;
}

void WidgeterCore::sessionEnded(Session* s, bool committed) {
  (void)committed;
  if (stagedBy_ == s) clearStaged();  // the claim did not finish: the old key stays
}

// Claim or key change without the cloud: owned, cloud off, no Wi-Fi test.
bool WidgeterCore::commitLocal(Session* s, char* err, size_t cap) {
  (void)s;
  if (!persist_.owned && !hasStaged_) { snprintf(err, cap, "rekey_required"); return false; }
  if (testActive_ || testPending_) { snprintf(err, cap, "busy"); return false; }
  Persist before = persist_;
  persist_.owned = true;
  persist_.cloudEnabled = false;
  applyStaged(persist_);
  if (!savePersist()) { persist_ = before; snprintf(err, cap, "nvs_write"); return false; }
  clearStaged();
  refreshState();
  scheduleRestart(millis(), 2500);
  return true;
}

// Leave the cloud but stay owned. Saved Wi-Fi and server credentials are kept so cloud_on needs no re-entry.
void WidgeterCore::enterLocal() {
  persist_.cloudEnabled = false;
  savePersist();
  refreshState();
  if (mqtt_.connected()) {
    publishStatus(false);
    mqtt_.loop();
    mqtt_.disconnect();
  }
  WiFi.disconnect(true, false);
  offlineSince_ = 0;
  offlineRecovery_ = false;
  wasOnline_ = false;
  connectingEvent_ = false;
  wifiBegun_ = false;
  timeRequested_ = false;
  mqttAttemptAt_ = 0;
  mqttBackoff_ = MQTT_BACKOFF_MIN;
}

bool WidgeterCore::cloudOff(char* err, size_t cap) {
  if (state_ == State::Local) return true;  // already off
  if (state_ != State::Cloud) { snprintf(err, cap, "bad_state"); return false; }
  if (testActive_ || testPending_) { snprintf(err, cap, "busy"); return false; }
  enterLocal();
  emit(WidgeterEvent::LocalMode);
  return true;
}

bool WidgeterCore::cloudOn(char* err, size_t cap) {
  if (state_ == State::Cloud) return true;  // already on
  if (state_ != State::Local || !persist_.hasWifi || !persist_.hasMqtt) { snprintf(err, cap, "no_credentials"); return false; }
  persist_.cloudEnabled = true;
  if (!savePersist()) { persist_.cloudEnabled = false; snprintf(err, cap, "storage_failed"); return false; }
  refreshState();
  authRejects_ = 0;
  WiFi.mode(WIFI_STA);
  emit(WidgeterEvent::Connecting);
  return true;
}

// A phone connected. At most WDGR_MAX_SESSIONS sessions are served: a newcomer displaces the session idle the
// longest, and is told "busy" when none is idle. The extra link exists only for this decision.
void WidgeterCore::admit(int link, uint32_t now) {
  int others = 0;
  for (int i = 0; i < WDGR_MAX_LINKS; i++) if (i != link && linkOpen_[i] && !dropAt_[i]) others++;
  if (others < WDGR_MAX_SESSIONS) return;
  int victim = -1;
  uint32_t longest = 0;
  for (int i = 0; i < WDGR_MAX_LINKS; i++) {
    if (i == link || !linkOpen_[i] || dropAt_[i] || !sessions_[i].idle(now)) continue;
    uint32_t idleFor = (uint32_t)(now - sessions_[i].lastActivity());
    if (victim < 0 || idleFor > longest) { victim = i; longest = idleFor; }
  }
  if (victim >= 0) {
    sessions_[victim].notifyDisplaced();
    dropAt_[victim] = (now + 300) ? now + 300 : 1;  // let the notice go out first
    DBG("[widgeter] phone on link %d displaced by a new connection\n", victim);
    emit(WidgeterEvent::SessionDisplaced);
  } else {
    sessions_[link].markBusy();  // answers "busy" to hello
    dropAt_[link] = (now + 3000) ? now + 3000 : 1;
    DBG("[widgeter] new connection refused: both sessions are in use\n");
  }
}

}  // namespace wdgr

// ======================================================================= public facade

Widgeter widgeter;

Widgeter::Widgeter() : core_(new wdgr::WidgeterCore()) {}
Widgeter::~Widgeter() { delete core_; }

void Widgeter::onWidget(const char* slot, WidgeterCallback cb) {
  wdgr::Slot* s = core_->addSlot(slot);
  if (s) s->cb = cb;
}
void Widgeter::publish(const char* slot, const char* value) { core_->publish(slot, value); }
void Widgeter::publish(const char* slot, int value) { char b[16]; snprintf(b, sizeof(b), "%d", value); core_->publish(slot, b); }
void Widgeter::publish(const char* slot, long value) { char b[24]; snprintf(b, sizeof(b), "%ld", value); core_->publish(slot, b); }
void Widgeter::publish(const char* slot, float value, int decimals) {
  char b[32];
  snprintf(b, sizeof(b), "%.*f", decimals < 0 ? 0 : (decimals > 6 ? 6 : decimals), (double)value);
  core_->publish(slot, b);
}
void Widgeter::publish(const char* slot, bool value) { core_->publish(slot, value ? "1" : "0"); }
void Widgeter::setDebug(Print& out) { core_->dbg_ = &out; }
void Widgeter::setStatusLed(int pin, bool activeHigh) { core_->ledPin_ = pin; core_->ledActiveHigh_ = activeHigh; }
void Widgeter::setResetButton(int pin, bool activeLow) { core_->btnPin_ = pin; core_->btnActiveLow_ = activeLow; }
void Widgeter::setLocalControl(bool enabledByDefault) { core_->localDefault_ = enabledByDefault; }
void Widgeter::setPower(WidgeterPower p) { core_->power_ = p; }
void Widgeter::onEvent(WidgeterEventCallback cb) { core_->eventCb_ = cb; }
bool Widgeter::begin() { return core_->begin(); }
void Widgeter::loop() { core_->loop(); }
bool Widgeter::online() const { return core_->mqttUp(); }
bool Widgeter::claimed() const { return core_->persist_.owned; }
bool Widgeter::owned() const { return core_->persist_.owned; }
bool Widgeter::cloudEnabled() const { return core_->state_ == wdgr::State::Cloud; }
const char* Widgeter::deviceId() const { return core_->id_.deviceId; }

#endif  // ARDUINO_ARCH_ESP32
