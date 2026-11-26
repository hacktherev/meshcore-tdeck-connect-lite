// Dead simple UI.
//   Trackball up/down  = move     left/right = switch tab / go back
//   Click              = open     Hold click = options
//   Keyboard           = type     Enter = send     Backspace (empty) = back
#include "ui.h"
#include <algorithm>
#include <functional>
#include "ble_link.h"
#include "board.h"
#include "display.h"
#include "mesh_client.h"
#include "settings.h"

// ------------------------------------------------------------------
// Look
// ------------------------------------------------------------------
static const int W = 320, H = 240;
static const int HEADER_H = 28;
static const int FOOTER_H = 16;
static const int ROW_H = 38;

static const uint16_t C_BG = 0x0000;
static const uint16_t C_HEADER = 0x10A2;   // dark grey-blue
static const uint16_t C_TEXT = 0xFFFF;
static const uint16_t C_DIM = 0x9CF3;      // light grey
static const uint16_t C_FAINT = 0x4208;    // dark grey
static const uint16_t C_ACCENT = 0x2D7F;   // blue
static const uint16_t C_SEL = 0x1B0F;      // selection fill
static const uint16_t C_OK = 0x3666;       // green
static const uint16_t C_WARN = 0xFD20;     // orange
static const uint16_t C_BAD = 0xF186;      // red
static const uint16_t C_STAR = 0xFEA0;     // yellow
static const uint16_t C_BUBBLE_IN = 0x2945;
static const uint16_t C_BUBBLE_OUT = 0x1AF0;

static const lgfx::IFont* F_BIG = &fonts::FreeSansBold9pt7b;
static const lgfx::IFont* F_MAIN = &fonts::FreeSans9pt7b;
static const lgfx::IFont* F_SMALL = &fonts::Font2;

// ------------------------------------------------------------------
// State
// ------------------------------------------------------------------
enum class Screen { Picker, Connecting, Main, Chat, Repeater, Heard };
enum Tab { T_FAVS, T_CONTACTS, T_CHANNELS, T_ROOMS, T_REPEATERS, T_NODE, T_COUNT };
static const char* TAB_NAMES[T_COUNT] = {"Favorites", "Contacts", "Channels", "Rooms", "Repeaters", "Node"};

static Screen screen = Screen::Picker;
static int tab = T_CONTACTS;
static int sel[T_COUNT] = {0};
static int top[T_COUNT] = {0};
static bool needRedraw = true;

