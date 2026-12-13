#pragma once
#include <stdint.h>
#include <stddef.h>
#include <string>
namespace NIMBLE_PROPERTY { enum { WRITE = 1, WRITE_NR = 2, NOTIFY = 4 }; }
struct NimBLEAttValue { size_t size() const; const uint8_t* data() const; };
struct NimBLEConnInfo { uint16_t getConnHandle() const; uint16_t getMTU() const; };
struct NimBLEServer;
struct NimBLEServerCallbacks { virtual ~NimBLEServerCallbacks() {}
  virtual void onConnect(NimBLEServer*, NimBLEConnInfo&) {} virtual void onDisconnect(NimBLEServer*, NimBLEConnInfo&, int) {} virtual void onMTUChange(uint16_t, NimBLEConnInfo&) {} };
struct NimBLECharacteristic;
struct NimBLECharacteristicCallbacks { virtual ~NimBLECharacteristicCallbacks() {} virtual void onWrite(NimBLECharacteristic*, NimBLEConnInfo&) {} };
struct NimBLECharacteristic { void setCallbacks(NimBLECharacteristicCallbacks*); NimBLEAttValue getValue() const; bool notify(const uint8_t*, size_t, uint16_t); };
struct NimBLEService { NimBLECharacteristic* createCharacteristic(const char*, uint32_t); bool start(); };
struct NimBLEServer { void setCallbacks(NimBLEServerCallbacks*); NimBLEService* createService(const char*); bool disconnect(uint16_t); };
struct NimBLEAdvertising { bool start(); bool stop(); bool isAdvertising(); void setName(const std::string&); void addServiceUUID(const char*); void enableScanResponse(bool); };
struct NimBLEDevice { static bool init(const std::string&); static bool setMTU(uint16_t); static NimBLEServer* createServer(); static NimBLEAdvertising* getAdvertising(); };
