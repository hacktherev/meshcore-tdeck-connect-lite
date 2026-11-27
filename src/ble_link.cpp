#include "ble_link.h"
#include <NimBLEDevice.h>
#include <mutex>
#include "protocol.h"

static const char* SVC_UUID_STR = "6E400001-B5A3-F393-E0A9-E50E24DCCA9E";
static const char* RX_UUID_STR = "6E400002-B5A3-F393-E0A9-E50E24DCCA9E";  // we write here
static const char* TX_UUID_STR = "6E400003-B5A3-F393-E0A9-E50E24DCCA9E";  // node notifies here

struct RxFrame {
  uint16_t len;
  uint8_t buf[MAX_FRAME];
};

static QueueHandle_t rxQueue = nullptr;
static std::mutex scanMtx;
static std::vector<FoundNode> found;

static volatile LinkState state = LinkState::Idle;
static volatile bool dropped = false;
static volatile bool userDisconnect = false;
static volatile bool connectBusy = false;
static volatile uint32_t connectPin = 123456;
static volatile int lastDiscReason = 0;
static volatile uint32_t dropCount = 0;

static NimBLEClient* client = nullptr;
static NimBLERemoteCharacteristic* rxChr = nullptr;
static std::string targetAddr;
static uint8_t targetType = 0;

// ---------- scanning ----------
class ScanCB : public NimBLEScanCallbacks {
  void onResult(const NimBLEAdvertisedDevice* d) override {
    std::string name = d->haveName() ? d->getName() : std::string();
    bool isMc = d->isAdvertisingService(NimBLEUUID(SVC_UUID_STR)) || name.rfind("MeshCore", 0) == 0;
    if (!isMc) return;
    std::string a = d->getAddress().toString();
    std::lock_guard<std::mutex> lk(scanMtx);
    for (auto& f : found) {
      if (f.addr == a) {
        f.rssi = d->getRSSI();
        if (!name.empty()) f.name = name;
        return;
      }
    }
    FoundNode n;
    n.name = name.empty() ? a : name;
    n.addr = a;
    n.addrType = d->getAddress().getType();
    n.rssi = d->getRSSI();
    found.push_back(n);
  }
};
static ScanCB scanCB;

// ---------- connection ----------
class ClientCB : public NimBLEClientCallbacks {
  void onDisconnect(NimBLEClient* c, int reason) override {
    if (state == LinkState::Ready) {
      lastDiscReason = reason;
      state = LinkState::Idle;
      if (!userDisconnect) {
        dropped = true;
        dropCount++;
      }
    }
    rxChr = nullptr;
  }
  void onPassKeyEntry(NimBLEConnInfo& info) override { NimBLEDevice::injectPassKey(info, connectPin); }
  void onConfirmPasskey(NimBLEConnInfo& info, uint32_t pin) override {
    NimBLEDevice::injectConfirmPasskey(info, true);
  }
};
static ClientCB clientCB;

static void onNotify(NimBLERemoteCharacteristic* chr, uint8_t* data, size_t len, bool isNotify) {
  if (!rxQueue || len == 0) return;
  RxFrame f;
  f.len = len > MAX_FRAME ? MAX_FRAME : len;
  memcpy(f.buf, data, f.len);
  xQueueSend(rxQueue, &f, 0);
}

enum class TryResult { Ok, ConnFail, AuthFail, SvcFail };

static TryResult tryPairAndSubscribe(const NimBLEAddress& addr) {
  state = LinkState::Connecting;
  if (!client->connect(addr)) return TryResult::ConnFail;

  state = LinkState::Pairing;
  bool ok = client->secureConnection();
  if (!ok || !client->getConnInfo().isEncrypted()) {
    client->disconnect();
    return TryResult::AuthFail;
  }

  NimBLERemoteService* svc = client->getService(NimBLEUUID(SVC_UUID_STR));
  if (!svc) {
    client->disconnect();
    return TryResult::SvcFail;
  }
  rxChr = svc->getCharacteristic(NimBLEUUID(RX_UUID_STR));
  NimBLERemoteCharacteristic* tx = svc->getCharacteristic(NimBLEUUID(TX_UUID_STR));
  if (!rxChr || !tx || !tx->subscribe(true, onNotify)) {
    client->disconnect();
    return TryResult::SvcFail;
  }
  return TryResult::Ok;
}

