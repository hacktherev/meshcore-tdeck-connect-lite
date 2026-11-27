// Dead simple UI.
//   Touch: tap tabs / rows / buttons, hold for options, drag to scroll
//   Trackball up/down = move   left/right = switch tab / go back
//   Click = open   Hold click = options
//   Keyboard = type (on lists: search)   Enter = send   Backspace (empty) = back
#include "ui.h"
#include <algorithm>
#include <functional>
#include "ble_link.h"
#include "board.h"
#include "display.h"
#include "mesh_client.h"
#include "richtext.h"
#include "settings.h"
#include <esp_system.h>

// ------------------------------------------------------------------
// Look
// ------------------------------------------------------------------
static const int W = 320, H = 240;
static const int TAB_H = 30;
static const int HEADER_H = 28;
static const int FOOTER_H = 18;
static const int SEARCH_H = 22;
static const int ROW_H = 38;

static const uint16_t C_BG = 0x0000;
static const uint16_t C_HEADER = 0x10A2;
static const uint16_t C_TEXT = 0xFFFF;
static const uint16_t C_DIM = 0x9CF3;
static const uint16_t C_FAINT = 0x4208;
static const uint16_t C_ACCENT = 0x2D7F;
static const uint16_t C_SEL = 0x1B0F;
static const uint16_t C_OK = 0x3666;
static const uint16_t C_WARN = 0xFD20;
static const uint16_t C_BAD = 0xF186;
static const uint16_t C_STAR = 0xFEA0;
static const uint16_t C_BUBBLE_IN = 0x2945;
static const uint16_t C_BUBBLE_OUT = 0x1AF0;

static const lgfx::IFont* F_BIG = &fonts::FreeSansBold9pt7b;
static const lgfx::IFont* F_MAIN = &fonts::FreeSans9pt7b;
static const lgfx::IFont* F_SMALL = &fonts::Font2;

// ------------------------------------------------------------------
// Touch hit regions, rebuilt on every frame
// ------------------------------------------------------------------
struct Hit {
  int16_t x, y, w, h;
  std::function<void(bool longPress)> fn;
};
static std::vector<Hit> hits;
static void addHit(int x, int y, int w, int h, std::function<void(bool)> fn) {
  hits.push_back({(int16_t)x, (int16_t)y, (int16_t)w, (int16_t)h, std::move(fn)});
}

// ------------------------------------------------------------------
// State
// ------------------------------------------------------------------
enum class Screen { Picker, Connecting, Main, Chat, Repeater, Heard };
enum Tab { T_FAVS, T_CONTACTS, T_CHANNELS, T_ROOMS, T_REPEATERS, T_NODE, T_COUNT };
static const char* TAB_LABELS[T_COUNT] = {"", "Contacts", "Channels", "Rooms", "Repeaters", ""};
static const int TAB_W[T_COUNT] = {32, 66, 66, 52, 72, 32};

static Screen screen = Screen::Picker;
static int tab = T_CONTACTS;
static int sel[T_COUNT] = {0};
static int top[T_COUNT] = {0};
static std::string search[T_COUNT];
static bool needRedraw = true;
static int dragAccum = 0;
static const uint32_t LONG_HOLD_HINT_MS = 1200;

// picker / connection
static int pickerSel = 0, pickerTop = 0;
static std::string connAddr, connName;
static uint8_t connType = 0;
static bool autoReconnect = false;
static uint32_t nextReconnectMs = 0;
static bool wantFavTab = false;
static bool cancelConnect = false;
static LinkState lastLink = LinkState::Idle;

// sleep / lock
static bool asleep = false;
static bool locked = false;
static const uint32_t TIMEOUTS_MS[4] = {60000, 300000, 900000, 0};
static const char* TIMEOUT_NAMES[4] = {"1 min", "5 min", "15 min", "Never"};
static uint8_t timeoutIdx = 1;
static std::string restartReason;

// chat
struct ChatTarget {
  bool channel = false;
  uint8_t chIdx = 0;
  uint8_t pub[32] = {0};
  uint8_t type = 0;
  std::string title;
  std::string key;
} chat;
static std::string draft;
static int chatScroll = 0;  // messages hidden below the view

// repeater screen
static uint8_t rptPub[32];
static int rptSel = 0;

// heard list
static int heardSel = 0, heardTop = 0;

// toast
static std::string toastText;
static uint32_t toastUntil = 0;
static void toast(const std::string& s) {
  toastText = s;
  toastUntil = millis() + 2500;
  needRedraw = true;
}

// ------------------------------------------------------------------
// Modal: menu, text prompt, emoji grid
// ------------------------------------------------------------------
struct Modal {
  enum Type { None, Menu, Prompt, Emoji } type = None;
  std::string title;
  std::string hint;
  std::vector<std::string> items;
  int sel = 0;
  std::string text;
  bool digitsOnly = false;
  bool secret = false;
  std::function<void(int)> onPick;
  std::function<void(const std::string&)> onText;
  std::function<void()> onCancel;
};
static Modal modal;

static void openMenu(const std::string& title, std::vector<std::string> items, std::function<void(int)> onPick) {
  modal = Modal();
  modal.type = Modal::Menu;
  modal.title = title;
  modal.items = std::move(items);
  modal.onPick = std::move(onPick);
  needRedraw = true;
}

static void openPrompt(const std::string& title, const std::string& hint, const std::string& initial, bool digits,
                       bool secret, std::function<void(const std::string&)> onText,
                       std::function<void()> onCancel = nullptr) {
  modal = Modal();
  modal.type = Modal::Prompt;
  modal.title = title;
  modal.hint = hint;
  modal.text = initial;
  modal.digitsOnly = digits;
  modal.secret = secret;
  modal.onText = std::move(onText);
  modal.onCancel = std::move(onCancel);
  needRedraw = true;
}

static void openEmojiPicker() {
  modal = Modal();
  modal.type = Modal::Emoji;
  modal.title = "Pick an emoji";
  needRedraw = true;
}

static void closeModal() {
  modal.type = Modal::None;
  needRedraw = true;
}

static void modalCancel() {
  auto cb = modal.onCancel;
  closeModal();
  if (cb) cb();
}

static void modalPick(int i) {
  auto cb = modal.onPick;
  closeModal();
  if (cb) cb(i);
}

static void modalSubmit() {
  auto cb = modal.onText;
  std::string t = modal.text;
  closeModal();
  if (cb) cb(t);
}

static void insertEmoji(int i) {
  std::string e = emoji_utf8(i);
  if (draft.size() + e.size() <= MAX_TEXT_LEN) draft += e;
  closeModal();
}

// ------------------------------------------------------------------
// Drawing helpers
// ------------------------------------------------------------------
static void text(const std::string& s, int x, int y, uint16_t color, const lgfx::IFont* font,
                 textdatum_t datum = textdatum_t::top_left) {
  canvas.setFont(font);
  canvas.setTextColor(color);
  canvas.setTextDatum(datum);
  canvas.drawString(s.c_str(), x, y);
}

static void textCenter(const std::string& s, int cx, int y, uint16_t color, const lgfx::IFont* font) {
  rich_draw(s, cx - rich_width(s, font) / 2, y, color, font);
}

static std::string ago(uint32_t ts) {
  if (ts == 0) return "never heard";
  uint32_t now = mesh_now();
  if (ts > now + 300) return "";
  uint32_t d = now > ts ? now - ts : 0;
  char b[24];
  if (d < 60) return "just now";
  if (d < 3600) snprintf(b, sizeof(b), "%lum ago", (unsigned long)(d / 60));
  else if (d < 86400) snprintf(b, sizeof(b), "%luh ago", (unsigned long)(d / 3600));
  else if (d < 86400UL * 365) snprintf(b, sizeof(b), "%lud ago", (unsigned long)(d / 86400));
  else return "";
  return b;
}

static std::string hopsText(int hops) {
  if (hops < 0) return "no route yet";
  if (hops == 0) return "direct";
  return std::to_string(hops) + (hops == 1 ? " hop" : " hops");
}

static std::string msgHopsText(int hops) {
  if (hops < 0) return "direct route";
  if (hops == 0) return "heard direct";
  return std::to_string(hops) + (hops == 1 ? " hop" : " hops");
}

static void drawStar(int cx, int cy, int r1, uint16_t col) {
  float r2 = r1 * 0.45f;
  int16_t px[10], py[10];
  for (int i = 0; i < 10; i++) {
    float a = -1.5708f + i * 0.6283f;
    float r = (i & 1) ? r2 : r1;
    px[i] = cx + (int16_t)(cosf(a) * r);
    py[i] = cy + (int16_t)(sinf(a) * r);
  }
  for (int i = 0; i < 10; i++) {
    int j = (i + 1) % 10;
    canvas.fillTriangle(cx, cy, px[i], py[i], px[j], py[j], col);
  }
}

