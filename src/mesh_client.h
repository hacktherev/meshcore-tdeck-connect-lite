#pragma once
#include <Arduino.h>
#include <deque>
#include <string>
#include <vector>
#include "protocol.h"

struct Contact {
  uint8_t pub[PUB_KEY_SIZE];
  uint8_t type;
  uint8_t flags;
  uint8_t pathLen;  // 0xFF = unknown (will flood)
  uint8_t path[MAX_PATH_SIZE];
  char name[33];
  uint32_t lastAdvert;
  int32_t lat, lon;
  uint32_t lastmod;

  bool fav() const { return flags & 0x01; }
  int hops() const { return pathLen == OUT_PATH_UNKNOWN ? -1 : (pathLen & 63); }
};

enum MsgStatus : uint8_t { MS_NONE, MS_SENDING, MS_SENT, MS_DELIVERED, MS_FAILED };

struct ChatMsg {
  uint32_t id;
  uint32_t ts;
  bool out;
  uint8_t status;
  int8_t hops;  // -1 = direct route / unknown
  uint32_t ack;
  uint32_t ackDeadline;
  uint32_t sentMs;       // when the node accepted it
  uint32_t deliveredMs;  // round trip for DMs (0 = unknown)
  uint8_t chIdx;         // channel messages: which channel
  std::vector<uint32_t> repeats;  // channel messages: distinct paths we heard it repeated on
  std::string from;
  std::string text;
};

struct Conversation {
  std::deque<ChatMsg> msgs;
  int unread = 0;
  uint32_t lastTs = 0;
};

struct ChannelInfo {
  bool used = false;
  char name[33] = {0};
  uint8_t secret[16] = {0};
};

enum class PingPhase : uint8_t { Idle, LoggingIn, WaitingStatus, Done, Failed };

struct PingState {
  PingPhase phase = PingPhase::Idle;
  uint8_t prefix[6] = {0};
  uint32_t startMs = 0;
  uint32_t statusSentMs = 0;
  uint32_t rttMs = 0;
  uint16_t battMv = 0;
  uint32_t uptimeSecs = 0;
  float snr = 0;
  int16_t noise = 0;
  std::string error;
};

enum class LoginPhase : uint8_t { None, Pending, Ok, Failed };

struct SelfInfo {
  char name[33] = {0};
  uint8_t pub[PUB_KEY_SIZE] = {0};
};

struct DeviceInfo {
  uint8_t fwVer = 0;
  uint8_t maxChannels = 8;
  char model[41] = {0};
  char version[21] = {0};
};

// ---- lifecycle ----
void mesh_init();  // call once at boot (mounts flash storage)
void mesh_on_connected(const std::string& nodeKey);
void mesh_on_disconnected();
void mesh_loop();
bool mesh_dirty();  // true once per change, for the UI to redraw
bool mesh_loaded();  // contacts available (from cache or node)
// true while the full contact list is downloading
bool mesh_contacts_progress(uint32_t& got, uint32_t& total);

// ---- data ----
const std::vector<Contact>& mesh_contacts();
const Contact* mesh_find_contact(const uint8_t* pub, int prefixLen);
const ChannelInfo* mesh_channels();
int mesh_max_channels();
const std::vector<Contact>& mesh_heard();
const SelfInfo& mesh_self();
const DeviceInfo& mesh_device();
uint16_t mesh_node_batt_mv();
uint32_t mesh_now();  // node clock (seconds since epoch)

std::string mesh_conv_key(const uint8_t* pub);
std::string mesh_channel_key(uint8_t idx);
Conversation& mesh_conv(const std::string& key);
int mesh_unread(const std::string& key);
void mesh_set_open_conv(const std::string& key);  // "" when no chat is open

// ---- actions ----
void mesh_send_dm(const Contact& c, const std::string& text);
void mesh_send_channel(uint8_t idx, const std::string& text);
void mesh_set_favorite(const Contact& c, bool fav);
void mesh_remove_contact(const Contact& c);
void mesh_reset_path(const Contact& c);
void mesh_add_heard(const Contact& c);
void mesh_send_advert(bool flood);
void mesh_refresh_contacts();

void mesh_login(const Contact& c, const std::string& password);
LoginPhase mesh_login_phase(const uint8_t* pub);

void mesh_ping(const Contact& c, const std::string& password);
const PingState& mesh_ping_state();
