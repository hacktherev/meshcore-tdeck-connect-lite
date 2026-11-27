#include "richtext.h"
#include "emoji_data.h"

static const int EMOJI_ADV = EMOJI_SIZE + 2;

int emoji_count() { return EMOJI_COUNT; }
uint32_t emoji_codepoint(int i) { return EMOJI_TABLE[i].cp; }

static int emojiIndex(uint32_t cp) {
  for (int i = 0; i < EMOJI_COUNT; i++)
    if (EMOJI_TABLE[i].cp == cp) return i;
  return -1;
}

static void putUtf8(std::string& out, uint32_t cp) {
  if (cp < 0x80) out += (char)cp;
  else if (cp < 0x800) { out += (char)(0xC0 | (cp >> 6)); out += (char)(0x80 | (cp & 0x3F)); }
  else if (cp < 0x10000) {
    out += (char)(0xE0 | (cp >> 12));
    out += (char)(0x80 | ((cp >> 6) & 0x3F));
    out += (char)(0x80 | (cp & 0x3F));
  } else {
    out += (char)(0xF0 | (cp >> 18));
    out += (char)(0x80 | ((cp >> 12) & 0x3F));
    out += (char)(0x80 | ((cp >> 6) & 0x3F));
    out += (char)(0x80 | (cp & 0x3F));
  }
}

std::string emoji_utf8(int i) {
  std::string s;
  putUtf8(s, EMOJI_TABLE[i].cp);
  return s;
}

void emoji_draw(int i, int x, int y) {
  if (i < 0 || i >= EMOJI_COUNT) return;
  canvas.pushImage(x, y, EMOJI_SIZE, EMOJI_SIZE, EMOJI_TABLE[i].px, (uint16_t)EMOJI_KEY);
}

// decode one UTF-8 codepoint starting at s[i]; advances i
static uint32_t nextCp(const std::string& s, size_t& i) {
  uint8_t c = s[i];
  uint32_t cp;
  int extra;
  if (c < 0x80) { i++; return c; }
  if ((c & 0xE0) == 0xC0) { cp = c & 0x1F; extra = 1; }
  else if ((c & 0xF0) == 0xE0) { cp = c & 0x0F; extra = 2; }
  else if ((c & 0xF8) == 0xF0) { cp = c & 0x07; extra = 3; }
  else { i++; return '?'; }
  i++;
  for (int k = 0; k < extra && i < s.size(); k++, i++) {
    if ((s[i] & 0xC0) != 0x80) return '?';
    cp = (cp << 6) | (s[i] & 0x3F);
  }
  return cp;
}

static bool invisibleCp(uint32_t cp) {
  return cp == 0xFE0F || cp == 0xFE0E || cp == 0x200D || (cp >= 0x1F3FB && cp <= 0x1F3FF);
}

// Walks the string as a list of pieces: plain ASCII runs, emoji, mentions, unknown glyphs.
struct Piece {
  enum Kind { Text, Emoji, Mention, Box } kind;
  std::string text;
  int emoji = -1;
};

static std::vector<Piece> split(const std::string& s) {
  std::vector<Piece> out;
  std::string run;
  auto flush = [&]() {
    if (!run.empty()) {
      out.push_back({Piece::Text, run, -1});
      run.clear();
    }
  };
  size_t i = 0;
  while (i < s.size()) {
    // @[Name] mention
    if (s[i] == '@' && i + 1 < s.size() && s[i + 1] == '[') {
      size_t close = s.find(']', i + 2);
      if (close != std::string::npos && close - i < 40) {
        flush();
        out.push_back({Piece::Mention, "@" + s.substr(i + 2, close - i - 2), -1});
        i = close + 1;
        continue;
      }
    }
    uint32_t cp = nextCp(s, i);
    if (cp < 0x80) {
      run += (char)cp;
    } else if (invisibleCp(cp)) {
      // skip
    } else {
      int e = emojiIndex(cp);
      flush();
      if (e >= 0) out.push_back({Piece::Emoji, "", e});
      else if (cp >= 0xA0 && cp < 0x100) {  // Latin-1: show the closest plain letter
        out.push_back({Piece::Text, std::string(1, '?'), -1});
      } else {
        out.push_back({Piece::Box, "", -1});
      }
    }
  }
  flush();
  return out;
}

static int pieceWidth(const Piece& p) {
  switch (p.kind) {
    case Piece::Text:
    case Piece::Mention: return canvas.textWidth(p.text.c_str());
    case Piece::Emoji: return EMOJI_ADV;
    case Piece::Box: return 10;
  }
  return 0;
}

int rich_width(const std::string& s, const lgfx::IFont* font) {
  canvas.setFont(font);
  int w = 0;
  for (auto& p : split(s)) w += pieceWidth(p);
  return w;
}

void rich_draw(const std::string& s, int x, int y, uint16_t color, const lgfx::IFont* font, uint16_t mentionColor) {
  canvas.setFont(font);
  canvas.setTextDatum(textdatum_t::top_left);
  int h = canvas.fontHeight();
  int ey = y + (h - EMOJI_SIZE) / 2;
  if (ey < y - 2) ey = y - 2;
  for (auto& p : split(s)) {
    switch (p.kind) {
      case Piece::Text:
        canvas.setTextColor(color);
        canvas.drawString(p.text.c_str(), x, y);
        break;
      case Piece::Mention:
        canvas.setTextColor(mentionColor);
        canvas.drawString(p.text.c_str(), x, y);
        break;
      case Piece::Emoji:
        emoji_draw(p.emoji, x + 1, ey);
        break;
      case Piece::Box:
        canvas.drawRect(x + 1, y + 2, 8, h - 6, color);
        break;
    }
    x += pieceWidth(p);
  }
}

void utf8_pop_back(std::string& s) {
  if (s.empty()) return;
  size_t i = s.size() - 1;
  while (i > 0 && ((uint8_t)s[i] & 0xC0) == 0x80) i--;
  s.erase(i);
  // also drop a dangling variation selector / joiner
  while (s.size() >= 3) {
    size_t j = s.size() - 3;
    if ((uint8_t)s[j] == 0xEF && (uint8_t)s[j + 1] == 0xB8 && (uint8_t)s[j + 2] == 0x8F) s.erase(j);
    else break;
  }
}

std::string rich_fit(const std::string& s, int maxW, const lgfx::IFont* font) {
  if (rich_width(s, font) <= maxW) return s;
  std::string t = s;
  while (!t.empty() && rich_width(t + "...", font) > maxW) utf8_pop_back(t);
  return t + "...";
}

// split into words at spaces, keeping mentions/emoji intact
std::vector<std::string> rich_wrap(const std::string& s, int maxW, const lgfx::IFont* font) {
  std::vector<std::string> lines;
  std::string line, word;
  auto flushWord = [&]() {
    if (word.empty()) return;
    std::string cand = line.empty() ? word : line + " " + word;
    if (rich_width(cand, font) <= maxW) {
      line = cand;
    } else {
      if (!line.empty()) lines.push_back(line);
      line.clear();
      // break very long words at character boundaries
      while (rich_width(word, font) > maxW) {
        std::string head = word;
        while (head.size() > 1 && rich_width(head, font) > maxW) utf8_pop_back(head);
        if (head.empty()) break;
        lines.push_back(head);
        word = word.substr(head.size());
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