static void drawGear(int cx, int cy, uint16_t col, uint16_t bg) {
  for (int i = 0; i < 8; i++) {
    float a = i * 0.7854f;
    int x = cx + (int)(cosf(a) * 7), y = cy + (int)(sinf(a) * 7);
    canvas.fillCircle(x, y, 2, col);
  }
  canvas.fillCircle(cx, cy, 6, col);
  canvas.fillCircle(cx, cy, 2, bg);
}

static void drawBadge(int xRight, int yMid, int n) {
  if (n <= 0) return;
  char b[6];
  snprintf(b, sizeof(b), "%d", n > 99 ? 99 : n);
  canvas.setFont(F_SMALL);
  int w = std::max(18, (int)canvas.textWidth(b) + 10);
  canvas.fillRoundRect(xRight - w, yMid - 9, w, 18, 9, C_BAD);
  text(b, xRight - w / 2, yMid - 8, C_TEXT, F_SMALL, textdatum_t::top_center);
}

static void drawFooter(const std::string& hint) {
  int y = H - FOOTER_H;
  canvas.fillRect(0, y, W, FOOTER_H, C_HEADER);
  LinkState s = ble_state();
  uint16_t col = s == LinkState::Ready ? C_OK
                 : (s == LinkState::Connecting || s == LinkState::Pairing) ? C_WARN
                                                                           : C_BAD;
  char b[8];
  snprintf(b, sizeof(b), "%d%%", board_batt_percent());
  text(b, W - 4, y + 1, C_DIM, F_SMALL, textdatum_t::top_right);
  canvas.setFont(F_SMALL);
  int bw = canvas.textWidth(b);
  canvas.fillCircle(W - 12 - bw, y + 9, 4, col);
  rich_draw(rich_fit(hint, W - 30 - bw, F_SMALL), 4, y + 1, C_DIM, F_SMALL);
}

// Header with a back arrow. The back hit is added by the caller via onBack.
static void drawBackHeader(const std::string& title, const std::string& sub, std::function<void(bool)> onBack) {
  canvas.fillRect(0, 0, W, HEADER_H, C_HEADER);
  canvas.fillTriangle(8, 14, 16, 7, 16, 21, C_TEXT);
  std::string t = rich_fit(title, W - 120, F_BIG);
  rich_draw(t, 24, 6, C_TEXT, F_BIG);
  if (!sub.empty()) {
    int tw = rich_width(t, F_BIG);
    text(rich_fit(sub, W - 76 - tw, F_SMALL), 32 + tw, 8, C_DIM, F_SMALL);
  }
  addHit(0, 0, 110, HEADER_H, std::move(onBack));
}

static void drawPlainHeader(const std::string& title) {
  canvas.fillRect(0, 0, W, HEADER_H, C_HEADER);
  rich_draw(rich_fit(title, W - 16, F_BIG), 8, 6, C_TEXT, F_BIG);
}

static void drawToast() {
  if (toastText.empty() || millis() > toastUntil) return;
  int w = rich_width(toastText, F_MAIN) + 24;
  if (w > W - 20) w = W - 20;
  int x = (W - w) / 2, y = H - FOOTER_H - 36;
  canvas.fillRoundRect(x, y, w, 28, 8, C_ACCENT);
  textCenter(rich_fit(toastText, w - 16, F_MAIN), W / 2, y + 6, C_TEXT, F_MAIN);
}

// ------------------------------------------------------------------
// Rows for the main tabs
// ------------------------------------------------------------------
enum RowKind { RK_CONTACT, RK_CHANNEL, RK_ACTION, RK_INFO };
enum NodeAction { NA_ADD, NA_ADVERT_LOCAL, NA_ADVERT_FLOOD, NA_REFRESH, NA_SPEED, NA_TIMEOUT, NA_LOCK, NA_SWITCH };

struct Row {
  RowKind kind;
  std::string title, sub;
  int badge = 0;
  bool star = false;
  uint8_t pub[32] = {0};
  uint8_t type = 0;
  int ref = 0;  // channel idx or action id
};

static std::string typeName(uint8_t t) {
  switch (t) {
    case ADV_TYPE_CHAT: return "Contact";
    case ADV_TYPE_REPEATER: return "Repeater";
    case ADV_TYPE_ROOM: return "Room";
    case ADV_TYPE_SENSOR: return "Sensor";
    default: return "Node";
  }
}

static Row contactRow(const Contact& c, bool showType) {
  Row r;
  r.kind = RK_CONTACT;
  r.title = c.name[0] ? c.name : "(no name)";
  std::string a = ago(c.lastAdvert);
  r.sub = showType ? typeName(c.type) + "  -  " : "";
  r.sub += a.empty() ? hopsText(c.hops()) : a + "  -  " + hopsText(c.hops());
  r.badge = (c.type == ADV_TYPE_REPEATER) ? 0 : mesh_unread(mesh_conv_key(c.pub));
  r.star = c.fav();
  memcpy(r.pub, c.pub, 32);
  r.type = c.type;
  return r;
}

static void sortRows(std::vector<Row>& rows) {
  std::stable_sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) {
    if ((a.badge > 0) != (b.badge > 0)) return a.badge > 0;  // unread first
    return strcasecmp(a.title.c_str(), b.title.c_str()) < 0;
  });
}

static bool matches(const std::string& name, const std::string& q) {
  if (q.empty()) return true;
  std::string a = name, b = q;
  for (auto& ch : a) ch = tolower((unsigned char)ch);
  for (auto& ch : b) ch = tolower((unsigned char)ch);
  return a.find(b) != std::string::npos;
}

static bool tabSearchable(int t) { return t != T_NODE; }

static std::vector<Row> buildRows(int t) {
  std::vector<Row> rows;
  const auto& cs = mesh_contacts();
  const std::string& q = search[t];
  switch (t) {
    case T_FAVS:
      for (auto& c : cs)
        if (c.fav() && matches(c.name, q)) rows.push_back(contactRow(c, true));
      sortRows(rows);
      break;
    case T_CONTACTS:
    case T_ROOMS:
    case T_REPEATERS: {
      uint8_t want = t == T_CONTACTS ? ADV_TYPE_CHAT : t == T_ROOMS ? ADV_TYPE_ROOM : ADV_TYPE_REPEATER;
      for (auto& c : cs)
        if ((c.type == want || (t == T_CONTACTS && c.type == ADV_TYPE_SENSOR)) && matches(c.name, q))
          rows.push_back(contactRow(c, false));
      sortRows(rows);
      break;
    }
    case T_CHANNELS: {
      const ChannelInfo* ch = mesh_channels();
      for (int i = 0; i < mesh_max_channels(); i++) {
        if (!ch[i].used || !matches(ch[i].name, q)) continue;
        Row r;
        r.kind = RK_CHANNEL;
        r.title = ch[i].name;
        r.ref = i;
        std::string key = mesh_channel_key(i);
        r.badge = mesh_unread(key);
        Conversation& cv = mesh_conv(key);
        if (!cv.msgs.empty()) {
          const ChatMsg& m = cv.msgs.back();
          r.sub = (m.out ? std::string("You") : m.from) + ": " + m.text;
        } else {
          r.sub = "No messages yet";
        }
        rows.push_back(r);
      }
      break;
    }
    case T_NODE: {
      const SelfInfo& si = mesh_self();
      const DeviceInfo& di = mesh_device();
      Row info;
      info.kind = RK_INFO;
      info.title = si.name[0] ? std::string("Node: ") + si.name : "Node: " + connName;
      char b[80];
      uint16_t mv = mesh_node_batt_mv();
      if (mv) snprintf(b, sizeof(b), "Battery %.2f V  -  %s", mv / 1000.0f, di.version[0] ? di.version : "");
      else snprintf(b, sizeof(b), "%s", di.version);
      info.sub = b;
      rows.push_back(info);

      auto action = [&](int ref, const std::string& title, const std::string& sub, int badge) {
        Row r;
        r.kind = RK_ACTION;
        r.ref = ref;
        r.title = title;
        r.sub = sub;
        r.badge = badge;
        rows.push_back(r);
      };
      size_t n = mesh_heard().size();
      action(NA_ADD, "Add contacts",
             n ? std::to_string(n) + " new node" + (n == 1 ? "" : "s") + " heard" : "Nothing new heard yet", (int)n);
      action(NA_ADVERT_LOCAL, "Say hello (nearby)", "Advert to nodes in direct range", 0);
      action(NA_ADVERT_FLOOD, "Say hello (whole mesh)", "Advert through all repeaters", 0);
      action(NA_REFRESH, "Refresh lists", "Reload contacts from the node", 0);
      static const char* SPEEDS[3] = {"Slow", "Normal", "Fast"};
      action(NA_SPEED, std::string("Trackball speed: ") + SPEEDS[input_trackball_speed()], "Click to change", 0);
      action(NA_TIMEOUT, std::string("Screen timeout: ") + TIMEOUT_NAMES[timeoutIdx], "Click to change", 0);
      action(NA_LOCK, "Lock screen", "Or hold the trackball 3 seconds", 0);
      action(NA_SWITCH, "Switch node", "Disconnect and pick another node", 0);
      {
        Row d;
        d.kind = RK_INFO;
        d.title = "About this T-Deck";
        char db[96];
        snprintf(db, sizeof(db), "Last restart: %s  -  link drops: %lu", restartReason.c_str(),
                 (unsigned long)ble_drop_count());
        d.sub = db;
        rows.push_back(d);
      }
      break;
    }
  }
  return rows;
}

