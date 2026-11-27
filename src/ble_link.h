#pragma once
#include <Arduino.h>
#include <string>
#include <vector>

struct FoundNode {
  std::string name;
  std::string addr;
  uint8_t addrType;
  int rssi;
};

enum class LinkState : uint8_t {
  Idle,        // not connected
  Connecting,  // radio link being set up
  Pairing,     // exchanging PIN / encryption
  Ready,       // connected and subscribed
  AuthFailed,  // wrong PIN (or node forgot us)
  Failed       // could not reach node
};

void ble_init();

void ble_start_scan(uint32_t ms);
bool ble_scanning();
std::vector<FoundNode> ble_scan_results();

// Starts connecting in the background. Watch ble_state().
void ble_connect_async(const std::string& addr, uint8_t addrType, uint32_t pin);
void ble_disconnect();
LinkState ble_state();
// True once after the link drops unexpectedly.
bool ble_take_dropped();

bool ble_send(const uint8_t* data, size_t len);
bool ble_recv(std::vector<uint8_t>& out);

// Diagnostics for dropped links
int ble_last_disconnect_reason();
uint32_t ble_drop_count();
const char* ble_reason_text(int reason);
