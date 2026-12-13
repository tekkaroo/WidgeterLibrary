// Widgeter - Bluetooth session engine (WDGR2). Transport independent: the BLE layer feeds raw
// characteristic writes into onChunk() and ships whatever the engine emits through the chunk
// sink. Plain C++ (plus ArduinoJson), so it compiles and is tested on a desktop too.
// See PROTOCOL.md for the wire format.
//
// One Session is one phone connection. After the unit-key handshake every message is an
// encrypted, MAC'd envelope with a per-direction counter. What a session may do depends on the
// device (SessionHost::allowConfig / allowLocal): claim and recovery send "config" (and "rekey")
// then "commit"; local control sends "widget_set", "widget_get", "state", "subscribe", "status",
// "cloud_off" and "cloud_on".
#pragma once
#include "wdgr_crypto.h"
#include "wdgr_limits.h"

namespace wdgr {

struct ConfigRequest {
  bool hasWifi;
  char ssid[SSID_LEN];
  char pass[WIFI_PASS_LEN];
  bool hasMqtt;
  char mqttPassword[MQTT_PASS_LEN];
  char mqttHost[HOST_LEN];  // optional, empty = identity default
  uint16_t mqttPort;        // 0 = identity default
};

// Brute-force throttling shared by all sessions of a device.
struct Throttle {
  uint8_t failures;
  uint32_t lockUntil;
};

class Session;

class SessionHost {
 public:
  virtual ~SessionHost() {}
  virtual void fillRandom(uint8_t* out, size_t n) = 0;
  virtual const uint8_t* unitKey() = 0;  // UNIT_KEY_LEN bytes
  virtual const char* deviceId() = 0;
  virtual const char* role() = 0;
  virtual const char* productId() = 0;
  virtual const char* stateName() = 0;   // "unclaimed" | "local" | "cloud"
  virtual bool recovery() = 0;           // recovery window open
  virtual bool online() = 0;             // connected to the server right now
  virtual const char* power() = 0;       // "mains" | "battery"
  virtual int openSessions() = 0;

  virtual bool allowConfig() = 0;  // unclaimed, local, or cloud with the recovery window open
  virtual bool allowLocal() = 0;   // owned (and local control enabled while on the cloud)
  virtual bool allowWifi() = 0;    // a Wi-Fi-only "config" is accepted (owned, local control enabled)
  virtual const char* ssid() = 0;  // configured Wi-Fi network name, "" if none

  // Start testing a received config (WiFi, NTP, MQTT). MUST return quickly and report later via
  // session->testProgress() / session->testResult(); never call those from inside this method.
  // Returns false (with err) if the request is unusable.
  virtual bool startConfigTest(Session* session, const ConfigRequest& req, char* err, size_t cap) = 0;
  // Persist the config that last passed its test.
  virtual bool commitConfig(Session* session, char* err, size_t cap) = 0;
  // Stage a new unit key; it is applied by commitConfig / commitLocal and dropped if the session
  // ends first. Called only when allowConfig().
  virtual bool stageRekey(Session* session, const uint8_t key[UNIT_KEY_LEN], char* err, size_t cap) = 0;
  // Finish a claim (or a key change) without the cloud: owned, cloud off, no Wi-Fi test. Sets err to
  // "rekey_required" when an unclaimed device has no staged key.
  virtual bool commitLocal(Session* session, char* err, size_t cap) = 0;
  // Local control only. cloudOff keeps the saved credentials; cloudOn sets err "no_credentials" if none.
  virtual bool cloudOff(char* err, size_t cap) = 0;
  virtual bool cloudOn(char* err, size_t cap) = 0;

  virtual bool widgetSet(const char* slot, const char* value, char* err, size_t cap) = 0;
  virtual bool widgetGet(const char* slot, char* out, size_t cap) = 0;
  typedef void (*WidgetVisitor)(void* ctx, const char* slot, const char* value);
  virtual void widgetList(WidgetVisitor visit, void* ctx) = 0;

  virtual void sessionEnded(Session* session, bool committed) { (void)session; (void)committed; }
};

class Session {
 public:
  typedef void (*ChunkSink)(void* ctx, const uint8_t* data, size_t len);
  enum State { IDLE, CHALLENGED, AUTHED, TESTING, TESTED, COMMITTED };

  Session();
  void init(SessionHost* host, Throttle* throttle, ChunkSink sink, void* sinkCtx);
  void setMaxChunk(size_t n) { maxChunk_ = n < 2 ? 2 : n; }  // ATT payload size (MTU - 3)

  void onChunk(const uint8_t* data, size_t len, uint32_t nowMs);
  void tick(uint32_t nowMs);
  void reset();  // call on disconnect
  void touch(uint32_t nowMs) { lastActivity_ = nowMs; }
  uint32_t lastActivity() const { return lastActivity_; }  // call when the link connects
  // Slot policy (PROTOCOL.md): a session with no real activity for WDGR_IDLE_MS may be displaced.
  bool idle(uint32_t nowMs) const { return (uint32_t)(nowMs - lastActivity_) >= WDGR_IDLE_MS; }
  void notifyDisplaced();   // tell the phone why it is about to be disconnected
  void markBusy() { busy_ = true; }  // no slot for this link: answer "busy" to hello
  void pushStatus();        // status change for subscribed sessions

  // Feedback from the host's config test (see SessionHost::startConfigTest).
  void testProgress(const char* step);                 // "wifi" | "time" | "mqtt"
  void testResult(bool ok, const char* errorCode);     // e.g. "wifi_auth_failed"

  // Local control: the host calls this when a widget value changed.
  void pushValue(const char* slot, const char* value);

  State state() const { return state_; }
  bool authenticated() const { return state_ >= AUTHED; }
  bool subscribed() const { return subscribed_; }

 private:
  void handleMessage(char* msg, size_t len, uint32_t nowMs);
  void onHello(const char* naHex, uint32_t nowMs);
  void onAuth(const char* apHex, uint32_t nowMs);
  void onSecure(void* doc, uint32_t nowMs);
  void dispatch(void* doc);
  void sendFramed(const char* json);
  void sendError(const char* code, const char* detail = nullptr);
  void sendSecure(const char* innerJson);
  void sendSecureError(const char* code, const char* detail = nullptr);
  void sendStatus();
  void wipe();

  SessionHost* host_;
  Throttle* throttle_;
  ChunkSink sink_;
  void* sinkCtx_;
  size_t maxChunk_;

  char rx_[WDGR_MAX_MESSAGE + 1];
  size_t rxLen_;
  uint8_t rxSeq_;
  bool discarding_;

  State state_;
  uint32_t startedAt_;
  uint8_t na_[16];
  uint8_t nd_[16];
  uint8_t encKey_[SHA256_LEN];
  uint8_t macKey_[SHA256_LEN];
  uint32_t appCounter_;   // last accepted counter from the app
  uint32_t devCounter_;   // last counter used for a device message
  bool subscribed_;
  bool busy_;
  uint32_t now_;
  uint32_t lastActivity_;
};

}  // namespace wdgr
