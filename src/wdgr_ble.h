// Widgeter - Bluetooth transport interface. The session engine is transport independent; the
// ESP32 build uses the NimBLE implementation in wdgr_ble_nimble.cpp.
// All callbacks are delivered from poll(), i.e. on the Arduino loop task, never from the BLE host task.
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace wdgr {

// Service and characteristics (see PROTOCOL.md). The app writes to RX and receives notifications on TX.
#define WDGR_BLE_SERVICE_UUID "db4d5bb1-e99a-4eaa-9fda-e17fabf14453"
#define WDGR_BLE_RX_UUID "141c2eb1-0b5d-4618-b1a8-379a5615b62f"
#define WDGR_BLE_TX_UUID "5fdc12e9-7afd-43ea-9fad-e29f57e71a00"

class BleListener {
 public:
  virtual ~BleListener() {}
  virtual void bleConnected(int link, size_t maxChunk) = 0;
  virtual void bleMtu(int link, size_t maxChunk) = 0;
  virtual void bleDisconnected(int link) = 0;
  virtual void bleData(int link, const uint8_t* data, size_t len) = 0;
};

class BleTransport {
 public:
  virtual ~BleTransport() {}
  virtual bool begin(const char* deviceName, BleListener* listener) = 0;
  virtual void advertise(bool on) = 0;
  virtual bool send(int link, const uint8_t* data, size_t len) = 0;
  virtual void disconnect(int link) = 0;
  virtual void poll() = 0;  // delivers queued events to the listener
  virtual void end() = 0;
};

BleTransport* createNimbleTransport();

}  // namespace wdgr
