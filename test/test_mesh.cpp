#include <deque>
#include <vector>
#include <cassert>
#include <openssl/aes.h>
#include "mesh_client.h"
#include "ble_link.h"
uint32_t fake_ms = 1000;
static std::deque<std::vector<uint8_t>> inbox;
static std::vector<std::vector<uint8_t>> sent;
void ble_init() {}
void ble_start_scan(uint32_t) {}
bool ble_scanning() { return false; }
std::vector<FoundNode> ble_scan_results() { return {}; }
void ble_connect_async(const std::string&, uint8_t, uint32_t) {}
void ble_disconnect() {}
LinkState ble_state() { return LinkState::Ready; }
bool ble_take_dropped() { return false; }
bool ble_send(const uint8_t* d, size_t n) { sent.emplace_back(d, d + n); return true; }
bool ble_recv(std::vector<uint8_t>& out) { if (inbox.empty()) return false; out = inbox.front(); inbox.pop_front(); return true; }
int ble_last_disconnect_reason() { return 0; }
uint32_t ble_drop_count() { return 0; }
const char* ble_reason_text(int) { return ""; }

static void put32(std::vector<uint8_t>& v, uint32_t x) { for (int i = 0; i < 4; i++) v.push_back(x >> (8 * i)); }
static uint8_t SECRET[16] = {0x8b,0x33,0x87,0xe9,0xc5,0xcd,0xea,0x6a,0xc9,0xe5,0xed,0xba,0xa1,0x15,0xcd,0x72};

// run the loop, answering whatever command was sent with the given reply builder
static void pump(int n = 20) { for (int i = 0; i < n; i++) { fake_ms += 10; mesh_loop(); } }
static uint8_t lastCmd() { return sent.empty() ? 0xFF : sent.back()[0]; }

int main2();
int main() {
  mesh_init();
  mesh_on_connected("AA:BB");
  pump(1);  // APP_START sent
  { std::vector<uint8_t> f(58, 0); f[0] = 5; const char* nm = "TDeckUser"; f.insert(f.end(), nm, nm + strlen(nm)); inbox.push_back(f); }
  pump(2);  // DEVICE_QUERY sent
  { std::vector<uint8_t> f(80, 0); f[0] = 13; f[1] = 8; f[3] = 8; inbox.push_back(f); }
  pump(2);  // GET_DEVICE_TIME
  { std::vector<uint8_t> f = {9}; put32(f, 1764200000); inbox.push_back(f); }
  pump(2);  // GET_CONTACTS
  { std::vector<uint8_t> f = {2}; put32(f, 3); inbox.push_back(f);
    for (int i = 0; i < 3; i++) { std::vector<uint8_t> c(148, 0); c[0] = 3; c[1] = i + 1; c[33] = 1; c[35] = 0xFF; snprintf((char*)&c[100], 32, "Person%d", i); inbox.push_back(c); }
    std::vector<uint8_t> e = {4}; put32(e, 5); inbox.push_back(e); }
  pump(5);
  // answer the remaining setup commands generically until channel requests appear
  for (int k = 0; k < 20; k++) {
    uint8_t c = lastCmd();
    if (c == 31) {  // GET_CHANNEL
      uint8_t idx = sent.back()[1];
      std::vector<uint8_t> f(50, 0); f[0] = 18; f[1] = idx;
      if (idx == 0) { strcpy((char*)&f[2], "Public"); memcpy(&f[34], SECRET, 16); }
      else { std::vector<uint8_t> err = {1, 2}; inbox.push_back(err); pump(2); continue; }
      inbox.push_back(f);
    } else if (c == 10) { inbox.push_back({10}); }
    else if (c == 20) { std::vector<uint8_t> f = {12, 0x10, 0x10}; inbox.push_back(f); }
    else inbox.push_back({0});
    pump(2);
  }
  printf("contacts=%zu loaded=%d\n", mesh_contacts().size(), mesh_loaded());

  // ---- receive a channel message
  inbox.push_back({0x83});  // MSG_WAITING
  pump(2);
  printf("after waiting, last cmd=%d\n", lastCmd());
  { std::vector<uint8_t> f = {17, 0x10, 0, 0, 0, 2, 0}; put32(f, 1764200100); const char* t = "Bob: hello there"; f.insert(f.end(), t, t + strlen(t)); inbox.push_back(f); }
  pump(3);
  inbox.push_back({10});
  pump(3);
  auto& cv = mesh_conv(mesh_channel_key(0));
  printf("public msgs=%zu first='%s' from='%s' hops=%d\n", cv.msgs.size(), cv.msgs.empty() ? "" : cv.msgs[0].text.c_str(), cv.msgs.empty() ? "" : cv.msgs[0].from.c_str(), cv.msgs.empty() ? 0 : cv.msgs[0].hops);

  // ---- send a channel message
  mesh_send_channel(0, "hi all");
  pump(2);
  printf("sent cmd=%d\n", lastCmd());
  inbox.push_back({0});  // OK
  pump(3);
  // build a real GRP_TXT packet as a repeater would rebroadcast it
  uint32_t ts = cv.msgs.back().ts;
  uint8_t plain[32] = {0};
  memcpy(plain, &ts, 4); plain[4] = 0; snprintf((char*)plain + 5, 27, "TDeckUser: hi all");
  AES_KEY k; AES_set_encrypt_key(SECRET, 128, &k);
  uint8_t ct[32]; AES_encrypt(plain, ct, &k); AES_encrypt(plain + 16, ct + 16, &k);
  for (int r = 0; r < 3; r++) {
    std::vector<uint8_t> f = {0x88, 20, (uint8_t)-90};
    f.push_back((0x05 << 2) | 0x01);  // flood GRP_TXT
    f.push_back(r + 1);               // path len
    for (int p = 0; p <= r; p++) f.push_back(0x10 + p);
    f.push_back(0x11); f.push_back(0xAA); f.push_back(0xBB);  // channel hash + MAC
    f.insert(f.end(), ct, ct + 32);
    inbox.push_back(f);
  }
  // also a short/garbage raw packet
  inbox.push_back({0x88, 1, 2, 0x15});
  inbox.push_back({0x88, 1, 2, 0x15, 0xFF});
  pump(5);
  printf("status=%d repeats=%zu\n", cv.msgs.back().status, cv.msgs.back().repeats.size());
  // many messages to exercise the 150 cap
  for (int i = 0; i < 400; i++) { mesh_send_channel(0, "x"); inbox.push_back({0}); pump(2); }
  printf("msgs capped=%zu\n", cv.msgs.size());
  puts("DONE");
  main2();
}
// second connection: cache should load instantly and request only changes
int main2() {
  sent.clear(); inbox.clear();
  mesh_on_connected("AA:BB");
  printf("cached contacts=%zu loaded=%d\n", mesh_contacts().size(), mesh_loaded());
  for (int k = 0; k < 6; k++) { pump(1); if (!sent.empty() && sent.back()[0] == 4) break; inbox.push_back({0}); pump(1);}
  for (auto& c : sent) if (c[0] == 4) printf("GET_CONTACTS len=%zu (5 = only changes)\n", c.size());
  return 0;
}