static int tabUnread(int t) {
  int n = 0;
  if (t == T_CHANNELS) {
    for (int i = 0; i < mesh_max_channels(); i++) n += mesh_unread(mesh_channel_key(i));
    return n;
  }
  if (t == T_NODE) return (int)mesh_heard().size();
  for (auto& c : mesh_contacts()) {
    bool in = (t == T_FAVS && c.fav()) ||
              (t == T_CONTACTS && (c.type == ADV_TYPE_CHAT || c.type == ADV_TYPE_SENSOR)) ||
              (t == T_ROOMS && c.type == ADV_TYPE_ROOM);
    if (in) n += mesh_unread(mesh_conv_key(c.pub));
  }
  return n;
}

static const char* emptyText(int t) {
  if (!search[t].empty()) return "Nothing matches your search.|Backspace to clear it.";
  switch (t) {
    case T_FAVS: return "No favorites yet.|Hold on anyone to add them here.";
    case T_CONTACTS: return "No contacts yet.|New people show up after they advert.|Gear tab > Add contacts.";
    case T_CHANNELS: return "No channels on this node.";
    case T_ROOMS: return "No rooms yet.|Rooms show up after they advert.";
    case T_REPEATERS: return "No repeaters yet.|They show up after they advert.";
    default: return "";
  }
}

static void drawEmptyText(const char* empty, int y) {
  std::string e = empty;
  size_t p = 0;
  bool first = true;
  while (true) {
    size_t bar = e.find('|', p);
    std::string line = e.substr(p, bar == std::string::npos ? std::string::npos : bar - p);
    textCenter(line, W / 2, y, first ? C_TEXT : C_DIM, F_MAIN);
    first = false;
    y += 24;
    if (bar == std::string::npos) break;
    p = bar + 1;
  }
}

static void drawRows(const std::vector<Row>& rows, int y0, int& s, int& tp, const char* empty,
                     std::function<void(int, bool)> onRow) {
  int visible = (H - y0 - FOOTER_H) / ROW_H;
  if (rows.empty()) {
    uint32_t got, total;
    if (screen == Screen::Main && (!mesh_loaded() || mesh_contacts_progress(got, total))) {
      textCenter("Loading contacts...", W / 2, y0 + 60, C_DIM, F_MAIN);
    } else
    drawEmptyText(empty, y0 + 40);
    return;
  }
  if (s >= (int)rows.size()) s = rows.size() - 1;
  if (s < 0) s = 0;
  if (s < tp) tp = s;
  if (s >= tp + visible) tp = s - visible + 1;
  if (tp > (int)rows.size() - visible) tp = std::max(0, (int)rows.size() - visible);
  if (tp < 0) tp = 0;

  for (int i = 0; i < visible && tp + i < (int)rows.size(); i++) {
    int idx = tp + i;
    const Row& r = rows[idx];
    int y = y0 + i * ROW_H;
    if (idx == s) canvas.fillRect(0, y, W, ROW_H, C_SEL);
    int x = 10;
    if (r.star) {
      drawStar(x + 6, y + 11, 7, C_STAR);
      x += 18;
    }
    int rightPad = r.badge > 0 ? 40 : 10;
    bool info = r.kind == RK_INFO;
    rich_draw(rich_fit(r.title, W - x - rightPad, info ? F_BIG : F_MAIN), x, y + 3, info ? C_ACCENT : C_TEXT,
              info ? F_BIG : F_MAIN);
    rich_draw(rich_fit(r.sub, W - 10 - rightPad, F_SMALL), 10, y + 20, C_DIM, F_SMALL);
    drawBadge(W - 10, y + ROW_H / 2, r.badge);
    canvas.drawFastHLine(0, y + ROW_H - 1, W, C_FAINT);
    addHit(0, y, W, ROW_H, [onRow, idx](bool lp) { onRow(idx, lp); });
  }
  if ((int)rows.size() > visible) {
    int areaH = visible * ROW_H;
    int barH = std::max(12, areaH * visible / (int)rows.size());
    int barY = y0 + (areaH - barH) * tp / std::max(1, (int)rows.size() - visible);
    canvas.fillRect(W - 3, barY, 3, barH, C_FAINT);
  }
}

// ------------------------------------------------------------------
// Forward declarations
// ------------------------------------------------------------------
static void goPicker();
static void startConnect(const std::string& addr, uint8_t type, const std::string& name);
static void openRow(int t, int idx);
static void rowOptions(int t, int idx);
static void leaveToMain();
static void chatMenu();
static void repeaterAction(int i);

static const Contact* chatContact() { return chat.channel ? nullptr : mesh_find_contact(chat.pub, 32); }

static void addMention(const std::string& name) {
  std::string m = "@[" + name + "] ";
  if (draft.size() + m.size() <= MAX_TEXT_LEN) draft = m + draft;
  toast("Replying to " + name);
}

// ------------------------------------------------------------------
// Screens: draw
// ------------------------------------------------------------------
static std::vector<FoundNode> sortedNodes() {
  auto nodes = ble_scan_results();
  std::sort(nodes.begin(), nodes.end(), [](const FoundNode& a, const FoundNode& b) { return a.rssi > b.rssi; });
  return nodes;
}

static void pickerActivate(int i) {
  auto nodes = sortedNodes();
  if (i < (int)nodes.size()) startConnect(nodes[i].addr, nodes[i].addrType, nodes[i].name);
  else if (!ble_scanning()) ble_start_scan(8000);
  needRedraw = true;
}

static void drawPicker() {
  drawPlainHeader("Choose your node");
  auto nodes = sortedNodes();
  std::vector<Row> rows;
  for (auto& n : nodes) {
    Row r;
    r.kind = RK_ACTION;
    r.title = n.name;
    int bars = n.rssi > -60 ? 4 : n.rssi > -70 ? 3 : n.rssi > -80 ? 2 : 1;
    r.sub = std::string("Signal ") + std::string(bars, '|') + std::string(4 - bars, '.') + "  " +
            std::to_string(n.rssi) + " dBm";
    rows.push_back(r);
  }
  Row again;
  again.kind = RK_ACTION;
  again.title = ble_scanning() ? "Searching..." : "Search again";
  again.sub = ble_scanning() ? "Make sure your node is powered on" : "Tap to look for nodes again";
  rows.push_back(again);
  drawRows(rows, HEADER_H, pickerSel, pickerTop, "", [](int i, bool) {
    pickerSel = i;
    pickerActivate(i);
  });
  drawFooter("Tap or click a node to connect");
}

static void drawConnecting() {
  drawPlainHeader("Connecting");
  LinkState s = ble_state();
  const char* line = s == LinkState::Pairing ? "Pairing..." : "Connecting...";
  if (autoReconnect && s != LinkState::Connecting && s != LinkState::Pairing) line = "Waiting to reconnect...";
  textCenter(rich_fit(connName, W - 20, F_BIG), W / 2, 80, C_TEXT, F_BIG);
  textCenter(line, W / 2, 112, C_DIM, F_MAIN);
  canvas.fillRoundRect(60, 150, W - 120, 32, 8, C_HEADER);
  textCenter("Choose another node", W / 2, 157, C_TEXT, F_MAIN);
  addHit(60, 150, W - 120, 32, [](bool) { goPicker(); });
  drawFooter("");
}