static void connectTask(void*) {
  NimBLEScan* scan = NimBLEDevice::getScan();
  if (scan->isScanning()) scan->stop();

  if (!client) {
    client = NimBLEDevice::createClient();
    client->setClientCallbacks(&clientCB, false);
    client->setConnectTimeout(8000);
  }
  if (client->isConnected()) client->disconnect();

  NimBLEAddress addr(targetAddr, targetType);
  bool hadBond = NimBLEDevice::isBonded(addr);

  TryResult r = tryPairAndSubscribe(addr);

  // Node may have forgotten us: wipe our side of the pairing and try once more with the PIN.
  if (r == TryResult::AuthFail && hadBond) {
    vTaskDelay(pdMS_TO_TICKS(400));
    NimBLEDevice::deleteBond(addr);
    r = tryPairAndSubscribe(addr);
  }

  if (r == TryResult::Ok) {
    if (rxQueue) xQueueReset(rxQueue);
    dropped = false;
    userDisconnect = false;
    state = LinkState::Ready;
  } else if (r == TryResult::AuthFail) {
    vTaskDelay(pdMS_TO_TICKS(300));
    NimBLEDevice::deleteBond(addr);
    state = LinkState::AuthFailed;
  } else {
    state = LinkState::Failed;
  }
  connectBusy = false;
  vTaskDelete(nullptr);
}

// ---------- public API ----------
void ble_init() {
  rxQueue = xQueueCreate(64, sizeof(RxFrame));
  NimBLEDevice::init("TDeck-Connect");
  NimBLEDevice::setMTU(247);
  NimBLEDevice::setSecurityAuth(true, true, true);  // bond, MITM, secure connections
  NimBLEDevice::setSecurityIOCap(BLE_HS_IO_KEYBOARD_ONLY);
  NimBLEScan* scan = NimBLEDevice::getScan();
  scan->setScanCallbacks(&scanCB, false);
  scan->setActiveScan(true);  // node name lives in the scan response
  scan->setInterval(100);
  scan->setWindow(99);
}

void ble_start_scan(uint32_t ms) {
  if (connectBusy) return;
  {
    std::lock_guard<std::mutex> lk(scanMtx);
    found.clear();
  }
  NimBLEScan* scan = NimBLEDevice::getScan();
  if (scan->isScanning()) scan->stop();
  scan->clearResults();
  scan->start(ms, false, true);
}

bool ble_scanning() { return NimBLEDevice::getScan()->isScanning(); }

std::vector<FoundNode> ble_scan_results() {
  std::lock_guard<std::mutex> lk(scanMtx);
  return found;
}

void ble_connect_async(const std::string& addr, uint8_t addrType, uint32_t pin) {
  if (connectBusy) return;
  connectBusy = true;
  targetAddr = addr;
  targetType = addrType;
  connectPin = pin;
  userDisconnect = false;
  state = LinkState::Connecting;
  xTaskCreatePinnedToCore(connectTask, "bleconn", 8192, nullptr, 2, nullptr, 0);
}

void ble_disconnect() {
  userDisconnect = true;
  if (client && client->isConnected()) client->disconnect();
  state = LinkState::Idle;
}

LinkState ble_state() { return state; }

bool ble_take_dropped() {
  if (!dropped) return false;
  dropped = false;
  return true;
}

bool ble_send(const uint8_t* data, size_t len) {
  if (state != LinkState::Ready || !rxChr) return false;
  return rxChr->writeValue(data, len, true);
}

bool ble_recv(std::vector<uint8_t>& out) {
  if (!rxQueue) return false;
  RxFrame f;
  if (xQueueReceive(rxQueue, &f, 0) != pdTRUE) return false;
  out.assign(f.buf, f.buf + f.len);
  return true;
}

int ble_last_disconnect_reason() { return lastDiscReason; }
uint32_t ble_drop_count() { return dropCount; }

const char* ble_reason_text(int reason) {
  switch (reason & 0xFF) {  // NimBLE reports 0x200 + HCI reason code
    case 0x08: return "signal lost (timeout)";
    case 0x13: return "node closed the link";
    case 0x16: return "T-Deck closed the link";
    case 0x22: return "node stopped answering";
    case 0x3B: return "bad connection settings";
    case 0x3D: return "encryption failed";
    case 0x3E: return "could not connect";
    default: return "unknown";
  }
}
