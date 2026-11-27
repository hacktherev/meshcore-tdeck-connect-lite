#include "mesh_client.h"
#include <map>
#include "mbedtls/aes.h"
#include <algorithm>
#include <LittleFS.h>
#include "ble_link.h"

// ------------------------------------------------------------------
// State
// ------------------------------------------------------------------
static std::vector<Contact> contacts;
static std::vector<Contact> contactsBuild;
static std::vector<Contact> heard;  // adverts from nodes not (yet) in contacts
static ChannelInfo channels[40];
static int maxChannels = 8;
static std::map<std::string, Conversation> convs;
static std::map<std::string, LoginPhase> logins;
static SelfInfo selfInfo;
static DeviceInfo devInfo;
static uint16_t nodeBattMv = 0;
static PingState ping;
static std::string openConv;

static bool dirty = true;
static bool loadedContacts = false;
static bool loadedChannels = false;
static uint32_t timeBase = 0;  // node clock at timeBaseMs
static uint32_t timeBaseMs = 0;
static uint32_t nextMsgId = 1;
static uint32_t contactsRefreshAt = 0;
static uint32_t lastSyncPoll = 0;
static uint32_t lastBattPoll = 0;
static bool syncActive = false;
static uint32_t contactsSince = 0;      // newest lastmod seen; used for quick refreshes
static bool contactsIncremental = false;  // current fetch is a "since" fetch
static uint32_t contactsTotal = 0, contactsGot = 0;
static bool contactsFetching = false;
static std::string cacheKey;
static bool fullLoadDone = false;  // which node the contact cache belongs to

// ------------------------------------------------------------------
// Command queue: the node handles one command at a time
// ------------------------------------------------------------------
enum CmdKind : uint8_t {
  CK_GENERIC, CK_CONTACTS, CK_SYNC, CK_SEND_DM, CK_SEND_CH, CK_LOGIN, CK_STATUS,
  CK_ADD, CK_REMOVE, CK_CHANNEL, CK_DEVICE_QUERY
};

struct PendingCmd {
  std::vector<uint8_t> data;
  CmdKind kind = CK_GENERIC;
  std::string conv;
  uint32_t msgId = 0;
  uint8_t pub[PUB_KEY_SIZE] = {0};
};

static std::deque<PendingCmd> queue;
static bool inFlight = false;
static PendingCmd cur;
static uint32_t curSentMs = 0;
static const uint32_t CMD_TIMEOUT_MS = 6000;

static void enqueue(PendingCmd c) { queue.push_back(std::move(c)); }

static void enqueueSimple(std::initializer_list<uint8_t> bytes, CmdKind kind = CK_GENERIC) {
  PendingCmd c;
  c.data.assign(bytes.begin(), bytes.end());
  c.kind = kind;
  enqueue(std::move(c));
}

static bool queued(CmdKind kind) {
  if (inFlight && cur.kind == kind) return true;
  for (auto& c : queue)
    if (c.kind == kind) return true;
  return false;
}