static void drawTabBar() {
  canvas.fillRect(0, 0, W, TAB_H, C_HEADER);
  int x = 0;
  for (int t = 0; t < T_COUNT; t++) {
    int w = TAB_W[t];
    bool on = t == tab;
    if (on) {
      canvas.fillRect(x, 0, w, TAB_H, C_SEL);
      canvas.fillRect(x + 3, TAB_H - 3, w - 6, 3, C_ACCENT);
    }
    uint16_t col = on ? C_TEXT : C_DIM;
    if (t == T_FAVS) drawStar(x + w / 2, TAB_H / 2 - 1, 8, on ? C_STAR : C_DIM);
    else if (t == T_NODE) drawGear(x + w / 2, TAB_H / 2 - 1, col, on ? C_SEL : C_HEADER);
    else text(TAB_LABELS[t], x + w / 2, 7, col, F_SMALL, textdatum_t::top_center);
    if (tabUnread(t) > 0) canvas.fillCircle(x + w - 6, 6, 3, C_BAD);
    if (t > 0) canvas.drawFastVLine(x, 6, TAB_H - 12, C_FAINT);
    addHit(x, 0, w, TAB_H, [t](bool) {
      tab = t;
      needRedraw = true;
    });
    x += w;
  }
}

static void drawMain() {
  drawTabBar();
  int y0 = TAB_H;
  if (!search[tab].empty()) {
    canvas.drawCircle(12, y0 + 10, 5, C_DIM);
    canvas.drawLine(16, y0 + 14, 20, y0 + 18, C_DIM);
    text(search[tab], 26, y0 + 3, C_TEXT, F_SMALL);
    canvas.setFont(F_SMALL);
    int cx = 27 + canvas.textWidth(search[tab].c_str());
    if ((millis() / 500) % 2 == 0) canvas.fillRect(cx, y0 + 4, 2, 14, C_TEXT);
    text("clear", W - 8, y0 + 3, C_ACCENT, F_SMALL, textdatum_t::top_right);
    addHit(W - 60, y0, 60, SEARCH_H, [](bool) {
      search[tab].clear();
      needRedraw = true;
    });
    canvas.drawFastHLine(0, y0 + SEARCH_H - 1, W, C_FAINT);
    y0 += SEARCH_H;
  }
  auto rows = buildRows(tab);
  int t = tab;
  drawRows(rows, y0, sel[tab], top[tab], emptyText(tab), [t](int i, bool lp) {
    sel[t] = i;
    if (lp) rowOptions(t, i);
    else openRow(t, i);
  });
  uint32_t got, total;
  if (mesh_contacts_progress(got, total) && tab != T_CHANNELS && tab != T_NODE) {
    char pb[48];
    if (total) snprintf(pb, sizeof(pb), "Loading contacts %lu / %lu...", (unsigned long)got, (unsigned long)total);
    else snprintf(pb, sizeof(pb), "Loading contacts...");
    drawFooter(pb);
  } else if (tab == T_NODE) drawFooter("Tap or click to do it");
  else if (rows.empty()) drawFooter(tabSearchable(tab) ? "Type to search" : "");
  else drawFooter("Type to search  -  Hold for options");
}

static void drawChat() {
  std::string sub;
  if (!chat.channel) {
    const Contact* c = chatContact();
    if (c) sub = hopsText(c->hops());
    if (chat.type == ADV_TYPE_ROOM) {
      LoginPhase lp = mesh_login_phase(chat.pub);
      if (lp == LoginPhase::Ok) sub = "logged in";
      else if (lp == LoginPhase::Pending) sub = "logging in...";
      else if (lp == LoginPhase::Failed) sub = "login failed";
    }
  }
  drawBackHeader(chat.title, sub, [](bool) { leaveToMain(); });
  // "more" button (three dots) on the right of the header
  canvas.fillCircle(W - 14, 8, 2, C_DIM);
  canvas.fillCircle(W - 14, 14, 2, C_DIM);
  canvas.fillCircle(W - 14, 20, 2, C_DIM);
  addHit(W - 40, 0, 40, HEADER_H, [](bool) { chatMenu(); });

  // input box with emoji button
  const int inH = 30;
  int inY = H - inH;
  canvas.fillRect(0, inY, W, inH, C_HEADER);
  canvas.drawRoundRect(4, inY + 3, W - 40, inH - 6, 6, C_FAINT);
  emoji_draw(0, W - 28, inY + 7);
  addHit(W - 38, inY, 38, inH, [](bool) { openEmojiPicker(); });
  if (draft.empty()) {
    const char* ph = (chat.channel || chat.type == ADV_TYPE_ROOM) ? "Message...  (tap a name to reply)" : "Message...";
    text(ph, 12, inY + 8, C_FAINT, F_SMALL);
  } else {
    std::string shown = draft;
    while (!shown.empty() && rich_width(shown, F_MAIN) > W - 80) {
      size_t k = 1;  // drop the first whole character
      while (k < shown.size() && ((uint8_t)shown[k] & 0xC0) == 0x80) k++;
      shown.erase(0, k);
    }
    rich_draw(shown, 12, inY + 7, C_TEXT, F_MAIN);
    int cx = 12 + rich_width(shown, F_MAIN) + 1;
    if ((millis() / 500) % 2 == 0) canvas.fillRect(cx, inY + 8, 2, 15, C_TEXT);
    char cnt[8];
    snprintf(cnt, sizeof(cnt), "%d", (int)(MAX_TEXT_LEN - draft.size()));
    text(cnt, W - 42, inY + 9, draft.size() > MAX_TEXT_LEN - 15 ? C_WARN : C_FAINT, F_SMALL,
         textdatum_t::top_right);
  }

  // messages, newest at the bottom
  Conversation& cv = mesh_conv(chat.key);
  int areaTop = HEADER_H + 2, areaBot = inY - 4;
  if (cv.msgs.empty()) {
    textCenter(chat.channel ? "No messages yet. Say hi!" : "No messages yet.", W / 2, 100, C_DIM, F_MAIN);
    return;
  }
  if (chatScroll > (int)cv.msgs.size() - 1) chatScroll = cv.msgs.size() - 1;
  if (chatScroll < 0) chatScroll = 0;

  canvas.setClipRect(0, areaTop, W, areaBot - areaTop);
  int y = areaBot;
  const int maxBubble = W - 60;
  const int lineH = 19;
  bool showNames = chat.channel || chat.type == ADV_TYPE_ROOM;
  uint32_t nowMs = millis();
  for (int i = (int)cv.msgs.size() - 1 - chatScroll; i >= 0 && y > areaTop; i--) {
    const ChatMsg& m = cv.msgs[i];
    auto lines = rich_wrap(m.text, maxBubble - 16, F_MAIN);
    int textW = 0;
    for (auto& l : lines) textW = std::max(textW, rich_width(l, F_MAIN));
    int bw = textW + 16, bh = (int)lines.size() * lineH + 6;

    // status line under the bubble
    std::string meta;
    uint16_t metaCol = C_FAINT;
    if (m.out) {
      char b[48];
      switch (m.status) {
        case MS_SENDING: meta = "sending..."; break;
        case MS_SENT:
          if (chat.channel) {
            size_t n = m.repeats.size();
            if (n) {
              snprintf(b, sizeof(b), "sent  -  heard %u repeat%s", (unsigned)n, n == 1 ? "" : "s");
              meta = b;
              metaCol = C_OK;
            } else {
              meta = (m.sentMs && nowMs - m.sentMs > 15000) ? "sent  -  no repeats heard" : "sent  -  listening...";
            }
          } else {
            meta = m.ackDeadline ? "sent  -  waiting for reply..." : "sent  -  not confirmed";
          }
          break;
        case MS_DELIVERED:
          if (m.deliveredMs) {
            snprintf(b, sizeof(b), "received  -  %.1f s", m.deliveredMs / 1000.0f);
            meta = b;
          } else {
            meta = "received";
          }
          metaCol = C_OK;
          break;
        case MS_FAILED: meta = "not sent"; metaCol = C_BAD; break;
        default: break;
      }
    } else {
      meta = msgHopsText(m.hops);
    }
    if (!meta.empty()) {
      y -= 15;
      text(meta, m.out ? W - 8 : 8, y, metaCol, F_SMALL, m.out ? textdatum_t::top_right : textdatum_t::top_left);
    }
    y -= bh;
    int bx = m.out ? W - 6 - bw : 6;
    canvas.fillRoundRect(bx, y, bw, bh, 8, m.out ? C_BUBBLE_OUT : C_BUBBLE_IN);
    for (size_t li = 0; li < lines.size(); li++) rich_draw(lines[li], bx + 8, y + 3 + li * lineH, C_TEXT, F_MAIN);
    int bubbleBottom = y + bh;
    if (showNames && !m.out && !m.from.empty()) {
      y -= 16;
      text(rich_fit(m.from, W - 20, F_SMALL), 10, y, C_ACCENT, F_SMALL);
      std::string who = m.from;
      int hy = std::max(y, areaTop);
      if (bubbleBottom > hy) addHit(0, hy, bx + bw + 20, bubbleBottom - hy, [who](bool lp) {
        if (lp) chatMenu();
        else addMention(who);
      });
    }
    y -= 6;
  }
  canvas.clearClipRect();
  if (chatScroll > 0) {
    canvas.fillRoundRect(W - 96, areaBot - 22, 90, 18, 9, C_ACCENT);
    text("newer below", W - 51, areaBot - 21, C_TEXT, F_SMALL, textdatum_t::top_center);
    addHit(W - 96, areaBot - 22, 90, 18, [](bool) {
      chatScroll = 0;
      needRedraw = true;
    });
  }
}

