#pragma once
#include <stdint.h>
#include <stddef.h>
#include <functional>
#include "WiFiClientSecure.h"
#define MQTT_CONNECT_BAD_CREDENTIALS 4
#define MQTT_CONNECT_UNAUTHORIZED 5
struct PubSubClient {
  PubSubClient(Client&); bool setBufferSize(uint16_t); PubSubClient& setKeepAlive(uint16_t);
  PubSubClient& setCallback(void (*cb)(char*, uint8_t*, unsigned int)); PubSubClient& setServer(const char*, uint16_t);
  bool connect(const char*, const char*, const char*); bool connect(const char*, const char*, const char*, const char*, uint8_t, bool, const char*);
  void disconnect(); bool connected(); int state(); bool loop(); bool subscribe(const char*, uint8_t = 0);
  bool publish(const char*, const uint8_t*, unsigned int, bool);
};