static void put32(std::vector<uint8_t>& v, uint32_t x) {
  for (int i = 0; i < 4; i++) v.push_back((x >> (8 * i)) & 0xFF);
}
static uint32_t get32(const uint8_t* p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static uint16_t get16(const uint8_t* p) { return (uint16_t)p[0] | ((uint16_t)p[1] << 8); }

// ------------------------------------------------------------------
// Helpers
// ------------------------------------------------------------------
static std::string hexPrefix(const uint8_t* p, int n) {
  static const char* hx = "0123456789abcdef";
  std::string s;
  for (int i = 0; i < n; i++) {
    s += hx[p[i] >> 4];
    s += hx[p[i] & 15];
  }
  return s;
}

std::string mesh_conv_key(const uint8_t* pub) { return "k" + hexPrefix(pub, 6); }
std::string mesh_channel_key(uint8_t idx) { return "#" + std::to_string(idx); }

Conversation& mesh_conv(const std::string& key) { return convs[key]; }

int mesh_unread(const std::string& key) {
  auto it = convs.find(key);
  return it == convs.end() ? 0 : it->second.unread;
}

void mesh_set_open_conv(const std::string& key) {
  openConv = key;
  if (!key.empty()) {
    auto it = convs.find(key);
    if (it != convs.end() && it->second.unread) {
      it->second.unread = 0;
      dirty = true;
    }
  }
}

uint32_t mesh_now() {
  if (timeBase == 0) return millis() / 1000;
  return timeBase + (millis() - timeBaseMs) / 1000;
}

static ChatMsg* findMsg(const std::string& conv, uint32_t id) {
  auto it = convs.find(conv);
  if (it == convs.end()) return nullptr;
  for (auto& m : it->second.msgs)
    if (m.id == id) return &m;
  return nullptr;
}

static ChatMsg newMsg() {
  ChatMsg m;
  m.id = nextMsgId++;
  m.ts = 0;
  m.out = false;
  m.status = MS_NONE;
  m.hops = -1;
  m.ack = 0;
  m.ackDeadline = 0;
  m.sentMs = 0;
  m.deliveredMs = 0;
  m.chIdx = 0;
  return m;
}

static void addMsg(const std::string& key, ChatMsg m) {
  Conversation& c = convs[key];
  c.msgs.push_back(std::move(m));
  while (c.msgs.size() > 150) c.msgs.pop_front();
  c.lastTs = c.msgs.back().ts;
  if (!c.msgs.back().out && key != openConv) c.unread++;
  dirty = true;
}

static bool parseContact(const uint8_t* f, size_t len, Contact& c) {
  // code, pub[32], type, flags, path_len, path[64], name[32], last_advert, lat, lon, lastmod
  if (len < 1 + 32 + 3 + 64 + 32 + 4) return false;
  int i = 1;
  memcpy(c.pub, f + i, 32); i += 32;
  c.type = f[i++];
  c.flags = f[i++];
  c.pathLen = f[i++];
  memcpy(c.path, f + i, 64); i += 64;
  memcpy(c.name, f + i, 32); c.name[32] = 0; i += 32;
  c.lastAdvert = get32(f + i); i += 4;
  c.lat = len >= (size_t)i + 4 ? (int32_t)get32(f + i) : 0; i += 4;
  c.lon = len >= (size_t)i + 4 ? (int32_t)get32(f + i) : 0; i += 4;
  c.lastmod = len >= (size_t)i + 4 ? get32(f + i) : 0;
  return true;
}

static std::vector<uint8_t> contactFrame(const Contact& c) {
  std::vector<uint8_t> v;
  v.push_back(CMD_ADD_UPDATE_CONTACT);
  v.insert(v.end(), c.pub, c.pub + 32);
  v.push_back(c.type);
  v.push_back(c.flags);
  v.push_back(c.pathLen);
  v.insert(v.end(), c.path, c.path + 64);
  uint8_t name[32] = {0};
  strncpy((char*)name, c.name, 32);
  v.insert(v.end(), name, name + 32);
  put32(v, c.lastAdvert);
  put32(v, (uint32_t)c.lat);
  put32(v, (uint32_t)c.lon);
  return v;
}

static Contact* findContactMut(const uint8_t* pub, int n) {
  for (auto& c : contacts)
    if (memcmp(c.pub, pub, n) == 0) return &c;
  return nullptr;
}

const Contact* mesh_find_contact(const uint8_t* pub, int n) { return findContactMut(pub, n); }

static void pruneHeard() {
  for (size_t i = 0; i < heard.size();) {
    if (findContactMut(heard[i].pub, 32)) heard.erase(heard.begin() + i);
    else i++;
  }
}

static void cacheSave();
static void mergeContact(const Contact& c);

static void scheduleContactsRefresh(uint32_t delayMs) {
  uint32_t at = millis() + delayMs;
  if (contactsRefreshAt == 0 || at < contactsRefreshAt) contactsRefreshAt = at ? at : 1;
}

static void queueSync() {
  if (syncActive) return;
  syncActive = true;
  enqueueSimple({CMD_SYNC_NEXT_MESSAGE}, CK_SYNC);
}

// ------------------------------------------------------------------
// Incoming messages
// ------------------------------------------------------------------
static void handleContactMsg(const uint8_t* f, size_t len, bool v3) {
  size_t o = v3 ? 4 : 1;
  if (len < o + 6 + 2 + 4) return;
  const uint8_t* prefix = f + o;
  uint8_t pathLen = f[o + 6];
  uint8_t txtType = f[o + 7];
  uint32_t ts = get32(f + o + 8);
  size_t t = o + 12;
  const uint8_t* author = nullptr;
  if (txtType == TXT_TYPE_SIGNED_PLAIN) {
    if (len < t + 4) return;
    author = f + t;  // room posts: first 4 bytes of the original author's key
    t += 4;
  }
  ChatMsg m = newMsg();
  m.ts = ts;
  m.out = false;
  m.status = MS_NONE;
  m.hops = pathLen == 0xFF ? -1 : (pathLen & 63);
  m.ack = 0;
  m.ackDeadline = 0;
  m.text.assign((const char*)f + t, len - t);

  const Contact* from = findContactMut(prefix, 6);
  if (author) {
    if (memcmp(author, selfInfo.pub, 4) == 0) {
      m.from = selfInfo.name;
      m.out = true;
      m.status = MS_DELIVERED;
    } else {
      const Contact* a = findContactMut(author, 4);
      m.from = a ? a->name : hexPrefix(author, 4);
    }
  } else {
    m.from = from ? from->name : hexPrefix(prefix, 6);
  }
  addMsg("k" + hexPrefix(prefix, 6), std::move(m));
}

static void handleChannelMsg(const uint8_t* f, size_t len, bool v3) {
  size_t o = v3 ? 4 : 1;
  if (len < o + 7) return;
  uint8_t idx = f[o];
  uint8_t pathLen = f[o + 1];
  uint32_t ts = get32(f + o + 3);
  std::string body((const char*)f + o + 7, len - (o + 7));
  ChatMsg m = newMsg();
  m.ts = ts;
  m.out = false;
  m.status = MS_NONE;
  m.hops = pathLen == 0xFF ? -1 : (pathLen & 63);
  m.ack = 0;
  m.ackDeadline = 0;
  size_t colon = body.find(": ");
  if (colon != std::string::npos && colon < 33) {
    m.from = body.substr(0, colon);
    m.text = body.substr(colon + 2);
  } else {
    m.text = body;
  }
  addMsg(mesh_channel_key(idx), std::move(m));
}

// ------------------------------------------------------------------
// Responses to the command in flight
// ------------------------------------------------------------------
static void handleResponse(const std::vector<uint8_t>& fr) {
  const uint8_t* f = fr.data();
  size_t len = fr.size();
  uint8_t code = f[0];
  bool finished = true;

  switch (code) {
    case RESP_CODE_OK:
      if (cur.kind == CK_SEND_CH) {
        if (ChatMsg* m = findMsg(cur.conv, cur.msgId)) {
          m->status = MS_SENT;
          m->sentMs = millis();
        }
      } else if (cur.kind == CK_ADD) {
        scheduleContactsRefresh(0);
      } else if (cur.kind == CK_REMOVE) {
        for (size_t i = 0; i < contacts.size(); i++)
          if (memcmp(contacts[i].pub, cur.pub, 32) == 0) {
            contacts.erase(contacts.begin() + i);
            break;
          }
      }
      break;

    case RESP_CODE_ERR:
      if (cur.kind == CK_SEND_CH || cur.kind == CK_SEND_DM) {
        if (ChatMsg* m = findMsg(cur.conv, cur.msgId)) m->status = MS_FAILED;
      } else if (cur.kind == CK_LOGIN) {
        logins[hexPrefix(cur.pub, 6)] = LoginPhase::Failed;
        if (ping.phase == PingPhase::LoggingIn && memcmp(ping.prefix, cur.pub, 6) == 0) {
          ping.phase = PingPhase::Failed;
          ping.error = "Node could not send";
        }
      } else if (cur.kind == CK_STATUS) {
        if (ping.phase == PingPhase::WaitingStatus) {
          ping.phase = PingPhase::Failed;
          ping.error = "Node could not send";
        }
      } else if (cur.kind == CK_CHANNEL) {
        // empty slot
      } else if (cur.kind == CK_SYNC) {
        syncActive = false;
      } else if (cur.kind == CK_CONTACTS) {
        contactsFetching = false;
        scheduleContactsRefresh(1500);  // iterator busy, try again
      }
      break;

    case RESP_CODE_CONTACTS_START:
      contactsBuild.clear();
      contactsTotal = len >= 5 ? get32(f + 1) : 0;
      contactsGot = 0;
      contactsFetching = true;
      finished = false;
      break;

    case RESP_CODE_CONTACT: {
      Contact c;
      if (parseContact(f, len, c)) {
        if (contactsIncremental) mergeContact(c);
        else contactsBuild.push_back(c);
        if (c.lastmod > contactsSince) contactsSince = c.lastmod;
      }
      contactsGot++;
      finished = false;
      // redraw now and then to show progress, not on every contact
      if (contactsGot % 25 == 0) dirty = true;
      return;
    }

    case RESP_CODE_END_OF_CONTACTS:
      if (!contactsIncremental) contacts.swap(contactsBuild);
      contactsBuild.clear();
      if (len >= 5 && get32(f + 1) > contactsSince) contactsSince = get32(f + 1);
      contactsFetching = false;
      loadedContacts = true;
      fullLoadDone = true;
      pruneHeard();
      cacheSave();
      break;

    case RESP_CODE_SELF_INFO:
      if (len >= 36) memcpy(selfInfo.pub, f + 4, 32);
      if (len > 58) {
        size_t n = len - 58;
        if (n > 32) n = 32;
        memcpy(selfInfo.name, f + 58, n);
        selfInfo.name[n] = 0;
      }
      break;

    case RESP_CODE_SENT:
      if (cur.kind == CK_SEND_DM && len >= 10) {
        if (ChatMsg* m = findMsg(cur.conv, cur.msgId)) {
          m->status = MS_SENT;
          m->sentMs = millis();
          m->ack = get32(f + 2);
          uint32_t est = get32(f + 6);
          m->ackDeadline = millis() + (est ? est * 2 : 20000) + 5000;
        }
      } else if (cur.kind == CK_LOGIN) {
        // wait for LOGIN_SUCCESS / LOGIN_FAIL push
      } else if (cur.kind == CK_STATUS) {
        ping.statusSentMs = millis();
      }
      break;

    case RESP_CODE_CONTACT_MSG_RECV:
    case RESP_CODE_CONTACT_MSG_RECV_V3:
      handleContactMsg(f, len, code == RESP_CODE_CONTACT_MSG_RECV_V3);
      if (cur.kind == CK_SYNC) { syncActive = false; queueSync(); }
      break;

    case RESP_CODE_CHANNEL_MSG_RECV:
    case RESP_CODE_CHANNEL_MSG_RECV_V3:
      handleChannelMsg(f, len, code == RESP_CODE_CHANNEL_MSG_RECV_V3);
      if (cur.kind == CK_SYNC) { syncActive = false; queueSync(); }
      break;

    case RESP_CODE_CHANNEL_DATA_RECV:  // binary datagrams: not shown in this app
      if (cur.kind == CK_SYNC) { syncActive = false; queueSync(); }
      break;

    case RESP_CODE_NO_MORE_MESSAGES:
      syncActive = false;
      break;

    case RESP_CODE_CURR_TIME:
      if (len >= 5) {
        timeBase = get32(f + 1);
        timeBaseMs = millis();
      }
      break;

    case RESP_CODE_BATT_AND_STORAGE:
      if (len >= 3) nodeBattMv = get16(f + 1);
      break;

    case RESP_CODE_DEVICE_INFO:
      if (len >= 4) {
        devInfo.fwVer = f[1];
        if (f[1] >= 3 && f[3] > 0) devInfo.maxChannels = f[3];
      }
      if (len >= 60) { memcpy(devInfo.model, f + 20, 40); devInfo.model[40] = 0; }
      if (len >= 80) { memcpy(devInfo.version, f + 60, 20); devInfo.version[20] = 0; }
      maxChannels = devInfo.maxChannels > 40 ? 40 : devInfo.maxChannels;
      for (int i = 0; i < maxChannels; i++) {
        PendingCmd c;
        c.data = {CMD_GET_CHANNEL, (uint8_t)i};
        c.kind = CK_CHANNEL;
        enqueue(std::move(c));
      }
      break;

    case RESP_CODE_CHANNEL_INFO:
      if (len >= 34 && f[1] < 40) {
        ChannelInfo& ch = channels[f[1]];
        memcpy(ch.name, f + 2, 32);
        ch.name[32] = 0;
        bool zeroSecret = true;
        for (size_t i = 34; i < 50 && i < len; i++) {
          if (f[i]) zeroSecret = false;
          ch.secret[i - 34] = f[i];
        }
        ch.used = ch.name[0] != 0 && !zeroSecret;
        if (f[1] + 1 >= maxChannels) loadedChannels = true;
      }
      break;

    default:
      break;
  }

  if (cur.kind == CK_CHANNEL && code == RESP_CODE_ERR && cur.data.size() > 1 && cur.data[1] + 1 >= maxChannels)
    loadedChannels = true;

  if (finished) inFlight = false;
  dirty = true;
}

// ------------------------------------------------------------------
// Contact cache on flash, one file per node, so the list shows instantly
// ------------------------------------------------------------------
static const uint32_t CACHE_MAGIC = 0x4D434331;  // "MCC1"
static bool fsReady = false;

static std::string cachePath() {
  uint32_t h = 2166136261u;
  for (char c : cacheKey) h = (h ^ (uint8_t)c) * 16777619u;
  char b[24];
  snprintf(b, sizeof(b), "/c%08lx.bin", (unsigned long)h);
  return b;
}

static void cacheLoad() {
  if (!fsReady || cacheKey.empty()) return;
  File f = LittleFS.open(cachePath().c_str(), "r");
  if (!f) return;
  uint32_t hdr[3];
  if (f.read((uint8_t*)hdr, sizeof(hdr)) == sizeof(hdr) && hdr[0] == CACHE_MAGIC && hdr[2] == sizeof(Contact) &&
      hdr[1] < 2000) {
    std::vector<Contact> v(hdr[1]);
    size_t want = hdr[1] * sizeof(Contact);
    if (want == 0 || f.read((uint8_t*)v.data(), want) == want) {
      contacts.swap(v);
      loadedContacts = true;
    }
  }
  f.close();
}

static void cacheSave() {
  if (!fsReady || cacheKey.empty()) return;
  File f = LittleFS.open(cachePath().c_str(), "w");
  if (!f) return;
  uint32_t hdr[3] = {CACHE_MAGIC, (uint32_t)contacts.size(), (uint32_t)sizeof(Contact)};
  f.write((const uint8_t*)hdr, sizeof(hdr));
  if (!contacts.empty()) f.write((const uint8_t*)contacts.data(), contacts.size() * sizeof(Contact));
  f.close();
}

static void mergeContact(const Contact& c) {
  for (auto& x : contacts)
    if (memcmp(x.pub, c.pub, 32) == 0) {
      x = c;
      return;
    }
  contacts.push_back(c);
}

// ------------------------------------------------------------------
// "Heard repeats": the node forwards every raw packet it hears. When a repeater
// re-broadcasts one of our channel messages we see it here. We decrypt the first
// block with the channel key and match the timestamp we sent.
// ------------------------------------------------------------------
static void handleRawRx(const uint8_t* raw, size_t len) {
  if (len < 2) return;
  uint8_t header = raw[0];
  uint8_t route = header & 0x03;
  uint8_t ptype = (header >> 2) & 0x0F;
  if (ptype != 0x05) return;  // GRP_TXT only
  size_t i = 1;
  if (route == 0x00 || route == 0x03) i += 4;  // transport codes
  if (i >= len) return;
  uint8_t pathLen = raw[i++];
  size_t pathBytes = (size_t)(pathLen & 63) * ((pathLen >> 6) + 1);
  if (pathBytes > 64 || i + pathBytes >= len) return;
  const uint8_t* path = raw + i;
  i += pathBytes;
  // payload: channel hash(1), MAC(2), ciphertext
  if (len < i + 3 + 16) return;
  const uint8_t* cipher = raw + i + 3;

  uint32_t now = millis();
  for (auto& kv : convs) {
    if (kv.first.empty() || kv.first[0] != '#') continue;
    for (auto& m : kv.second.msgs) {
      if (!m.out || m.status != MS_SENT || now - m.sentMs > 120000) continue;
      const ChannelInfo& ch = channels[m.chIdx];
      uint8_t aesKey[16], in[16], plain[16];
      memcpy(aesKey, ch.secret, 16);
      memcpy(in, cipher, 16);
      mbedtls_aes_context aes;
      mbedtls_aes_init(&aes);
      bool ok = mbedtls_aes_setkey_dec(&aes, aesKey, 128) == 0 &&
                mbedtls_aes_crypt_ecb(&aes, MBEDTLS_AES_DECRYPT, in, plain) == 0;
      mbedtls_aes_free(&aes);
      if (!ok) return;
      if (get32(plain) != m.ts || plain[4] != 0) continue;
      // bytes 5.. start with "<our name>: "
      std::string pre = std::string(selfInfo.name) + ": ";
      size_t cmp = std::min(pre.size(), (size_t)11);
      if (memcmp(plain + 5, pre.data(), cmp) != 0) continue;
      // distinct paths = distinct repeats
      uint32_t key = 2166136261u ^ pathLen;
      for (size_t k = 0; k < pathBytes; k++) key = (key ^ path[k]) * 16777619u;
      if (std::find(m.repeats.begin(), m.repeats.end(), key) == m.repeats.end()) {
        m.repeats.push_back(key);
        dirty = true;
      }
      return;
    }
  }
}

// ------------------------------------------------------------------
// Pushes (unsolicited)
// ------------------------------------------------------------------
static void handlePush(const std::vector<uint8_t>& fr) {
  const uint8_t* f = fr.data();
  size_t len = fr.size();
  switch (f[0]) {
    case PUSH_CODE_MSG_WAITING:
      queueSync();
      break;

    case PUSH_CODE_ADVERT:
    case PUSH_CODE_PATH_UPDATED:
      scheduleContactsRefresh(3000);
      break;

    case PUSH_CODE_NEW_ADVERT: {
      Contact c;
      if (parseContact(f, len, c)) {
        bool replaced = false;
        for (auto& h : heard)
          if (memcmp(h.pub, c.pub, 32) == 0) { h = c; replaced = true; }
        if (!replaced) heard.push_back(c);
        if (heard.size() > 40) heard.erase(heard.begin());
        // if the node auto-added it, the refresh will move it into contacts
        scheduleContactsRefresh(2000);
        dirty = true;
      }
      break;
    }

    case PUSH_CODE_SEND_CONFIRMED:
      if (len >= 5) {
        uint32_t ack = get32(f + 1);
        for (auto& kv : convs)
          for (auto& m : kv.second.msgs)
            if (m.out && m.ack == ack && m.status != MS_DELIVERED) {
              m.status = MS_DELIVERED;
              m.deliveredMs = m.sentMs ? millis() - m.sentMs : 0;
              dirty = true;
            }
      }
      break;

    case PUSH_CODE_LOGIN_SUCCESS:
    case PUSH_CODE_LOGIN_FAIL:
      if (len >= 8) {
        bool ok = f[0] == PUSH_CODE_LOGIN_SUCCESS;
        logins[hexPrefix(f + 2, 6)] = ok ? LoginPhase::Ok : LoginPhase::Failed;
        if (ping.phase == PingPhase::LoggingIn && memcmp(ping.prefix, f + 2, 6) == 0) {
          if (ok) {
            const Contact* c = findContactMut(f + 2, 6);
            if (c) {
              PendingCmd cmd;
              cmd.data.push_back(CMD_SEND_STATUS_REQ);
              cmd.data.insert(cmd.data.end(), c->pub, c->pub + 32);
              cmd.kind = CK_STATUS;
              memcpy(cmd.pub, c->pub, 32);
              enqueue(std::move(cmd));
              ping.phase = PingPhase::WaitingStatus;
              ping.statusSentMs = millis();
            }
          } else {
            ping.phase = PingPhase::Failed;
            ping.error = "Wrong password";
          }
        }
        dirty = true;
      }
      break;

    case PUSH_CODE_STATUS_RESPONSE:
      if (len >= 8 && ping.phase == PingPhase::WaitingStatus && memcmp(ping.prefix, f + 2, 6) == 0) {
        const uint8_t* s = f + 8;
        size_t n = len - 8;
        ping.rttMs = millis() - ping.statusSentMs;
        if (n >= 2) ping.battMv = get16(s);
        if (n >= 6) ping.noise = (int16_t)get16(s + 4);
        if (n >= 24) ping.uptimeSecs = get32(s + 20);
        if (n >= 44) ping.snr = (int16_t)get16(s + 42) / 4.0f;
        ping.phase = PingPhase::Done;
        dirty = true;
      }
      break;

    case PUSH_CODE_CONTACT_DELETED:
      if (len >= 33) {
        for (size_t i = 0; i < contacts.size(); i++)
          if (memcmp(contacts[i].pub, f + 1, 32) == 0) {
            contacts.erase(contacts.begin() + i);
            dirty = true;
            break;
          }
      }
      break;

    case PUSH_CODE_LOG_RX_DATA:
      handleRawRx(f + 3, len > 3 ? len - 3 : 0);
      break;

    default:
      break;
  }
}

// ------------------------------------------------------------------
// Lifecycle
// ------------------------------------------------------------------
void mesh_init() { fsReady = LittleFS.begin(true); }

void mesh_on_connected(const std::string& nodeKey) {
  queue.clear();
  inFlight = false;
  syncActive = false;
  loadedContacts = false;
  loadedChannels = false;
  contacts.clear();
  contactsSince = 0;
  contactsIncremental = false;
  contactsFetching = false;
  fullLoadDone = false;
  cacheKey = nodeKey;
  cacheLoad();  // show the last known list straight away; the node's list replaces it
  heard.clear();
  logins.clear();
  for (auto& ch : channels) ch = ChannelInfo();
  ping = PingState();
  contactsRefreshAt = 0;

  PendingCmd start;
  start.data = {CMD_APP_START, 1, 0, 0, 0, 0, 0, 0};
  const char* app = "TDeckLite";
  start.data.insert(start.data.end(), app, app + strlen(app));
  enqueue(std::move(start));
  enqueueSimple({CMD_DEVICE_QUERY, 3}, CK_DEVICE_QUERY);  // ask for v3 message frames
  enqueueSimple({CMD_GET_DEVICE_TIME});
  {
    // With a saved list, only ask for contacts changed since then (seconds instead of a minute)
    PendingCmd c;
    c.kind = CK_CONTACTS;
    c.data.push_back(CMD_GET_CONTACTS);
    if (loadedContacts) {
      for (auto& x : contacts)
        if (x.lastmod > contactsSince) contactsSince = x.lastmod;
      put32(c.data, contactsSince);
      fullLoadDone = true;
    }
    enqueue(std::move(c));
  }
  enqueueSimple({CMD_GET_BATT_AND_STORAGE});
  queueSync();
  lastSyncPoll = lastBattPoll = millis();
  dirty = true;
}

void mesh_on_disconnected() {
  queue.clear();
  inFlight = false;
  syncActive = false;
  dirty = true;
}

void mesh_loop() {
  std::vector<uint8_t> fr;
  int n = 0;
  while (n++ < 48 && ble_recv(fr)) {
    if (fr.empty()) continue;
    if (fr[0] >= 0x80) handlePush(fr);
    else if (inFlight) {
      curSentMs = millis();  // timeout counts from the last reply, so long lists don't time out
      handleResponse(fr);
    }
    // a response with nothing in flight is stale; ignore
  }

  if (ble_state() != LinkState::Ready) return;
  uint32_t now = millis();

  if (inFlight && now - curSentMs > CMD_TIMEOUT_MS) {
    if (cur.kind == CK_SEND_DM || cur.kind == CK_SEND_CH) {
      if (ChatMsg* m = findMsg(cur.conv, cur.msgId)) m->status = MS_FAILED;
    } else if (cur.kind == CK_SYNC) {
      syncActive = false;
    } else if (cur.kind == CK_CONTACTS) {
      contactsFetching = false;
      scheduleContactsRefresh(5000);
    }
    inFlight = false;
    dirty = true;
  }

  if (contactsRefreshAt && (int32_t)(now - contactsRefreshAt) >= 0 && !queued(CK_CONTACTS)) {
    contactsRefreshAt = 0;
    PendingCmd c;
    c.kind = CK_CONTACTS;
    c.data.push_back(CMD_GET_CONTACTS);
    if (fullLoadDone) put32(c.data, contactsSince);
    enqueue(std::move(c));
  }

  if (now - lastSyncPoll > 30000) {  // fallback poll in case a push was missed
    lastSyncPoll = now;
    queueSync();
  }
  if (now - lastBattPoll > 60000) {
    lastBattPoll = now;
    enqueueSimple({CMD_GET_BATT_AND_STORAGE});
  }

  // delivery timeouts
  for (auto& kv : convs)
    for (auto& m : kv.second.msgs)
      if (m.out && m.status == MS_SENT && m.ackDeadline && (int32_t)(now - m.ackDeadline) > 0) {
        m.ackDeadline = 0;  // stays "sent", just stop waiting
        dirty = true;
      }

  if (ping.phase == PingPhase::LoggingIn || ping.phase == PingPhase::WaitingStatus) {
    if (now - ping.startMs > 40000) {
      ping.phase = PingPhase::Failed;
      ping.error = "No reply";
      dirty = true;
    }
  }

  if (!inFlight && !queue.empty()) {
    cur = std::move(queue.front());
    queue.pop_front();
    if (cur.kind == CK_CONTACTS) contactsIncremental = cur.data.size() >= 5;
    if (ble_send(cur.data.data(), cur.data.size())) {
      inFlight = true;
      curSentMs = now;
    } else if (cur.kind == CK_SEND_DM || cur.kind == CK_SEND_CH) {
      if (ChatMsg* m = findMsg(cur.conv, cur.msgId)) m->status = MS_FAILED;
      dirty = true;
    }
  }
}

bool mesh_dirty() {
  bool d = dirty;
  dirty = false;
  return d;
}

bool mesh_loaded() { return loadedContacts; }

bool mesh_contacts_progress(uint32_t& got, uint32_t& total) {
  got = contactsGot;
  total = contactsTotal;
  return contactsFetching && !contactsIncremental;
}

// ------------------------------------------------------------------
// Getters
// ------------------------------------------------------------------
const std::vector<Contact>& mesh_contacts() { return contacts; }
const ChannelInfo* mesh_channels() { return channels; }
int mesh_max_channels() { return maxChannels; }
const std::vector<Contact>& mesh_heard() { return heard; }
const SelfInfo& mesh_self() { return selfInfo; }
const DeviceInfo& mesh_device() { return devInfo; }
uint16_t mesh_node_batt_mv() { return nodeBattMv; }

// ------------------------------------------------------------------
// Actions
// ------------------------------------------------------------------
void mesh_send_dm(const Contact& c, const std::string& text) {
  std::string t = text.substr(0, MAX_TEXT_LEN);
  std::string key = mesh_conv_key(c.pub);
  ChatMsg m = newMsg();
  m.ts = mesh_now();
  m.out = true;
  m.status = MS_SENDING;
  m.hops = -1;
  m.ack = 0;
  m.ackDeadline = 0;
  m.from = selfInfo.name;
  m.text = t;
  // Room posts come back to us signed; show ours as delivered once the room ACKs.
  addMsg(key, m);

  PendingCmd cmd;
  cmd.data = {CMD_SEND_TXT_MSG, TXT_TYPE_PLAIN, 0};
  put32(cmd.data, m.ts);
  cmd.data.insert(cmd.data.end(), c.pub, c.pub + 6);
  cmd.data.insert(cmd.data.end(), t.begin(), t.end());
  cmd.kind = CK_SEND_DM;
  cmd.conv = key;
  cmd.msgId = m.id;
  memcpy(cmd.pub, c.pub, 32);
  enqueue(std::move(cmd));
}

void mesh_send_channel(uint8_t idx, const std::string& text) {
  std::string t = text.substr(0, MAX_TEXT_LEN);
  std::string key = mesh_channel_key(idx);
  ChatMsg m = newMsg();
  m.ts = mesh_now();
  m.out = true;
  m.status = MS_SENDING;
  m.hops = -1;
  m.ack = 0;
  m.ackDeadline = 0;
  m.from = selfInfo.name;
  m.text = t;
  m.chIdx = idx;
  addMsg(key, m);

  PendingCmd cmd;
  cmd.data = {CMD_SEND_CHANNEL_TXT_MSG, TXT_TYPE_PLAIN, idx};
  put32(cmd.data, m.ts);
  cmd.data.insert(cmd.data.end(), t.begin(), t.end());
  cmd.kind = CK_SEND_CH;
  cmd.conv = key;
  cmd.msgId = m.id;
  enqueue(std::move(cmd));
}

void mesh_set_favorite(const Contact& c, bool fav) {
  Contact* mc = findContactMut(c.pub, 32);
  if (!mc) return;
  if (fav) mc->flags |= 0x01;
  else mc->flags &= ~0x01;
  PendingCmd cmd;
  cmd.data = contactFrame(*mc);
  cmd.kind = CK_GENERIC;
  enqueue(std::move(cmd));
  dirty = true;
}

void mesh_remove_contact(const Contact& c) {
  PendingCmd cmd;
  cmd.data.push_back(CMD_REMOVE_CONTACT);
  cmd.data.insert(cmd.data.end(), c.pub, c.pub + 32);
  cmd.kind = CK_REMOVE;
  memcpy(cmd.pub, c.pub, 32);
  enqueue(std::move(cmd));
}

void mesh_reset_path(const Contact& c) {
  PendingCmd cmd;
  cmd.data.push_back(CMD_RESET_PATH);
  cmd.data.insert(cmd.data.end(), c.pub, c.pub + 32);
  enqueue(std::move(cmd));
  if (Contact* mc = findContactMut(c.pub, 32)) mc->pathLen = OUT_PATH_UNKNOWN;
  dirty = true;
}

void mesh_add_heard(const Contact& c) {
  PendingCmd cmd;
  cmd.data = contactFrame(c);
  cmd.kind = CK_ADD;
  memcpy(cmd.pub, c.pub, 32);
  enqueue(std::move(cmd));
}

void mesh_send_advert(bool flood) { enqueueSimple({CMD_SEND_SELF_ADVERT, (uint8_t)(flood ? 1 : 0)}); }

void mesh_refresh_contacts() {
  // full reload: drops anything deleted on the node
  if (queued(CK_CONTACTS)) return;
  enqueueSimple({CMD_GET_CONTACTS}, CK_CONTACTS);
}

void mesh_login(const Contact& c, const std::string& password) {
  logins[hexPrefix(c.pub, 6)] = LoginPhase::Pending;
  PendingCmd cmd;
  cmd.data.push_back(CMD_SEND_LOGIN);
  cmd.data.insert(cmd.data.end(), c.pub, c.pub + 32);
  std::string pw = password.substr(0, 15);
  cmd.data.insert(cmd.data.end(), pw.begin(), pw.end());
  cmd.kind = CK_LOGIN;
  memcpy(cmd.pub, c.pub, 32);
  enqueue(std::move(cmd));
  dirty = true;
}

LoginPhase mesh_login_phase(const uint8_t* pub) {
  auto it = logins.find(hexPrefix(pub, 6));
  return it == logins.end() ? LoginPhase::None : it->second;
}

void mesh_ping(const Contact& c, const std::string& password) {
  ping = PingState();
  ping.phase = PingPhase::LoggingIn;
  memcpy(ping.prefix, c.pub, 6);
  ping.startMs = millis();
  mesh_login(c, password);
}

const PingState& mesh_ping_state() { return ping; }