static std::vector<std::string> repeaterItems(const Contact* c) {
  return {"Ping", "Set password", (c && c->fav()) ? "Remove from favorites" : "Add to favorites", "Remove repeater"};
}

static void drawRepeater() {
  const Contact* c = mesh_find_contact(rptPub, 32);
  drawBackHeader(c ? c->name : "Repeater", "", [](bool) { leaveToMain(); });
  if (!c) {
    textCenter("Repeater was removed.", W / 2, 100, C_DIM, F_MAIN);
    drawFooter("");
    return;
  }
  std::string info = ago(c->lastAdvert);
  info = (info.empty() ? "" : "Heard " + info + "  -  ") + hopsText(c->hops());
  text(info, 10, HEADER_H + 6, C_DIM, F_SMALL);

  auto items = repeaterItems(c);
  int y = HEADER_H + 26;
  for (int i = 0; i < (int)items.size(); i++) {
    bool isSel = i == rptSel;
    canvas.fillRoundRect(6, y, W / 2 - 10, 30, 6, isSel ? C_SEL : C_HEADER);
    text(items[i], 14, y + 6, items[i].rfind("Remove r", 0) == 0 ? C_BAD : C_TEXT, F_MAIN);
    addHit(6, y, W / 2 - 10, 30, [i](bool) {
      rptSel = i;
      repeaterAction(i);
    });
    y += 34;
  }

  const PingState& p = mesh_ping_state();
  int px = W / 2 + 6, py = HEADER_H + 30;
  bool mine = memcmp(p.prefix, c->pub, 6) == 0;
  if (!mine || p.phase == PingPhase::Idle) {
    text("Ping checks the", px, py, C_FAINT, F_SMALL);
    text("repeater is alive", px, py + 16, C_FAINT, F_SMALL);
    text("and how it's doing.", px, py + 32, C_FAINT, F_SMALL);
  } else if (p.phase == PingPhase::LoggingIn || p.phase == PingPhase::WaitingStatus) {
    text(p.phase == PingPhase::LoggingIn ? "Logging in..." : "Waiting for reply...", px, py, C_WARN, F_MAIN);
    text(std::to_string((millis() - p.startMs) / 1000) + " s", px, py + 22, C_DIM, F_SMALL);
  } else if (p.phase == PingPhase::Failed) {
    text("No luck", px, py, C_BAD, F_BIG);
    text(p.error, px, py + 24, C_DIM, F_SMALL);
    if (p.error == "Wrong password") text("Try Set password", px, py + 40, C_DIM, F_SMALL);
  } else {
    char b[48];
    text("Alive!", px, py, C_OK, F_BIG);
    snprintf(b, sizeof(b), "Reply in %.1f s", p.rttMs / 1000.0f);
    text(b, px, py + 24, C_TEXT, F_SMALL);
    snprintf(b, sizeof(b), "Battery %.2f V", p.battMv / 1000.0f);
    text(b, px, py + 42, C_TEXT, F_SMALL);
    uint32_t up = p.uptimeSecs;
    snprintf(b, sizeof(b), "Up %lud %luh", (unsigned long)(up / 86400), (unsigned long)((up % 86400) / 3600));
    text(b, px, py + 60, C_TEXT, F_SMALL);
    snprintf(b, sizeof(b), "SNR %.1f dB", p.snr);
    text(b, px, py + 78, C_TEXT, F_SMALL);
  }
  drawFooter("");
}

static void heardAdd(int i) {
  const auto& hs = mesh_heard();
  if (i < 0 || i >= (int)hs.size()) return;
  Contact c = hs[i];
  mesh_add_heard(c);
  toast(std::string("Adding ") + c.name);
}

static void drawHeard() {
  drawBackHeader("Add contacts", "", [](bool) {
    screen = Screen::Main;
    needRedraw = true;
  });
  std::vector<Row> rows;
  for (auto& c : mesh_heard()) {
    Row r = contactRow(c, true);
    r.badge = 0;
    rows.push_back(r);
  }
  drawRows(rows, HEADER_H, heardSel, heardTop,
           "Nothing new heard yet.|Nodes appear here when they advert|and aren't in your contacts.",
           [](int i, bool) {
             heardSel = i;
             heardAdd(i);
           });
  drawFooter("Tap or click to add");
}

static void drawModal() {
  if (modal.type == Modal::None) return;
  hits.clear();  // only the modal is touchable now
  addHit(0, 0, W, H, [](bool) { modalCancel(); });  // tap outside = cancel
  for (int y = 0; y < H; y += 2) canvas.drawFastHLine(0, y, W, C_BG);

  if (modal.type == Modal::Menu) {
    int mw = W - 40;
    int mh = 36 + (int)modal.items.size() * 30 + 8;
    int mx = 20, my = (H - mh) / 2;
    if (my < 0) my = 0;
    canvas.fillRoundRect(mx, my, mw, mh, 10, C_HEADER);
    canvas.drawRoundRect(mx, my, mw, mh, 10, C_FAINT);
    addHit(mx, my, mw, mh, [](bool) {});  // swallow taps on the box itself
    rich_draw(rich_fit(modal.title, mw - 20, F_BIG), mx + 12, my + 8, C_TEXT, F_BIG);
    for (int i = 0; i < (int)modal.items.size(); i++) {
      int y = my + 34 + i * 30;
      if (i == modal.sel) canvas.fillRoundRect(mx + 6, y, mw - 12, 28, 6, C_SEL);
      uint16_t col = modal.items[i].rfind("Remove", 0) == 0 ? C_BAD : C_TEXT;
      rich_draw(rich_fit(modal.items[i], mw - 32, F_MAIN), mx + 16, y + 5, col, F_MAIN);
      addHit(mx + 6, y, mw - 12, 28, [i](bool) { modalPick(i); });
    }
  } else if (modal.type == Modal::Prompt) {
    int mw = W - 40, mh = 130;
    int mx = 20, my = 20;
    canvas.fillRoundRect(mx, my, mw, mh, 10, C_HEADER);
    canvas.drawRoundRect(mx, my, mw, mh, 10, C_FAINT);
    addHit(mx, my, mw, mh, [](bool) {});
    rich_draw(rich_fit(modal.title, mw - 20, F_BIG), mx + 12, my + 8, C_TEXT, F_BIG);
    text(rich_fit(modal.hint, mw - 20, F_SMALL), mx + 12, my + 30, C_DIM, F_SMALL);
    canvas.fillRoundRect(mx + 10, my + 50, mw - 20, 28, 6, C_BG);
    std::string shown = modal.secret ? std::string(modal.text.size(), '*') : modal.text;
    std::string f = rich_fit(shown, mw - 40, F_MAIN);
    text(f, mx + 18, my + 55, C_TEXT, F_MAIN);
    canvas.setFont(F_MAIN);
    int cx = mx + 18 + canvas.textWidth(f.c_str()) + 1;
    if ((millis() / 500) % 2 == 0) canvas.fillRect(cx, my + 56, 2, 15, C_TEXT);
    int bw = (mw - 30) / 2;
    canvas.fillRoundRect(mx + 10, my + 88, bw, 30, 6, C_FAINT);
    textCenter("Cancel", mx + 10 + bw / 2, my + 94, C_TEXT, F_MAIN);
    addHit(mx + 10, my + 88, bw, 30, [](bool) { modalCancel(); });
    canvas.fillRoundRect(mx + 20 + bw, my + 88, bw, 30, 6, C_ACCENT);
    textCenter("OK", mx + 20 + bw + bw / 2, my + 94, C_TEXT, F_MAIN);
    addHit(mx + 20 + bw, my + 88, bw, 30, [](bool) { modalSubmit(); });
  } else if (modal.type == Modal::Emoji) {
    const int cols = 8, cell = 34, cellH = 26;
    const int rowsN = (emoji_count() + cols - 1) / cols;
    int mw = cols * cell + 16, mh = rowsN * cellH + 34;
    int mx = (W - mw) / 2, my = (H - mh) / 2;
    if (my < 0) my = 0;
    canvas.fillRoundRect(mx, my, mw, mh, 10, C_HEADER);
    canvas.drawRoundRect(mx, my, mw, mh, 10, C_FAINT);
    addHit(mx, my, mw, mh, [](bool) {});
    text(modal.title, mx + 10, my + 6, C_TEXT, F_SMALL);
    text("close", mx + mw - 10, my + 6, C_ACCENT, F_SMALL, textdatum_t::top_right);
    addHit(mx + mw - 60, my, 60, 26, [](bool) { closeModal(); });
    for (int i = 0; i < emoji_count(); i++) {
      int cx = mx + 8 + (i % cols) * cell, cy = my + 28 + (i / cols) * cellH;
      if (i == modal.sel) canvas.fillRoundRect(cx, cy, cell - 2, cellH - 2, 5, C_SEL);
      emoji_draw(i, cx + (cell - 2 - 16) / 2, cy + (cellH - 2 - 16) / 2);
      addHit(cx, cy, cell - 2, cellH - 2, [i](bool) { insertEmoji(i); });
    }
  }
}

