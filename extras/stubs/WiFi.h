#pragma once
#include <time.h>
typedef enum { WL_IDLE_STATUS, WL_NO_SSID_AVAIL, WL_CONNECTED, WL_CONNECT_FAILED, WL_DISCONNECTED } wl_status_t;
enum { WIFI_STA };
struct WiFiClass { void mode(int); void persistent(bool); void setAutoReconnect(bool); wl_status_t status(); void begin(const char*, const char*); void disconnect(bool, bool); int RSSI(); };
extern WiFiClass WiFi; void configTime(long, int, const char*, const char*);
