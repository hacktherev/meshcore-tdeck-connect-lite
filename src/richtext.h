#pragma once
#include <string>
#include <vector>
#include "display.h"

// Text drawing that understands UTF-8, our built-in emoji, and @[Name] mentions.

int emoji_count();
uint32_t emoji_codepoint(int i);
std::string emoji_utf8(int i);
void emoji_draw(int i, int x, int y);

int rich_width(const std::string& s, const lgfx::IFont* font);
// draws with top-left at x,y; mentions drawn in mentionColor
void rich_draw(const std::string& s, int x, int y, uint16_t color, const lgfx::IFont* font,
               uint16_t mentionColor = 0xFEA0);
std::string rich_fit(const std::string& s, int maxW, const lgfx::IFont* font);
std::vector<std::string> rich_wrap(const std::string& s, int maxW, const lgfx::IFont* font);

// remove the last whole UTF-8 character
void utf8_pop_back(std::string& s);