static int totalUnread() { return tabUnread(T_CONTACTS) + tabUnread(T_CHANNELS) + tabUnread(T_ROOMS); }

static void drawHoldRing(int cx, int cy, int r, uint32_t ms) {
  float f = std::min(1.0f, ms / 3000.0f);
  canvas.drawCircle(cx, cy, r, C_FAINT);
  if (f > 0.01f) canvas.fillArc(cx, cy, r, r - 5, 270.0f, 270.0f + 360.0f * f, C_ACCENT);
}

static void drawLock() {
  canvas.fillScreen(C_BG);
  int cx = W / 2;
  // padlock
  canvas.fillRoundRect(cx - 22, 58, 44, 36, 6, C_DIM);
  canvas.fillArc(cx, 58, 17, 12, 180, 360, C_DIM);
  canvas.fillRect(cx - 17, 56, 5, 4, C_DIM);
  canvas.fillRect(cx + 12, 56, 5, 4, C_DIM);
  canvas.fillCircle(cx, 74, 5, C_BG);
  canvas.fillRect(cx - 2, 76, 5, 9, C_BG);
  textCenter("Locked", cx, 104, C_TEXT, F_BIG);
  int u = totalUnread();
  std::string msg = u ? std::to_string(u) + (u == 1 ? " new message" : " new messages") : "No new messages";
  textCenter(msg, cx, 132, u ? C_ACCENT : C_DIM, F_MAIN);
  uint32_t ms;
  if (input_click_held_ms(ms) && ms > 150) {
    drawHoldRing(cx, 190, 22, ms);
    textCenter("Keep holding...", cx, 220, C_DIM, F_SMALL);
  } else {
    textCenter("Hold the trackball 3 seconds to unlock", cx, 196, C_DIM, F_SMALL);
  }
  LinkState s = ble_state();
  uint16_t col = s == LinkState::Ready ? C_OK : C_BAD;
  canvas.fillCircle(10, 10, 4, col);
  char b[8];
  snprintf(b, sizeof(b), "%d%%", board_batt_percent());
  text(b, W - 6, 2, C_DIM, F_SMALL, textdatum_t::top_right);
}

static void render() {
  hits.clear();
  if (locked) {
    drawLock();
    display_push();
    return;
  }
  canvas.fillScreen(C_BG);
  switch (screen) {
    case Screen::Picker: drawPicker(); break;
    case Screen::Connecting: drawConnecting(); break;
    case Screen::Main: drawMain(); break;
    case Screen::Chat: drawChat(); break;
    case Screen::Repeater: drawRepeater(); break;
    case Screen::Heard: drawHeard(); break;
  }
  drawModal();
  drawToast();
  uint32_t ms;
  if (input_click_held_ms(ms) && ms > LONG_HOLD_HINT_MS) {
    canvas.fillRoundRect(W / 2 - 70, 80, 140, 84, 10, C_HEADER);
    drawHoldRing(W / 2, 112, 20, ms);
    textCenter(ms < 3000 ? "Keep holding to lock" : "Locking", W / 2, 140, C_DIM, F_SMALL);
  }
  display_push();
}

// ------------------------------------------------------------------
// Navigation
// ------------------------------------------------------------------
static void goPicker() {
  autoReconnect = false;
  LinkState ls = ble_state();
  if (ls == LinkState::Connecting || ls == LinkState::Pairing) cancelConnect = true;
  if (ls == LinkState::Ready) ble_disconnect();
  mesh_on_disconnected();
  mesh_set_open_conv("");
  screen = Screen::Picker;
  pickerSel = pickerTop = 0;
  ble_start_scan(8000);
  needRedraw = true;
}

static void startConnect(const std::string& addr, uint8_t type, const std::string& name) {
  connAddr = addr;
  connType = type;
  connName = name;
  cancelConnect = false;
  screen = Screen::Connecting;
  ble_connect_async(addr, type, settings_pin_for(addr));
  needRedraw = true;
}

static void openChatContact(const Contact& c) {
  chat = ChatTarget();
  chat.channel = false;
  memcpy(chat.pub, c.pub, 32);
  chat.type = c.type;
  chat.title = c.name;
  chat.key = mesh_conv_key(c.pub);
  draft.clear();
  chatScroll = 0;
  mesh_set_open_conv(chat.key);
  screen = Screen::Chat;
  if (c.type == ADV_TYPE_ROOM && mesh_login_phase(c.pub) != LoginPhase::Ok) {
    mesh_login(c, settings_password_for(c.pub));
  }
  needRedraw = true;
}

static void openChatChannel(int idx) {
  chat = ChatTarget();
  chat.channel = true;
  chat.chIdx = idx;
  chat.title = mesh_channels()[idx].name;
  chat.key = mesh_channel_key(idx);
  draft.clear();
  chatScroll = 0;
  mesh_set_open_conv(chat.key);
  screen = Screen::Chat;
  needRedraw = true;
}

static void openRepeater(const Contact& c) {
  memcpy(rptPub, c.pub, 32);
  rptSel = 0;
  screen = Screen::Repeater;
  needRedraw = true;
}

static void leaveToMain() {
  mesh_set_open_conv("");
  screen = Screen::Main;
  needRedraw = true;
}

static void askPassword(const Contact& c, std::function<void()> after) {
  Contact copy = c;
  openPrompt(std::string("Password for ") + c.name, "Leave empty for guest access", settings_password_for(c.pub), false,
             true, [copy, after](const std::string& pw) {
               settings_set_password(copy.pub, pw);
               if (after) after();
             });
}

static void confirmRemove(const Contact& c) {
  Contact copy = c;
  openMenu(std::string("Remove ") + c.name + "?", {"Cancel", "Remove"}, [copy](int i) {
    if (i == 1) {
      mesh_remove_contact(copy);
      toast(std::string("Removed ") + copy.name);
      if (screen == Screen::Chat || screen == Screen::Repeater) leaveToMain();
    }
  });
}

// Options for a contact. "extra" items go first (chat adds reply / emoji).
static void contactOptions(const Contact& c, std::vector<std::string> extra = {},
                           std::function<void(const std::string&)> onExtra = nullptr) {
  Contact copy = c;
  std::vector<std::string> items = extra;
  items.push_back(c.fav() ? "Remove from favorites" : "Add to favorites");
  if (c.type == ADV_TYPE_ROOM) items.push_back("Set password");
  items.push_back("Reset route");
  items.push_back(std::string("Remove ") +
                  (c.type == ADV_TYPE_ROOM ? "room" : c.type == ADV_TYPE_REPEATER ? "repeater" : "contact"));
  items.push_back("Cancel");
  openMenu(c.name, items, [copy, items, onExtra](int i) {
    const std::string& it = items[i];
    if (it == "Add to favorites") {
      mesh_set_favorite(copy, true);
      toast("Added to favorites");
    } else if (it == "Remove from favorites") {
      mesh_set_favorite(copy, false);
      toast("Removed from favorites");
    } else if (it == "Set password") {
      askPassword(copy, [copy]() { mesh_login(copy, settings_password_for(copy.pub)); });
    } else if (it == "Reset route") {
      mesh_reset_path(copy);
      toast("Route reset - next message will search");
    } else if (it.rfind("Remove ", 0) == 0) {
      confirmRemove(copy);
    } else if (it != "Cancel" && onExtra) {
      onExtra(it);
    }
  });
}