// picker / connection
static int pickerSel = 0, pickerTop = 0;
static std::string connAddr, connName;
static uint8_t connType = 0;
static bool autoReconnect = false;
static uint32_t nextReconnectMs = 0;
static bool wantFavTab = false;
static bool cancelConnect = false;  // user backed out while a connect was running
static LinkState lastLink = LinkState::Idle;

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
// Modal (options menu, confirm, text prompt)
// ------------------------------------------------------------------
struct Modal {
  enum Type { None, Menu, Prompt } type = None;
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

static void closeModal() {
  modal.type = Modal::None;
  needRedraw = true;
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

// Cut a string so it fits in maxW pixels, adding "..."
static std::string fit(const std::string& s, int maxW, const lgfx::IFont* font) {
  canvas.setFont(font);
  if (canvas.textWidth(s.c_str()) <= maxW) return s;
  std::string t = s;
  while (!t.empty() && canvas.textWidth((t + "...").c_str()) > maxW) t.pop_back();
  return t + "...";
}

static std::vector<std::string> wrap(const std::string& s, int maxW, const lgfx::IFont* font) {
  canvas.setFont(font);
  std::vector<std::string> lines;
  std::string line, word;
  auto flushWord = [&]() {
    if (word.empty()) return;
    std::string cand = line.empty() ? word : line + " " + word;
    if (canvas.textWidth(cand.c_str()) <= maxW) {
      line = cand;
    } else {
      if (!line.empty()) lines.push_back(line);
      line.clear();
      // break very long words
      while (canvas.textWidth(word.c_str()) > maxW) {
        size_t n = word.size();
        while (n > 1 && canvas.textWidth(word.substr(0, n).c_str()) > maxW) n--;
        lines.push_back(word.substr(0, n));
        word = word.substr(n);
      }
      line = word;
    }
    word.clear();
  };
  for (char c : s) {
    if (c == ' ' || c == '\n') {
      flushWord();
      if (c == '\n') {
        lines.push_back(line);
        line.clear();
      }
    } else {
      word += c;
    }
  }
  flushWord();
  if (!line.empty() || lines.empty()) lines.push_back(line);
  return lines;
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

static void drawLinkBadge() {
  // right side of header: link dot + T-Deck battery
  LinkState s = ble_state();
  uint16_t col = s == LinkState::Ready ? C_OK : (s == LinkState::Connecting || s == LinkState::Pairing) ? C_WARN : C_BAD;
  char b[8];
  snprintf(b, sizeof(b), "%d%%", board_batt_percent());
  text(b, W - 6, 7, C_DIM, F_SMALL, textdatum_t::top_right);
  canvas.setFont(F_SMALL);
  int bw = canvas.textWidth(b);
  canvas.fillCircle(W - 14 - bw, 14, 4, col);
}

static void drawHeader(const std::string& title, bool tabs) {
  canvas.fillRect(0, 0, W, HEADER_H, C_HEADER);
  if (tabs) {
    text("<", 6, 6, C_DIM, F_BIG);
    text(title, 22, 6, C_TEXT, F_BIG);
    canvas.setFont(F_BIG);
    int tw = canvas.textWidth(title.c_str());
    text(">", 28 + tw, 6, C_DIM, F_BIG);
    // tab dots
    int x0 = 48 + tw;
    for (int i = 0; i < T_COUNT; i++)
      canvas.fillCircle(x0 + i * 9, 14, i == tab ? 3 : 2, i == tab ? C_ACCENT : C_FAINT);
  } else {
    text(fit(title, W - 90, F_BIG), 8, 6, C_TEXT, F_BIG);
  }
  drawLinkBadge();
}

static void drawFooter(const std::string& hint) {
  canvas.fillRect(0, H - FOOTER_H, W, FOOTER_H, C_HEADER);
  text(hint, W / 2, H - FOOTER_H + 1, C_DIM, F_SMALL, textdatum_t::top_center);
}

static void drawBadge(int xRight, int yMid, int n) {
  if (n <= 0) return;
  char b[6];
  snprintf(b, sizeof(b), "%d", n > 99 ? 99 : n);
  canvas.setFont(F_SMALL);
  int w = std::max(18, (int)canvas.textWidth(b) + 10);
  canvas.fillRoundRect(xRight - w, yMid - 9, w, 18, 9, C_BAD);
  text(b, xRight - w / 2, yMid - 7, C_TEXT, F_SMALL, textdatum_t::top_center);
}

static void drawStar(int cx, int cy, uint16_t col) {
  // simple 5-point star
  float r1 = 7, r2 = 3;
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

static void drawToast() {
  if (toastText.empty() || millis() > toastUntil) return;
  canvas.setFont(F_MAIN);
  int w = canvas.textWidth(toastText.c_str()) + 24;
  if (w > W - 20) w = W - 20;
  int x = (W - w) / 2, y = H - FOOTER_H - 36;
  canvas.fillRoundRect(x, y, w, 28, 8, C_ACCENT);
  text(fit(toastText, w - 16, F_MAIN), W / 2, y + 6, C_TEXT, F_MAIN, textdatum_t::top_center);
}

// ------------------------------------------------------------------
// Rows for the main tabs
// ------------------------------------------------------------------
enum RowKind { RK_CONTACT, RK_CHANNEL, RK_ACTION, RK_INFO };
enum NodeAction { NA_ADD, NA_ADVERT_LOCAL, NA_ADVERT_FLOOD, NA_REFRESH, NA_SWITCH };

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

static std::vector<Row> buildRows(int t) {
  std::vector<Row> rows;
  const auto& cs = mesh_contacts();
  switch (t) {
    case T_FAVS:
      for (auto& c : cs)
        if (c.fav()) rows.push_back(contactRow(c, true));
      sortRows(rows);
      break;
    case T_CONTACTS:
    case T_ROOMS:
    case T_REPEATERS: {
      uint8_t want = t == T_CONTACTS ? ADV_TYPE_CHAT : t == T_ROOMS ? ADV_TYPE_ROOM : ADV_TYPE_REPEATER;
      for (auto& c : cs)
        if (c.type == want || (t == T_CONTACTS && c.type == ADV_TYPE_SENSOR)) rows.push_back(contactRow(c, false));
      sortRows(rows);
      break;
    }
    case T_CHANNELS: {
      const ChannelInfo* ch = mesh_channels();
      for (int i = 0; i < mesh_max_channels(); i++) {
        if (!ch[i].used) continue;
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

      Row add;
      add.kind = RK_ACTION;
      add.ref = NA_ADD;
      add.title = "Add contacts";
      size_t n = mesh_heard().size();
      add.sub = n ? std::to_string(n) + " new node" + (n == 1 ? "" : "s") + " heard" : "Nothing new heard yet";
      add.badge = (int)n;
      rows.push_back(add);

      Row a1;
      a1.kind = RK_ACTION;
      a1.ref = NA_ADVERT_LOCAL;
      a1.title = "Say hello (nearby)";
      a1.sub = "Advert to nodes in direct range";
      rows.push_back(a1);

      Row a2;
      a2.kind = RK_ACTION;
      a2.ref = NA_ADVERT_FLOOD;
      a2.title = "Say hello (whole mesh)";
      a2.sub = "Advert through all repeaters";
      rows.push_back(a2);

      Row rf;
      rf.kind = RK_ACTION;
      rf.ref = NA_REFRESH;
      rf.title = "Refresh lists";
      rf.sub = "Reload contacts from the node";
      rows.push_back(rf);

      Row sw;
      sw.kind = RK_ACTION;
      sw.ref = NA_SWITCH;
      sw.title = "Switch node";
      sw.sub = "Disconnect and pick another node";
      rows.push_back(sw);
      break;
    }
  }
  return rows;
}

static const char* emptyText(int t) {
  switch (t) {
    case T_FAVS: return "No favorites yet.|Hold click on anyone to add them here.";
    case T_CONTACTS: return "No contacts yet.|New people show up after they advert.|See Node > Add contacts.";
    case T_CHANNELS: return "No channels on this node.";
    case T_ROOMS: return "No rooms yet.|Rooms show up after they advert.";
    case T_REPEATERS: return "No repeaters yet.|They show up after they advert.";
    default: return "";
  }
}

static void drawRows(const std::vector<Row>& rows, int& s, int& tp, const char* empty) {
  int y0 = HEADER_H;
  int visible = (H - HEADER_H - FOOTER_H) / ROW_H;
  if (rows.empty()) {
    if (!mesh_loaded() && screen == Screen::Main) {
      text("Loading...", W / 2, 100, C_DIM, F_MAIN, textdatum_t::top_center);
      return;
    }
    std::string e = empty;
    int y = 80;
    size_t p = 0;
    while (true) {
      size_t bar = e.find('|', p);
      std::string line = e.substr(p, bar == std::string::npos ? std::string::npos : bar - p);
      text(line, W / 2, y, p == 0 ? C_TEXT : C_DIM, F_MAIN, textdatum_t::top_center);
      y += 24;
      if (bar == std::string::npos) break;
      p = bar + 1;
    }
    return;
  }
  if (s >= (int)rows.size()) s = rows.size() - 1;
  if (s < 0) s = 0;
  if (s < tp) tp = s;
  if (s >= tp + visible) tp = s - visible + 1;
  if (tp < 0) tp = 0;

  for (int i = 0; i < visible && tp + i < (int)rows.size(); i++) {
    const Row& r = rows[tp + i];
    int y = y0 + i * ROW_H;
    bool isSel = (tp + i) == s;
    if (isSel) canvas.fillRect(0, y, W, ROW_H, C_SEL);
    int x = 10;
    if (r.star) {
      drawStar(x + 6, y + 12, C_STAR);
      x += 18;
    }
    int rightPad = r.badge > 0 ? 40 : 10;
    uint16_t titleCol = r.kind == RK_INFO ? C_ACCENT : C_TEXT;
    text(fit(r.title, W - x - rightPad, r.kind == RK_INFO ? F_BIG : F_MAIN), x, y + 3, titleCol,
         r.kind == RK_INFO ? F_BIG : F_MAIN);
    text(fit(r.sub, W - 20 - rightPad + 10, F_SMALL), 10, y + 21, C_DIM, F_SMALL);
    drawBadge(W - 10, y + ROW_H / 2, r.badge);
    canvas.drawFastHLine(0, y + ROW_H - 1, W, C_FAINT);
  }
  // scrollbar
  if ((int)rows.size() > visible) {
    int areaH = visible * ROW_H;
    int barH = std::max(12, areaH * visible / (int)rows.size());
    int barY = y0 + (areaH - barH) * tp / std::max(1, (int)rows.size() - visible);
    canvas.fillRect(W - 3, barY, 3, barH, C_FAINT);
  }
}

// ------------------------------------------------------------------
// Screens: draw
// ------------------------------------------------------------------
static void drawPicker() {
  drawHeader("Choose your node", false);
  auto nodes = ble_scan_results();
  std::sort(nodes.begin(), nodes.end(), [](const FoundNode& a, const FoundNode& b) { return a.rssi > b.rssi; });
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
  again.sub = ble_scanning() ? "Make sure your node is powered on" : "Click to look for nodes again";
  rows.push_back(again);
  drawRows(rows, pickerSel, pickerTop, "");
  drawFooter("Click: connect    Turn on Bluetooth on your node");
}

static void drawConnecting() {
  drawHeader("Connecting", false);
  LinkState s = ble_state();
  const char* line = s == LinkState::Pairing ? "Pairing..." : "Connecting...";
  if (autoReconnect && s != LinkState::Connecting && s != LinkState::Pairing) line = "Waiting to reconnect...";
  text(fit(connName, W - 20, F_BIG), W / 2, 80, C_TEXT, F_BIG, textdatum_t::top_center);
  text(line, W / 2, 112, C_DIM, F_MAIN, textdatum_t::top_center);
  drawFooter("Click: choose a different node");
}

static void drawMain() {
  drawHeader(TAB_NAMES[tab], true);
  auto rows = buildRows(tab);
  drawRows(rows, sel[tab], top[tab], emptyText(tab));
  if (tab == T_NODE) drawFooter("Click: do it     Left/Right: tabs");
  else if (rows.empty()) drawFooter("Roll left/right to switch tabs");
  else drawFooter(tab == T_REPEATERS ? "Click: open  Hold: options  L/R: tabs" : "Click: chat  Hold: options  L/R: tabs");
}

static const Contact* chatContact() { return chat.channel ? nullptr : mesh_find_contact(chat.pub, 32); }

static void drawChat() {
  // header with back hint
  canvas.fillRect(0, 0, W, HEADER_H, C_HEADER);
  text("<", 6, 6, C_DIM, F_BIG);
  text(fit(chat.title, W - 130, F_BIG), 22, 6, C_TEXT, F_BIG);
  std::string sub;
  if (!chat.channel) {
    const Contact* c = chatContact();
    if (c) sub = hopsText(c->hops());
    if (chat.type == ADV_TYPE_ROOM) {
      LoginPhase lp = mesh_login_phase(chat.pub);
      sub = lp == LoginPhase::Ok ? "logged in" : lp == LoginPhase::Pending ? "logging in..." : lp == LoginPhase::Failed ? "login failed" : sub;
    }
  }
  canvas.setFont(F_BIG);
  int tw = canvas.textWidth(fit(chat.title, W - 130, F_BIG).c_str());
  text(sub, 30 + tw, 9, C_DIM, F_SMALL);
  drawLinkBadge();

  // input box
  const int inH = 30;
  int inY = H - inH;
  canvas.fillRect(0, inY, W, inH, C_HEADER);
  canvas.drawRoundRect(4, inY + 3, W - 8, inH - 6, 6, C_FAINT);
  if (draft.empty()) {
    text("Type a message, Enter to send", 12, inY + 8, C_FAINT, F_MAIN);
  } else {
    canvas.setFont(F_MAIN);
    std::string shown = draft;
    while (canvas.textWidth(shown.c_str()) > W - 40) shown.erase(0, 1);
    text(shown, 12, inY + 7, C_TEXT, F_MAIN);
    int cx = 12 + canvas.textWidth(shown.c_str()) + 1;
    if ((millis() / 500) % 2 == 0) canvas.fillRect(cx, inY + 8, 2, 15, C_TEXT);
    char cnt[8];
    snprintf(cnt, sizeof(cnt), "%d", (int)(MAX_TEXT_LEN - draft.size()));
    text(cnt, W - 10, inY + 9, draft.size() > MAX_TEXT_LEN - 15 ? C_WARN : C_FAINT, F_SMALL, textdatum_t::top_right);
  }

  // messages, newest at the bottom
  Conversation& cv = mesh_conv(chat.key);
  int areaTop = HEADER_H + 2, areaBot = inY - 4;
  if (cv.msgs.empty()) {
    const char* e = chat.channel ? "No messages yet. Say hi!" : "No messages yet.";
    text(e, W / 2, 100, C_DIM, F_MAIN, textdatum_t::top_center);
    return;
  }
  if (chatScroll > (int)cv.msgs.size() - 1) chatScroll = cv.msgs.size() - 1;
  if (chatScroll < 0) chatScroll = 0;

  canvas.setClipRect(0, areaTop, W, areaBot - areaTop);
  int y = areaBot;
  const int maxBubble = W - 70;
  const int lineH = 18;
  bool showNames = chat.channel || chat.type == ADV_TYPE_ROOM;
  for (int i = (int)cv.msgs.size() - 1 - chatScroll; i >= 0 && y > areaTop; i--) {
    const ChatMsg& m = cv.msgs[i];
    auto lines = wrap(m.text, maxBubble - 16, F_MAIN);
    canvas.setFont(F_MAIN);
    int textW = 0;
    for (auto& l : lines) textW = std::max(textW, (int)canvas.textWidth(l.c_str()));
    int bw = textW + 16, bh = (int)lines.size() * lineH + 8;

    // status / name line under or above bubble
    std::string meta;
    uint16_t metaCol = C_FAINT;
    if (m.out) {
      switch (m.status) {
        case MS_SENDING: meta = "sending..."; break;
        case MS_SENT: meta = chat.channel ? "sent" : (m.ackDeadline ? "sent" : "sent (no reply yet)"); break;
        case MS_DELIVERED: meta = "delivered"; metaCol = C_OK; break;
        case MS_FAILED: meta = "not sent"; metaCol = C_BAD; break;
        default: break;
      }
    } else if (!chat.channel && m.hops >= 0) {
      meta = hopsText(m.hops);
    }
    if (!meta.empty()) {
      y -= 14;
      text(meta, m.out ? W - 8 : 8, y, metaCol, F_SMALL, m.out ? textdatum_t::top_right : textdatum_t::top_left);
    }
    y -= bh;
    int bx = m.out ? W - 6 - bw : 6;
    canvas.fillRoundRect(bx, y, bw, bh, 8, m.out ? C_BUBBLE_OUT : C_BUBBLE_IN);
    for (size_t li = 0; li < lines.size(); li++) text(lines[li], bx + 8, y + 4 + li * lineH, C_TEXT, F_MAIN);
    if (showNames && !m.out && !m.from.empty()) {
      y -= 15;
      text(fit(m.from, W - 20, F_SMALL), 10, y, C_ACCENT, F_SMALL);
    }
    y -= 6;
  }
  canvas.clearClipRect();
  if (chatScroll > 0) {
    canvas.fillRoundRect(W - 90, areaBot - 22, 84, 18, 9, C_ACCENT);
    text("newer below", W - 48, areaBot - 21, C_TEXT, F_SMALL, textdatum_t::top_center);
  }
}

static std::vector<std::string> repeaterItems(const Contact* c) {
  return {"Ping", "Set password", (c && c->fav()) ? "Remove from favorites" : "Add to favorites", "Remove repeater"};
}

static void drawRepeater() {
  const Contact* c = mesh_find_contact(rptPub, 32);
  canvas.fillRect(0, 0, W, HEADER_H, C_HEADER);
  text("<", 6, 6, C_DIM, F_BIG);
  text(fit(c ? c->name : "Repeater", W - 90, F_BIG), 22, 6, C_TEXT, F_BIG);
  drawLinkBadge();
  if (!c) {
    text("Repeater was removed.", W / 2, 100, C_DIM, F_MAIN, textdatum_t::top_center);
    drawFooter("Left: back");
    return;
  }
  std::string info = ago(c->lastAdvert);
  info = (info.empty() ? "" : "Heard " + info + "  -  ") + hopsText(c->hops());
  text(info, 10, HEADER_H + 6, C_DIM, F_SMALL);

  auto items = repeaterItems(c);
  int y = HEADER_H + 26;
  for (int i = 0; i < (int)items.size(); i++) {
    if (i == rptSel) canvas.fillRoundRect(6, y, W / 2 - 4, 28, 6, C_SEL);
    text(items[i], 14, y + 5, C_TEXT, F_MAIN);
    y += 30;
  }

  // ping result panel on the right
  const PingState& p = mesh_ping_state();
  int px = W / 2 + 10, py = HEADER_H + 30;
  bool mine = memcmp(p.prefix, c->pub, 6) == 0;
  if (!mine || p.phase == PingPhase::Idle) {
    text("Ping checks the", px, py, C_FAINT, F_SMALL);
    text("repeater is alive", px, py + 16, C_FAINT, F_SMALL);
    text("and how it's doing.", px, py + 32, C_FAINT, F_SMALL);
  } else if (p.phase == PingPhase::LoggingIn) {
    text("Logging in...", px, py, C_WARN, F_MAIN);
    text(std::to_string((millis() - p.startMs) / 1000) + " s", px, py + 22, C_DIM, F_SMALL);
  } else if (p.phase == PingPhase::WaitingStatus) {
    text("Waiting for reply...", px, py, C_WARN, F_MAIN);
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
  drawFooter("Click: choose    Left: back");
}

static void drawHeard() {
  drawHeader("Add contacts", false);
  std::vector<Row> rows;
  for (auto& c : mesh_heard()) {
    Row r = contactRow(c, true);
    r.badge = 0;
    rows.push_back(r);
  }
  drawRows(rows, heardSel, heardTop, "Nothing new heard yet.|Nodes appear here when they advert|and aren't in your contacts.");
  drawFooter("Click: add    Left: back");
}

static void drawModal() {
  if (modal.type == Modal::None) return;
  // dim background
  for (int y = 0; y < H; y += 2) canvas.drawFastHLine(0, y, W, C_BG);
  int mw = W - 40;
  if (modal.type == Modal::Menu) {
    int mh = 36 + (int)modal.items.size() * 30 + 8;
    int mx = 20, my = (H - mh) / 2;
    canvas.fillRoundRect(mx, my, mw, mh, 10, C_HEADER);
    canvas.drawRoundRect(mx, my, mw, mh, 10, C_FAINT);
    text(fit(modal.title, mw - 20, F_BIG), mx + 12, my + 8, C_TEXT, F_BIG);
    for (int i = 0; i < (int)modal.items.size(); i++) {
      int y = my + 34 + i * 30;
      if (i == modal.sel) canvas.fillRoundRect(mx + 6, y, mw - 12, 28, 6, C_SEL);
      uint16_t col = modal.items[i].rfind("Remove", 0) == 0 ? C_BAD : C_TEXT;
      text(modal.items[i], mx + 16, y + 5, col, F_MAIN);
    }
  } else {
    int mh = 120;
    int mx = 20, my = (H - mh) / 2 - 10;
    canvas.fillRoundRect(mx, my, mw, mh, 10, C_HEADER);
    canvas.drawRoundRect(mx, my, mw, mh, 10, C_FAINT);
    text(fit(modal.title, mw - 20, F_BIG), mx + 12, my + 8, C_TEXT, F_BIG);
    text(fit(modal.hint, mw - 20, F_SMALL), mx + 12, my + 32, C_DIM, F_SMALL);
    canvas.fillRoundRect(mx + 10, my + 54, mw - 20, 28, 6, C_BG);
    std::string shown = modal.secret ? std::string(modal.text.size(), '*') : modal.text;
    text(fit(shown, mw - 40, F_MAIN), mx + 18, my + 59, C_TEXT, F_MAIN);
    canvas.setFont(F_MAIN);
    int cx = mx + 18 + canvas.textWidth(fit(shown, mw - 40, F_MAIN).c_str()) + 1;
    if ((millis() / 500) % 2 == 0) canvas.fillRect(cx, my + 60, 2, 15, C_TEXT);
    text("Enter: OK     Left: cancel", mx + mw / 2, my + 92, C_DIM, F_SMALL, textdatum_t::top_center);
  }
}

static void render() {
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

static void contactOptions(const Contact& c) {
  Contact copy = c;
  std::vector<std::string> items;
  items.push_back(c.fav() ? "Remove from favorites" : "Add to favorites");
  if (c.type == ADV_TYPE_ROOM) items.push_back("Set password");
  items.push_back("Reset route");
  items.push_back(std::string("Remove ") + (c.type == ADV_TYPE_ROOM ? "room" : c.type == ADV_TYPE_REPEATER ? "repeater" : "contact"));
  items.push_back("Cancel");
  openMenu(c.name, items, [copy, items](int i) {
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

// ------------------------------------------------------------------
// Input
// ------------------------------------------------------------------
static void handleModal(const InputEvent& ev) {
  if (modal.type == Modal::Menu) {
    int n = modal.items.size();
    if (ev.key == Key::Up) modal.sel = (modal.sel + n - 1) % n;
    else if (ev.key == Key::Down) modal.sel = (modal.sel + 1) % n;
    else if (ev.key == Key::Left || ev.key == Key::Backspace) closeModal();
    else if (ev.key == Key::Click || ev.key == Key::Enter) {
      auto cb = modal.onPick;
      int s = modal.sel;
      closeModal();
      if (cb) cb(s);
    }
  } else if (modal.type == Modal::Prompt) {
    if (ev.key == Key::Char) {
      if (!modal.digitsOnly || isdigit((unsigned char)ev.ch)) {
        if (modal.text.size() < 32) modal.text += ev.ch;
      }
    } else if (ev.key == Key::Backspace) {
      if (!modal.text.empty()) modal.text.pop_back();
    } else if (ev.key == Key::Enter || ev.key == Key::Click) {
      auto cb = modal.onText;
      std::string t = modal.text;
      closeModal();
      if (cb) cb(t);
    } else if (ev.key == Key::Left) {
      auto cb = modal.onCancel;
      closeModal();
      if (cb) cb();
    }
  }
  needRedraw = true;
}

static void handlePicker(const InputEvent& ev) {
  auto nodes = ble_scan_results();
  std::sort(nodes.begin(), nodes.end(), [](const FoundNode& a, const FoundNode& b) { return a.rssi > b.rssi; });
  int n = nodes.size() + 1;
  if (ev.key == Key::Up && pickerSel > 0) pickerSel--;
  else if (ev.key == Key::Down && pickerSel < n - 1) pickerSel++;
  else if (ev.key == Key::Click || ev.key == Key::Enter) {
    if (pickerSel < (int)nodes.size()) {
      const FoundNode& f = nodes[pickerSel];
      startConnect(f.addr, f.addrType, f.name);
    } else if (!ble_scanning()) {
      ble_start_scan(8000);
    }
  }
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
    case Key::Click:
    case Key::Enter: {
      if (rows.empty() || s >= (int)rows.size()) break;
      const Row& r = rows[s];
      if (r.kind == RK_CHANNEL) openChatChannel(r.ref);
      else if (r.kind == RK_ACTION) doNodeAction(r.ref);
      else if (r.kind == RK_CONTACT) {
        const Contact* c = mesh_find_contact(r.pub, 32);
        if (!c) break;
        if (c->type == ADV_TYPE_REPEATER) openRepeater(*c);
        else openChatContact(*c);
      }
      break;
    }
    case Key::LongClick: {
      if (rows.empty() || s >= (int)rows.size()) break;
      const Row& r = rows[s];
      if (r.kind == RK_CONTACT) {
        const Contact* c = mesh_find_contact(r.pub, 32);
        if (c) contactOptions(*c);
      }
      break;
    }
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
      else draft.pop_back();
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
    case Key::LongClick:
      if (!chat.channel) {
        const Contact* c = chatContact();
        if (c) contactOptions(*c);
      }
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
  auto items = repeaterItems(c);
  if (ev.key == Key::Up && rptSel > 0) rptSel--;
  else if (ev.key == Key::Down && rptSel < (int)items.size() - 1) rptSel++;
  else if (ev.key == Key::Click || ev.key == Key::Enter) {
    Contact copy = *c;
    switch (rptSel) {
      case 0: mesh_ping(copy, settings_password_for(copy.pub)); break;
      case 1: askPassword(copy, nullptr); break;
      case 2:
        mesh_set_favorite(copy, !copy.fav());
        toast(copy.fav() ? "Removed from favorites" : "Added to favorites");
        break;
      case 3: confirmRemove(copy); break;
    }
  } else if (ev.key == Key::LongClick) {
    contactOptions(*c);
  }
  needRedraw = true;
}

static void handleHeard(const InputEvent& ev) {
  const auto& hs = mesh_heard();
  if (ev.key == Key::Left || ev.key == Key::Backspace) {
    screen = Screen::Main;
  } else if (ev.key == Key::Up && heardSel > 0) {
    heardSel--;
  } else if (ev.key == Key::Down && heardSel < (int)hs.size() - 1) {
    heardSel++;
  } else if ((ev.key == Key::Click || ev.key == Key::Enter) && heardSel < (int)hs.size()) {
    Contact c = hs[heardSel];
    mesh_add_heard(c);
    toast(std::string("Adding ") + c.name);
  }
  needRedraw = true;
}

void ui_handle(const InputEvent& ev) {
  if (modal.type != Modal::None) {
    handleModal(ev);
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
      mesh_on_connected();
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
      openPrompt("Enter node PIN", "Wrong PIN. Most nodes use 123456; nodes with a screen show it.", "", true, false,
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

void ui_init() {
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
    toast("Lost node - reconnecting");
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
  // blinking cursor, timers, scan results
  if (now - lastSlow > 500) {
    lastSlow = now;
    if (screen == Screen::Chat || screen == Screen::Picker || screen == Screen::Repeater ||
        modal.type == Modal::Prompt || (!toastText.empty() && now < toastUntil + 600))
      needRedraw = true;
  }
  if (needRedraw && now - lastFrame > 30) {
    needRedraw = false;
    lastFrame = now;
    render();
  }
}
