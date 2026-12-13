#include "wdgr_session.h"

#include <ArduinoJson.h>
#include <stdio.h>
#include <string.h>

namespace wdgr {

namespace {
const uint32_t HANDSHAKE_TIMEOUT_MS = 30000;
const uint8_t MAX_AUTH_FAILURES = 5;
const uint32_t LOCKOUT_MS = 60000;
const size_t PLAIN_MAX = 880;                  // largest inner message, bytes
const size_t ENVELOPE_MAX = PLAIN_MAX * 2 + 100;

// Scratch space shared by all sessions. Sessions are only ever driven from the one task that
// calls onChunk()/tick()/push, so one set of buffers is enough and saves RAM.
uint8_t g_plain[PLAIN_MAX + 1];
char g_envelope[ENVELOPE_MAX + 1];

uint8_t nextSeq(uint8_t s) { return s >= 127 ? 1 : s + 1; }  // 0 only ever marks a first frame

void copyStr(char* dst, const char* src, size_t cap) {
  if (!src) src = "";
  strncpy(dst, src, cap - 1);
  dst[cap - 1] = '\0';
}
}  // namespace

Session::Session() {
  host_ = nullptr;
  throttle_ = nullptr;
  sink_ = nullptr;
  sinkCtx_ = nullptr;
  maxChunk_ = 20;
  rxLen_ = 0;
  rxSeq_ = 0;
  discarding_ = false;
  state_ = IDLE;
  startedAt_ = 0;
  appCounter_ = 0;
  devCounter_ = 0;
  subscribed_ = false;
  busy_ = false;
  now_ = 0;
  lastActivity_ = 0;
  wipe();
}

void Session::init(SessionHost* host, Throttle* throttle, ChunkSink sink, void* sinkCtx) {
  host_ = host;
  throttle_ = throttle;
  sink_ = sink;
  sinkCtx_ = sinkCtx;
}

void Session::wipe() {
  memset(na_, 0, sizeof(na_));
  memset(nd_, 0, sizeof(nd_));
  memset(encKey_, 0, sizeof(encKey_));
  memset(macKey_, 0, sizeof(macKey_));
  appCounter_ = 0;
  devCounter_ = 0;
  subscribed_ = false;
  state_ = IDLE;
  startedAt_ = 0;
}

void Session::reset() {
  bool wasCommitted = state_ == COMMITTED;
  rxLen_ = 0;
  rxSeq_ = 0;
  discarding_ = false;
  bool hadSession = state_ != IDLE;
  busy_ = false;
  wipe();
  if (hadSession && host_) host_->sessionEnded(this, wasCommitted);
}

void Session::tick(uint32_t nowMs) {
  if (state_ == CHALLENGED && (uint32_t)(nowMs - startedAt_) > HANDSHAKE_TIMEOUT_MS) {
    sendError("timeout");
    wipe();
  }
  if (throttle_ && throttle_->lockUntil && (int32_t)(nowMs - throttle_->lockUntil) >= 0) {
    throttle_->lockUntil = 0;
  }
}

// ---------------------------------------------------------------- framing

void Session::onChunk(const uint8_t* data, size_t len, uint32_t nowMs) {
  now_ = nowMs;
  if (len < 1) return;
  uint8_t hdr = data[0];
  uint8_t seq = hdr & 0x7f;
  if (seq == 0) {
    rxLen_ = 0;
    discarding_ = false;
  } else if (discarding_) {
    if (hdr & FRAME_FINAL) discarding_ = false;
    return;
  } else if (seq != rxSeq_ || rxLen_ == 0) {
    rxLen_ = 0;
    rxSeq_ = 0;
    discarding_ = true;
    sendError("framing");
    return;
  }
  size_t n = len - 1;
  if (rxLen_ + n > WDGR_MAX_MESSAGE) {
    rxLen_ = 0;
    rxSeq_ = 0;
    discarding_ = !(hdr & FRAME_FINAL);
    sendError("too_large");
    return;
  }
  memcpy(rx_ + rxLen_, data + 1, n);
  rxLen_ += n;
  rxSeq_ = nextSeq(seq);
  if (hdr & FRAME_FINAL) {
    rx_[rxLen_] = '\0';
    size_t msgLen = rxLen_;
    rxLen_ = 0;
    rxSeq_ = 0;
    handleMessage(rx_, msgLen, nowMs);
    memset(rx_, 0, msgLen);
  }
}

void Session::sendFramed(const char* json) {
  if (!sink_) return;
  size_t len = strlen(json);
  size_t per = maxChunk_ - 1;
  uint8_t chunk[256];
  if (per > sizeof(chunk) - 1) per = sizeof(chunk) - 1;
  uint8_t seq = 0;
  size_t off = 0;
  do {
    size_t n = len - off < per ? len - off : per;
    bool last = off + n >= len;
    chunk[0] = seq | (last ? FRAME_FINAL : 0);
    memcpy(chunk + 1, json + off, n);
    sink_(sinkCtx_, chunk, n + 1);
    off += n;
    seq = nextSeq(seq);
  } while (off < len);
}

void Session::sendError(const char* code, const char* detail) {
  JsonDocument doc;
  doc["op"] = "error";
  doc["code"] = code;
  if (detail) doc["detail"] = detail;
  char out[200];
  serializeJson(doc, out, sizeof(out));
  sendFramed(out);
}

// Everything after auth_ok travels in envelopes: {"op":"s","c":N,"ct":hex,"tag":hex}.
void Session::sendSecure(const char* innerJson) {
  size_t n = strlen(innerJson);
  if (n > PLAIN_MAX || state_ < AUTHED) return;
  uint32_t c = ++devCounter_;
  memcpy(g_plain, innerJson, n);
  messageXor(encKey_, 1, c, g_plain, n);
  uint8_t tag[SHA256_LEN];
  messageTag(macKey_, 1, c, g_plain, n, tag);
  char tagHex[SHA256_LEN * 2 + 1];
  toHex(tag, SHA256_LEN, tagHex);
  int w = snprintf(g_envelope, sizeof(g_envelope), "{\"op\":\"s\",\"c\":%lu,\"ct\":\"", (unsigned long)c);
  toHex(g_plain, n, g_envelope + w);
  w += (int)(n * 2);
  snprintf(g_envelope + w, sizeof(g_envelope) - w, "\",\"tag\":\"%s\"}", tagHex);
  memset(g_plain, 0, n);
  sendFramed(g_envelope);
}

void Session::sendSecureError(const char* code, const char* detail) {
  JsonDocument doc;
  doc["op"] = "error";
  doc["code"] = code;
  if (detail) doc["detail"] = detail;
  char out[240];
  serializeJson(doc, out, sizeof(out));
  sendSecure(out);
}

// ---------------------------------------------------------------- handshake

void Session::handleMessage(char* msg, size_t len, uint32_t nowMs) {
  JsonDocument doc;
  if (deserializeJson(doc, msg, len)) {
    sendError("bad_json");
    return;
  }
  const char* op = doc["op"] | "";
  if (strcmp(op, "hello") == 0) {
    if ((doc["v"] | 0) != PROTOCOL_VERSION) return sendError("unsupported_version");
    onHello(doc["na"] | "", nowMs);
  } else if (strcmp(op, "auth") == 0) {
    if (state_ != CHALLENGED) return sendError("bad_state");
    onAuth(doc["ap"] | "", nowMs);
  } else if (strcmp(op, "s") == 0) {
    if (state_ < AUTHED) return sendError("bad_state");
    onSecure(&doc, nowMs);
  } else {
    sendError("unknown_op");
  }
}

void Session::onHello(const char* naHex, uint32_t nowMs) {
  if (busy_) return sendError("busy");
  if (throttle_ && throttle_->lockUntil) return sendError("locked");
  lastActivity_ = nowMs;
  if (state_ == COMMITTED) return sendError("bad_state");
  wipe();
  if (fromHex(naHex, na_, sizeof(na_)) != (int)sizeof(na_)) return sendError("bad_nonce");
  host_->fillRandom(nd_, sizeof(nd_));

  uint8_t dp[SHA256_LEN];
  hmacLabel(host_->unitKey(), UNIT_KEY_LEN, "WDGR2/dev", na_, sizeof(na_), nd_, sizeof(nd_), dp);
  char ndHex[33], dpHex[SHA256_LEN * 2 + 1];
  toHex(nd_, sizeof(nd_), ndHex);
  toHex(dp, SHA256_LEN, dpHex);

  JsonDocument doc;
  doc["op"] = "challenge";
  doc["v"] = PROTOCOL_VERSION;
  doc["device_id"] = host_->deviceId();
  doc["role"] = host_->role();
  doc["product"] = host_->productId();
  doc["state"] = host_->stateName();
  doc["recovery"] = host_->recovery();
  doc["config"] = host_->allowConfig();
  doc["wifi"] = host_->allowConfig() || host_->allowWifi();
  doc["local"] = host_->allowLocal();
  doc["power"] = host_->power();
  doc["nd"] = ndHex;
  doc["dp"] = dpHex;
  char out[460];
  serializeJson(doc, out, sizeof(out));
  state_ = CHALLENGED;
  startedAt_ = nowMs;
  sendFramed(out);
}

void Session::onAuth(const char* apHex, uint32_t nowMs) {
  uint8_t ap[SHA256_LEN], expected[SHA256_LEN];
  hmacLabel(host_->unitKey(), UNIT_KEY_LEN, "WDGR2/app", na_, sizeof(na_), nd_, sizeof(nd_), expected);
  bool ok = fromHex(apHex, ap, SHA256_LEN) == (int)SHA256_LEN && ctEqual(ap, expected, SHA256_LEN);
  if (!ok) {
    wipe();
    if (throttle_ && ++throttle_->failures >= MAX_AUTH_FAILURES) {
      throttle_->failures = 0;
      throttle_->lockUntil = nowMs + LOCKOUT_MS;
      if (!throttle_->lockUntil) throttle_->lockUntil = 1;
    }
    return sendError("auth_failed");
  }
  if (throttle_) throttle_->failures = 0;
  lastActivity_ = nowMs;
  hmacLabel(host_->unitKey(), UNIT_KEY_LEN, "WDGR2/enc", na_, sizeof(na_), nd_, sizeof(nd_), encKey_);
  hmacLabel(host_->unitKey(), UNIT_KEY_LEN, "WDGR2/mac", na_, sizeof(na_), nd_, sizeof(nd_), macKey_);
  state_ = AUTHED;
  sendFramed("{\"op\":\"auth_ok\"}");
}

// ---------------------------------------------------------------- encrypted messages

void Session::onSecure(void* docPtr, uint32_t nowMs) {
  (void)nowMs;
  JsonDocument& doc = *(JsonDocument*)docPtr;
  uint32_t c = doc["c"] | 0u;
  const char* ctHex = doc["ct"] | "";
  const char* tagHex = doc["tag"] | "";
  if (c == 0 || c <= appCounter_) return sendError("bad_counter");
  int n = fromHex(ctHex, g_plain, PLAIN_MAX);
  if (n <= 0) return sendError("bad_ciphertext");
  uint8_t got[SHA256_LEN], want[SHA256_LEN];
  if (fromHex(tagHex, got, SHA256_LEN) != (int)SHA256_LEN) return sendError("bad_tag");
  messageTag(macKey_, 0, c, g_plain, (size_t)n, want);
  if (!ctEqual(got, want, SHA256_LEN)) return sendError("bad_tag");
  appCounter_ = c;
  messageXor(encKey_, 0, c, g_plain, (size_t)n);
  g_plain[n] = '\0';

  JsonDocument inner;
  bool bad = deserializeJson(inner, (const char*)g_plain, (size_t)n) != DeserializationError::Ok;
  memset(g_plain, 0, (size_t)n);  // may have held WiFi / MQTT secrets
  if (bad || !inner.is<JsonObject>()) return sendSecureError("bad_json");
  dispatch(&inner);
}

static bool fieldStr(JsonVariant v, char* dst, size_t cap) {
  if (v.isNull()) return true;
  if (!v.is<const char*>()) return false;
  const char* s = v.as<const char*>();
  if (strlen(s) >= cap) return false;
  copyStr(dst, s, cap);
  return true;
}

void Session::dispatch(void* innerPtr) {
  JsonDocument& m = *(JsonDocument*)innerPtr;
  const char* op = m["op"] | "";
  // Real activity keeps a session from being displaced; keepalives and status polls do not.
  if (strcmp(op, "ping") && strcmp(op, "status") && strcmp(op, "subscribe") && strcmp(op, "unsubscribe")) lastActivity_ = now_;

  if (strcmp(op, "rekey") == 0) {
    if (!host_->allowConfig()) return sendSecureError("not_allowed", "key change is not accepted right now");
    if (state_ != AUTHED && state_ != TESTED) return sendSecureError("bad_state");
    const char* hex = m["key"] | "";
    uint8_t key[UNIT_KEY_LEN];
    if (strlen(hex) != UNIT_KEY_LEN * 2 || fromHex(hex, key, sizeof(key)) != (int)UNIT_KEY_LEN) return sendSecureError("invalid_config", "bad key");
    char err[80] = "";
    bool ok = host_->stageRekey(this, key, err, sizeof(err));
    memset(key, 0, sizeof(key));
    if (!ok) return sendSecureError("storage_failed", err);
    return sendSecure("{\"op\":\"rekey_ok\"}");
  }

  if (strcmp(op, "config") == 0) {
    // Full config (claim, server settings) only while unclaimed, local, or in the recovery window. An owner
    // may change just the Wi-Fi at any time.
    bool full = host_->allowConfig();
    if (!full && !host_->allowWifi()) return sendSecureError("not_allowed", "config is not accepted right now");
    if (state_ != AUTHED && state_ != TESTED) return sendSecureError("bad_state");
    ConfigRequest req;
    memset(&req, 0, sizeof(req));
    JsonVariant wifi = m["wifi"];
    if (!wifi.isNull()) {
      if (!wifi.is<JsonObject>() || !fieldStr(wifi["ssid"], req.ssid, sizeof(req.ssid)) ||
          !fieldStr(wifi["pass"], req.pass, sizeof(req.pass)) || !req.ssid[0]) {
        return sendSecureError("invalid_config", "bad wifi");
      }
      req.hasWifi = true;
    }
    JsonVariant mqtt = m["mqtt"];
    if (!mqtt.isNull()) {
      if (!mqtt.is<JsonObject>() || !fieldStr(mqtt["password"], req.mqttPassword, sizeof(req.mqttPassword)) ||
          !req.mqttPassword[0] || !fieldStr(mqtt["host"], req.mqttHost, sizeof(req.mqttHost))) {
        return sendSecureError("invalid_config", "bad mqtt");
      }
      req.mqttPort = (uint16_t)(mqtt["port"] | 0);
      req.hasMqtt = true;
    }
    if (!full && req.hasMqtt) return sendSecureError("not_allowed", "only the Wi-Fi can be changed right now");
    if (!req.hasWifi && !req.hasMqtt) return sendSecureError("invalid_config", "nothing to configure");
    char err[80] = "";
    state_ = TESTING;
    sendSecure("{\"op\":\"config_ok\"}");
    if (!host_->startConfigTest(this, req, err, sizeof(err))) {
      state_ = AUTHED;
      memset(&req, 0, sizeof(req));
      return sendSecureError("invalid_config", err);
    }
    memset(&req, 0, sizeof(req));
    return;
  }

  if (strcmp(op, "commit") == 0 && (m["local"] | false)) {
    if (!host_->allowConfig()) return sendSecureError("not_allowed", "claim is not accepted right now");
    if (state_ != AUTHED) return sendSecureError("bad_state");
    char err[80] = "";
    if (!host_->commitLocal(this, err, sizeof(err))) {
      if (!strcmp(err, "rekey_required")) return sendSecureError("rekey_required", "send rekey before committing");
      return sendSecureError("storage_failed", err);
    }
    sendSecure("{\"op\":\"commit_ok\"}");
    state_ = COMMITTED;
    return;
  }

  if (strcmp(op, "commit") == 0) {
    if (state_ != TESTED) return sendSecureError("bad_state", "test the config first");
    char err[80] = "";
    if (!host_->commitConfig(this, err, sizeof(err))) return sendSecureError("storage_failed", err);
    sendSecure("{\"op\":\"commit_ok\"}");
    state_ = COMMITTED;
    return;
  }

  if (strcmp(op, "ping") == 0) return sendSecure("{\"op\":\"pong\"}");

  // ---- local control (running device) ----
  bool localOp = !strcmp(op, "widget_set") || !strcmp(op, "widget_get") || !strcmp(op, "state") ||
                 !strcmp(op, "subscribe") || !strcmp(op, "unsubscribe") || !strcmp(op, "status") ||
                 !strcmp(op, "cloud_off") || !strcmp(op, "cloud_on");
  if (!localOp) return sendSecureError("unknown_op");
  if (!host_->allowLocal()) return sendSecureError("not_allowed", "local control is not available");

  if (strcmp(op, "widget_set") == 0) {
    const char* slot = m["slot"] | "";
    JsonVariant v = m["value"];
    char value[VALUE_LEN];
    if (v.is<const char*>()) copyStr(value, v.as<const char*>(), sizeof(value));
    else if (v.is<bool>()) copyStr(value, v.as<bool>() ? "1" : "0", sizeof(value));
    else if (v.is<double>() || v.is<long>()) snprintf(value, sizeof(value), "%g", v.as<double>());
    else return sendSecureError("invalid_value");
    char err[40] = "";
    if (!host_->widgetSet(slot, value, err, sizeof(err))) return sendSecureError(err[0] ? err : "unknown_slot");
    return sendSecure("{\"op\":\"ok\",\"re\":\"widget_set\"}");
  }
  if (strcmp(op, "widget_get") == 0) {
    const char* slot = m["slot"] | "";
    char value[VALUE_LEN];
    if (!host_->widgetGet(slot, value, sizeof(value))) return sendSecureError("unknown_slot");
    JsonDocument r;
    r["op"] = "value";
    r["slot"] = slot;
    r["value"] = value;
    char out[240];
    serializeJson(r, out, sizeof(out));
    return sendSecure(out);
  }
  if (strcmp(op, "state") == 0) {
    struct Ctx { JsonDocument* doc; } ctx;
    JsonDocument r;
    r["op"] = "state";
    JsonObject w = r["widgets"].to<JsonObject>();
    ctx.doc = &r;
    host_->widgetList([](void* c, const char* slot, const char* value) {
      JsonDocument* d = ((Ctx*)c)->doc;
      if (measureJson(*d) < PLAIN_MAX - 140) (*d)["widgets"][slot] = value;
    }, &ctx);
    (void)w;
    char* out = (char*)g_envelope;  // reuse: sendSecure copies into g_plain first
    size_t n = serializeJson(r, out, PLAIN_MAX);
    out[n] = '\0';
    char tmp[PLAIN_MAX + 1];
    memcpy(tmp, out, n + 1);
    return sendSecure(tmp);
  }
  if (strcmp(op, "status") == 0) return sendStatus();
  if (strcmp(op, "cloud_off") == 0) {
    char err[40] = "";
    if (!host_->cloudOff(err, sizeof(err))) return sendSecureError(err[0] ? err : "bad_state");
    return sendSecure("{\"op\":\"cloud_off_ok\"}");
  }
  if (strcmp(op, "cloud_on") == 0) {
    char err[40] = "";
    if (!host_->cloudOn(err, sizeof(err))) return sendSecureError(err[0] ? err : "bad_state");
    return sendSecure("{\"op\":\"cloud_on_ok\"}");
  }
  if (strcmp(op, "subscribe") == 0) {
    subscribed_ = true;
    return sendSecure("{\"op\":\"ok\",\"re\":\"subscribe\"}");
  }
  if (strcmp(op, "unsubscribe") == 0) {
    subscribed_ = false;
    return sendSecure("{\"op\":\"ok\",\"re\":\"unsubscribe\"}");
  }
}

void Session::testProgress(const char* step) {
  if (state_ != TESTING) return;
  char out[60];
  snprintf(out, sizeof(out), "{\"op\":\"progress\",\"step\":\"%s\"}", step);
  sendSecure(out);
}

void Session::testResult(bool ok, const char* errorCode) {
  if (state_ != TESTING) return;
  if (ok) {
    state_ = TESTED;
    sendSecure("{\"op\":\"test_ok\"}");
  } else {
    state_ = AUTHED;  // the app may send a corrected config
    char out[100];
    snprintf(out, sizeof(out), "{\"op\":\"test_failed\",\"code\":\"%s\"}", errorCode ? errorCode : "unknown");
    sendSecure(out);
  }
}

void Session::sendStatus() {
  JsonDocument r;
  r["op"] = "status";
  r["state"] = host_->stateName();
  r["recovery"] = host_->recovery();
  r["online"] = host_->online();
  r["power"] = host_->power();
  r["sessions"] = host_->openSessions();
  r["ssid"] = host_->ssid();
  r["lib"] = WDGR_LIB_VERSION;
  static const char* const feats[] = WDGR_FEATURE_LIST;
  JsonArray fa = r["feat"].to<JsonArray>();
  for (const char* f : feats) fa.add(f);
  char out[340];
  serializeJson(r, out, sizeof(out));
  sendSecure(out);
}

void Session::pushStatus() {
  if (!subscribed_ || state_ < AUTHED || !host_->allowLocal()) return;
  sendStatus();
}

void Session::notifyDisplaced() {
  if (state_ >= AUTHED) sendSecureError("displaced");
  else sendError("displaced");
}

void Session::pushValue(const char* slot, const char* value) {
  if (!subscribed_ || state_ < AUTHED) return;
  JsonDocument r;
  r["op"] = "value";
  r["slot"] = slot;
  r["value"] = value;
  char out[240];
  serializeJson(r, out, sizeof(out));
  sendSecure(out);
}

}  // namespace wdgr