static void doNodeAction(int a) {
  switch (a) {
    case NA_ADD:
      heardSel = heardTop = 0;
      screen = Screen::Heard;
      break;
    case NA_ADVERT_LOCAL:
      mesh_send_advert(false);
      toast("Hello sent to nearby nodes");
      break;
    case NA_ADVERT_FLOOD:
      mesh_send_advert(true);
      toast("Hello sent to the whole mesh");
      break;
    case NA_REFRESH:
      mesh_refresh_contacts();
      toast("Refreshing...");
      break;
    case NA_SPEED: {
      uint8_t s = (input_trackball_speed() + 1) % 3;
      input_set_trackball_speed(s);
      settings_set_trackball_speed(s);
      break;
    }
    case NA_TIMEOUT:
      timeoutIdx = (timeoutIdx + 1) % 4;
      settings_set_screen_timeout(timeoutIdx);
      break;
    case NA_LOCK:
      locked = true;
      closeModal();
      break;
    case NA_SWITCH:
      openMenu("Switch node?", {"Cancel", "Disconnect"}, [](int i) {
        if (i == 1) {
          settings_clear_last_node();
          goPicker();
        }
      });
      break;
  }
  needRedraw = true;
}

static void openRow(int t, int idx) {
  auto rows = buildRows(t);
  if (idx < 0 || idx >= (int)rows.size()) return;
  const Row& r = rows[idx];
  if (r.kind == RK_CHANNEL) openChatChannel(r.ref);
  else if (r.kind == RK_ACTION) doNodeAction(r.ref);
  else if (r.kind == RK_CONTACT) {
    const Contact* c = mesh_find_contact(r.pub, 32);
    if (!c) return;
    search[t].clear();
    if (c->type == ADV_TYPE_REPEATER) openRepeater(*c);
    else openChatContact(*c);
  }
  needRedraw = true;
}

static void rowOptions(int t, int idx) {
  auto rows = buildRows(t);
  if (idx < 0 || idx >= (int)rows.size()) return;
  const Row& r = rows[idx];
  if (r.kind == RK_CONTACT) {
    const Contact* c = mesh_find_contact(r.pub, 32);
    if (c) contactOptions(*c);
  }
}

// Hold-click / "..." menu inside a chat
static void chatMenu() {
  std::vector<std::string> extra;
  if (chat.channel || chat.type == ADV_TYPE_ROOM) {
    Conversation& cv = mesh_conv(chat.key);
    std::vector<std::string> names;
    for (int i = (int)cv.msgs.size() - 1; i >= 0 && names.size() < 4; i--) {
      const ChatMsg& m = cv.msgs[i];
      if (m.out || m.from.empty()) continue;
      if (std::find(names.begin(), names.end(), m.from) == names.end()) names.push_back(m.from);
    }
    for (auto& n : names) extra.push_back("Reply to " + n);
  }
  extra.push_back("Insert emoji");
  std::function<void(const std::string&)> onExtra = [](const std::string& it) {
    if (it == "Insert emoji") openEmojiPicker();
    else if (it.rfind("Reply to ", 0) == 0) addMention(it.substr(9));
  };
  if (chat.channel) {
    extra.push_back("Cancel");
    std::vector<std::string> items = extra;
    openMenu(chat.title, items, [items, onExtra](int i) {
      if (items[i] != "Cancel") onExtra(items[i]);
    });
  } else {
    const Contact* c = chatContact();
    if (c) contactOptions(*c, extra, onExtra);
  }
}

static void repeaterAction(int i) {
  const Contact* c = mesh_find_contact(rptPub, 32);
  if (!c) return;
  Contact copy = *c;
  switch (i) {
    case 0: mesh_ping(copy, settings_password_for(copy.pub)); break;
    case 1: askPassword(copy, nullptr); break;
    case 2:
      mesh_set_favorite(copy, !copy.fav());
      toast(copy.fav() ? "Removed from favorites" : "Added to favorites");
      break;
    case 3: confirmRemove(copy); break;
  }
  needRedraw = true;
}

// ------------------------------------------------------------------
// Input
// ------------------------------------------------------------------
static bool handleTouch(const InputEvent& ev) {
  if (ev.key != Key::Tap && ev.key != Key::LongTap) return false;
  bool lp = ev.key == Key::LongTap;
  for (int i = (int)hits.size() - 1; i >= 0; i--) {
    const Hit& h = hits[i];
    if (ev.x >= h.x && ev.x < h.x + h.w && ev.y >= h.y && ev.y < h.y + h.h) {
      auto fn = h.fn;  // copy: the callback may rebuild hits
      fn(lp);
      needRedraw = true;
      return true;
    }
  }
  // long press on an empty part of a chat opens the chat menu
  if (lp && screen == Screen::Chat && modal.type == Modal::None) chatMenu();
  needRedraw = true;
  return true;
}

static void handleModalKey(const InputEvent& ev) {
  if (modal.type == Modal::Menu) {
    int n = modal.items.size();
    if (ev.key == Key::Up) modal.sel = (modal.sel + n - 1) % n;
    else if (ev.key == Key::Down) modal.sel = (modal.sel + 1) % n;
    else if (ev.key == Key::Left || ev.key == Key::Backspace) modalCancel();
    else if (ev.key == Key::Click || ev.key == Key::Enter) modalPick(modal.sel);
  } else if (modal.type == Modal::Prompt) {
    if (ev.key == Key::Char) {
      if (!modal.digitsOnly || isdigit((unsigned char)ev.ch)) {
        if (modal.text.size() < 32) modal.text += ev.ch;
      }
    } else if (ev.key == Key::Backspace) {
      if (!modal.text.empty()) modal.text.pop_back();
    } else if (ev.key == Key::Enter || ev.key == Key::Click) {
      modalSubmit();
    } else if (ev.key == Key::Left) {
      modalCancel();
    }
  } else if (modal.type == Modal::Emoji) {
    int n = emoji_count(), cols = 8;
    if (ev.key == Key::Left) modal.sel = (modal.sel + n - 1) % n;
    else if (ev.key == Key::Right) modal.sel = (modal.sel + 1) % n;
    else if (ev.key == Key::Up) modal.sel = (modal.sel - cols + n) % n;
    else if (ev.key == Key::Down) modal.sel = (modal.sel + cols) % n;
    else if (ev.key == Key::Click || ev.key == Key::Enter) insertEmoji(modal.sel);
    else if (ev.key == Key::Backspace) closeModal();
  }
  needRedraw = true;
}

static void dragList(int dy, int& s, int count) {
  // finger down = later rows (like pulling the list toward you)
  dragAccum -= dy;
  while (dragAccum <= -ROW_H / 2) {
    dragAccum += ROW_H / 2;
    if (s < count - 1) s++;
  }
  while (dragAccum >= ROW_H / 2) {
    dragAccum -= ROW_H / 2;
    if (s > 0) s--;
  }
}

static void handlePicker(const InputEvent& ev) {
  int n = sortedNodes().size() + 1;
  if (ev.key == Key::Up && pickerSel > 0) pickerSel--;
  else if (ev.key == Key::Down && pickerSel < n - 1) pickerSel++;
  else if (ev.key == Key::Click || ev.key == Key::Enter) pickerActivate(pickerSel);
  else if (ev.key == Key::Drag) dragList(ev.dy, pickerSel, n);
  needRedraw = true;
}

static void handleMain(const InputEvent& ev) {
  auto rows = buildRows(tab);
  int& s = sel[tab];
  switch (ev.key) {
    case Key::Left: tab = (tab + T_COUNT - 1) % T_COUNT; break;
    case Key::Right: tab = (tab + 1) % T_COUNT; break;
    case Key::Up: if (s > 0) s--; break;
    case Key::Down: if (s < (int)rows.size() - 1) s++; break;
    case Key::Drag: dragList(ev.dy, s, rows.size()); break;
    case Key::Click:
    case Key::Enter: openRow(tab, s); break;
    case Key::LongClick: rowOptions(tab, s); break;
    case Key::Char:
      if (tabSearchable(tab) && search[tab].size() < 20) {
        search[tab] += ev.ch;
        s = 0;
        top[tab] = 0;
      }
      break;
    case Key::Backspace:
      if (!search[tab].empty()) {
        search[tab].pop_back();
        s = 0;
        top[tab] = 0;
      }
      break;
    default: break;
  }
  needRedraw = true;
}

static void sendDraft() {
  if (draft.empty()) return;
  if (ble_state() != LinkState::Ready) {
    toast("Not connected to node");
    return;
  }
  if (chat.channel) {
    mesh_send_channel(chat.chIdx, draft);
  } else {
    const Contact* c = chatContact();
    if (!c) {
      toast("Contact no longer exists");
      return;
    }
    mesh_send_dm(*c, draft);
  }
  draft.clear();
  chatScroll = 0;
}

