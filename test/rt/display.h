#pragma once
#include <cstdint>
#include <cstring>
#include <string>
namespace lgfx { struct IFont {}; }
enum class textdatum_t { top_left };
struct FakeCanvas {
  void setFont(const lgfx::IFont*) {}
  int textWidth(const char* s) { return 7 * (int)strlen(s); }
  int fontHeight() { return 18; }
  void setTextDatum(textdatum_t) {}
  void setTextColor(uint16_t) {}
  void drawString(const char*, int, int) {}
  void pushImage(int, int, int, int, const uint16_t*, uint16_t) {}
  void drawRect(int, int, int, int, uint16_t) {}
};
extern FakeCanvas canvas;
