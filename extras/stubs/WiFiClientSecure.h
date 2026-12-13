#pragma once
struct Client { virtual ~Client() {} };
struct WiFiClientSecure : Client { void setCACert(const char*); };