static void handleChat(const InputEvent& ev) {
  switch (ev.key) {
    case Key::Char:
      if (draft.size() < MAX_TEXT_LEN) draft += ev.ch;
      break;
    case Key::Backspace:
      if (draft.empty()) leaveToMain();
      else utf8_pop_back(draft);
      break;
    case Key::Enter:
    case Key::Click:
      sendDraft();
      break;
    case Key::Left:
      leaveToMain();
      break;
    case Key::Up:
      chatScroll++;
      break;
    case Key::Down:
      if (chatScroll > 0) chatScroll--;
      break;
    case Key::Drag:
      // finger up = older messages
      dragAccum -= ev.dy;
      while (dragAccum >= 30) {
        dragAccum -= 30;
        chatScroll++;
      }
      while (dragAccum <= -30) {
        dragAccum += 30;
        if (chatScroll > 0) chatScroll--;
      }
      break;
    case Key::LongClick:
      chatMenu();
      break;
    default: break;
  }
  needRedraw = true;
}

static void handleRepeater(const InputEvent& ev) {
  const Contact* c = mesh_find_contact(rptPub, 32);
  if (ev.key == Key::Left || ev.key == Key::Backspace) {
    leaveToMain();
    return;
  }
  if (!c) return;
  int n = repeaterItems(c).size();
  if (ev.key == Key::Up && rptSel > 0) rptSel--;
  else if (ev.key == Key::Down && rptSel < n - 1) rptSel++;
  else if (ev.key == Key::Click || ev.key == Key::Enter) repeaterAction(rptSel);
  else if (ev.key == Key::LongClick) contactOptions(*c);
  needRedraw = true;
}

static void handleHeard(const InputEvent& ev) {
  const auto& hs = mesh_heard();
  if (ev.key == Key::Left || ev.key == Key::Backspace) screen = Screen::Main;
  else if (ev.key == Key::Up && heardSel > 0) heardSel--;
  else if (ev.key == Key::Down && heardSel < (int)hs.size() - 1) heardSel++;
  else if (ev.key == Key::Click || ev.key == Key::Enter) heardAdd(heardSel);
  else if (ev.key == Key::Drag) dragList(ev.dy, heardSel, hs.size());
  needRedraw = true;
}

static void wake() {
  if (!asleep) return;
  asleep = false;
  tft.setBrightness(200);
  needRedraw = true;
}

static void sleepScreen() {
  if (asleep) return;
  asleep = true;
  tft.setBrightness(0);
}

void ui_handle(const InputEvent& ev) {
  // any input wakes the screen; that first input is not acted on
  if (asleep) {
    wake();
    if (ev.key != Key::LockHold) return;
  }
  if (ev.key == Key::LockHold) {
    locked = !locked;
    if (locked) closeModal();
    else toast("Unlocked");
    needRedraw = true;
    return;
  }
  if (locked) {
    needRedraw = true;
    return;
  }
  if (ev.key != Key::Drag) dragAccum = 0;
  if (handleTouch(ev)) return;
  if (modal.type != Modal::None) {
    if (ev.key != Key::Drag) handleModalKey(ev);
    return;
  }
  switch (screen) {
    case Screen::Picker: handlePicker(ev); break;
    case Screen::Connecting:
      if (ev.key == Key::Click || ev.key == Key::Enter) goPicker();
      break;
    case Screen::Main: handleMain(ev); break;
    case Screen::Chat: handleChat(ev); break;
    case Screen::Repeater: handleRepeater(ev); break;
    case Screen::Heard: handleHeard(ev); break;
  }
}

// ------------------------------------------------------------------
// Link state machine + periodic redraw
// ------------------------------------------------------------------
static void onLinkChange(LinkState s) {
  if (cancelConnect && s != LinkState::Connecting && s != LinkState::Pairing) {
    cancelConnect = false;
    if (s == LinkState::Ready) ble_disconnect();
    if (screen == Screen::Picker) ble_start_scan(8000);
    needRedraw = true;
    return;
  }
  switch (s) {
    case LinkState::Ready:
      settings_set_last_node(connAddr, connType, connName);
      mesh_on_connected(connAddr);
      autoReconnect = true;
      if (screen == Screen::Connecting || screen == Screen::Picker) {
        screen = Screen::Main;
        tab = T_CONTACTS;
        wantFavTab = true;
      }
      toast(std::string("Connected to ") + connName);
      break;
    case LinkState::AuthFailed:
      autoReconnect = false;
      screen = Screen::Connecting;
      openPrompt("Enter node PIN", "Most nodes use 123456; nodes with a screen show it.", "", true, false,
                 [](const std::string& pin) {
                   uint32_t p = pin.empty() ? 123456 : strtoul(pin.c_str(), nullptr, 10);
                   settings_set_pin(connAddr, p);
                   startConnect(connAddr, connType, connName);
                 },
                 []() { goPicker(); });
      break;
    case LinkState::Failed:
      if (autoReconnect) {
        nextReconnectMs = millis() + 5000;
      } else {
        screen = Screen::Connecting;
        openMenu(std::string("Couldn't reach ") + connName, {"Try again", "Choose another node"}, [](int i) {
          if (i == 0) startConnect(connAddr, connType, connName);
          else goPicker();
        });
      }
      break;
    default: break;
  }
  needRedraw = true;
}

static const char* resetText(esp_reset_reason_t r) {
  switch (r) {
    case ESP_RST_POWERON: return "power on";
    case ESP_RST_SW: return "normal";
    case ESP_RST_PANIC: return "CRASH";
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT: return "FROZE (watchdog)";
    case ESP_RST_BROWNOUT: return "LOW POWER (brownout)";
    case ESP_RST_DEEPSLEEP: return "wake from sleep";
    case ESP_RST_USB: return "USB";
    default: return "other";
  }
}

void ui_init() {
  input_set_trackball_speed(settings_trackball_speed());
  timeoutIdx = settings_screen_timeout() % 4;
  esp_reset_reason_t rr = esp_reset_reason();
  restartReason = resetText(rr);
  if (rr == ESP_RST_PANIC || rr == ESP_RST_INT_WDT || rr == ESP_RST_TASK_WDT || rr == ESP_RST_WDT ||
      rr == ESP_RST_BROWNOUT)
    toast(std::string("T-Deck restarted: ") + restartReason);
  std::string addr, name;
  uint8_t type;
  if (settings_last_node(addr, type, name)) {
    startConnect(addr, type, name);
  } else {
    goPicker();
  }
  render();
}

void ui_tick() {
  static uint32_t lastFrame = 0;
  static uint32_t lastSlow = 0;
  uint32_t now = millis();

  LinkState s = ble_state();
  if (s != lastLink) {
    lastLink = s;
    onLinkChange(s);
  }
  if (ble_take_dropped()) {
    mesh_on_disconnected();
    toast(std::string("Lost node: ") + ble_reason_text(ble_last_disconnect_reason()) + " - reconnecting");
    nextReconnectMs = now + 2000;
  }
  if (autoReconnect && (s == LinkState::Idle || s == LinkState::Failed) && nextReconnectMs &&
      (int32_t)(now - nextReconnectMs) >= 0) {
    nextReconnectMs = 0;
    ble_connect_async(connAddr, connType, settings_pin_for(connAddr));
  }

  if (wantFavTab && mesh_loaded()) {
    wantFavTab = false;
    if (screen == Screen::Main && tab == T_CONTACTS && sel[T_CONTACTS] == 0) {
      for (auto& c : mesh_contacts())
        if (c.fav()) {
          tab = T_FAVS;
          break;
        }
    }
  }

  if (mesh_dirty()) needRedraw = true;

  uint32_t idle = now - input_last_activity();
  uint32_t limit = locked ? 15000 : TIMEOUTS_MS[timeoutIdx];
  if (!asleep && limit && idle > limit) sleepScreen();
  if (asleep) return;  // nothing to draw

  uint32_t held;
  if (input_click_held_ms(held) && held > 150 && now - lastFrame > 60) needRedraw = true;

  if (now - lastSlow > 500) {
    lastSlow = now;
    bool blinking = screen == Screen::Chat || screen == Screen::Picker || screen == Screen::Repeater ||
                    modal.type == Modal::Prompt || (screen == Screen::Main && !search[tab].empty());
    if (blinking || (!toastText.empty() && now < toastUntil + 600)) needRedraw = true;
  }
  if (needRedraw && now - lastFrame > 30) {
    needRedraw = false;
    lastFrame = now;
    render();
  }
}
