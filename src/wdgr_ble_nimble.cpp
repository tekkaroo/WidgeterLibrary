// Widgeter - NimBLE-Arduino transport (library "NimBLE-Arduino" 2.x by h2zero).
// Up to WDGR_MAX_LINKS (= sessions + 1) simultaneous phone connections: the extra link lets the library decide
// whether to displace an idle session or answer "busy". Needs the NimBLE stack built for at least that many
// connections (CONFIG_BT_NIMBLE_MAX_CONNECTIONS, default 3); verify on hardware.
// Host-task callbacks only copy bytes into a queue; poll() hands them to the Widgeter task.
#if defined(ARDUINO_ARCH_ESP32)

#include "wdgr_ble.h"
#include "wdgr_limits.h"

#include <Arduino.h>
#include <NimBLEDevice.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>

namespace wdgr {
namespace {

struct Event {
  uint8_t type;  // 1 connect, 2 disconnect, 3 data, 4 mtu
  uint8_t link;
  uint16_t len;  // data length, or maxChunk for connect/mtu
  uint8_t data[247];
};

class Nimble : public BleTransport, public NimBLEServerCallbacks, public NimBLECharacteristicCallbacks {
 public:
  bool begin(const char* name, BleListener* listener) override {
    listener_ = listener;
    queue_ = xQueueCreate(16, sizeof(Event));
    if (!queue_) return false;
    for (int i = 0; i < WDGR_MAX_LINKS; i++) handle_[i] = 0xffff;
    NimBLEDevice::init(name);
    NimBLEDevice::setMTU(247);
    server_ = NimBLEDevice::createServer();
    server_->setCallbacks(this);
    NimBLEService* svc = server_->createService(WDGR_BLE_SERVICE_UUID);
    NimBLECharacteristic* rx = svc->createCharacteristic(WDGR_BLE_RX_UUID, NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_NR);
    rx->setCallbacks(this);
    tx_ = svc->createCharacteristic(WDGR_BLE_TX_UUID, NIMBLE_PROPERTY::NOTIFY);
    svc->start();
    NimBLEAdvertising* adv = NimBLEDevice::getAdvertising();
    adv->setName(name);
    adv->addServiceUUID(WDGR_BLE_SERVICE_UUID);
    adv->enableScanResponse(true);
    started_ = true;
    return true;
  }

  void advertise(bool on) override {
    if (!started_ || on == advertising_) return;
    NimBLEAdvertising* adv = NimBLEDevice::getAdvertising();
    if (on) adv->start(); else adv->stop();
    advertising_ = on;
  }

  bool send(int link, const uint8_t* data, size_t len) override {
    if (link < 0 || link >= WDGR_MAX_LINKS || handle_[link] == 0xffff) return false;
    return tx_->notify(data, len, handle_[link]);
  }

  void disconnect(int link) override {
    if (link >= 0 && link < WDGR_MAX_LINKS && handle_[link] != 0xffff) server_->disconnect(handle_[link]);
  }

  void poll() override {
    if (!queue_) return;
    Event e;
    while (xQueueReceive(queue_, &e, 0) == pdTRUE) {
      if (e.type == 1) listener_->bleConnected(e.link, e.len);
      else if (e.type == 4) listener_->bleMtu(e.link, e.len);
      else if (e.type == 2) listener_->bleDisconnected(e.link);
      else if (e.type == 3) listener_->bleData(e.link, e.data, e.len);
    }
    // The stack stops advertising when a link is made; resume while a slot is free.
    if (advertising_ && connected_ < WDGR_MAX_LINKS && !NimBLEDevice::getAdvertising()->isAdvertising()) {
      NimBLEDevice::getAdvertising()->start();
    }
  }

  void end() override {
    if (!started_) return;
    advertise(false);
    for (int i = 0; i < WDGR_MAX_LINKS; i++) disconnect(i);
  }

  // ---- host task callbacks
  void onConnect(NimBLEServer* s, NimBLEConnInfo& info) override {
    int link = -1;
    for (int i = 0; i < WDGR_MAX_LINKS; i++) if (handle_[i] == 0xffff) { link = i; break; }
    if (link < 0) { s->disconnect(info.getConnHandle()); return; }
    handle_[link] = info.getConnHandle();
    connected_++;
    Event e = {1, (uint8_t)link, (uint16_t)(info.getMTU() > 3 ? info.getMTU() - 3 : 20), {0}};
    xQueueSend(queue_, &e, 0);
  }

  void onDisconnect(NimBLEServer*, NimBLEConnInfo& info, int) override {
    int link = find(info.getConnHandle());
    if (link < 0) return;
    handle_[link] = 0xffff;
    if (connected_ > 0) connected_--;
    Event e = {2, (uint8_t)link, 0, {0}};
    xQueueSend(queue_, &e, portMAX_DELAY);  // a lost disconnect would leave a session open
  }

  void onMTUChange(uint16_t mtu, NimBLEConnInfo& info) override {
    int link = find(info.getConnHandle());
    if (link < 0) return;
    Event e = {4, (uint8_t)link, (uint16_t)(mtu > 3 ? mtu - 3 : 20), {0}};
    xQueueSend(queue_, &e, 0);
  }

  void onWrite(NimBLECharacteristic* c, NimBLEConnInfo& info) override {
    int link = find(info.getConnHandle());
    if (link < 0) return;
    NimBLEAttValue v = c->getValue();
    size_t n = v.size() > sizeof(Event::data) ? sizeof(Event::data) : v.size();
    Event e;
    e.type = 3; e.link = (uint8_t)link; e.len = (uint16_t)n;
    memcpy(e.data, v.data(), n);
    // Dropping a chunk would corrupt the message; the engine detects the gap and resyncs.
    xQueueSend(queue_, &e, pdMS_TO_TICKS(50));
  }

 private:
  int find(uint16_t h) {
    for (int i = 0; i < WDGR_MAX_LINKS; i++) if (handle_[i] == h) return i;
    return -1;
  }
  BleListener* listener_ = nullptr;
  QueueHandle_t queue_ = nullptr;
  NimBLEServer* server_ = nullptr;
  NimBLECharacteristic* tx_ = nullptr;
  uint16_t handle_[WDGR_MAX_LINKS];
  int connected_ = 0;
  bool started_ = false;
  bool advertising_ = false;
};

}  // namespace

BleTransport* createNimbleTransport() { return new Nimble(); }

}  // namespace wdgr

#endif  // ARDUINO_ARCH_ESP32
