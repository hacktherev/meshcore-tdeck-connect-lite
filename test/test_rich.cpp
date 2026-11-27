#include "richtext.h"
#include <cstdio>
FakeCanvas canvas;
static lgfx::IFont F;
int main() {
  std::string tests[] = {
    "hello", "", "@[Bob] hi 😀😀 there", "😂😂😂😂😂😂😂😂😂😂😂😂😂😂😂😂😂😂😂😂😂😂",
    "averyveryveryveryveryveryveryveryveryverylongwordwithnospaces", "👍🏽 skin tone ❤️ heart", "\xF0\x9F", "\xE2", "@[unterminated",
    "line1\nline2\n\n", "ünïcödé text 中文", std::string(400, 'a'), "@[x]@[y]@[z]"};
  for (auto& t : tests) {
    for (int w : {1, 10, 30, 200}) {
      auto lines = rich_wrap(t, w, &F);
      std::string f = rich_fit(t, w, &F);
      rich_draw(t, 0, 0, 0, &F);
      rich_width(t, &F);
      (void)lines; (void)f;
    }
    std::string d = t;
    while (!d.empty()) utf8_pop_back(d);
  }
  for (int i = 0; i < emoji_count(); i++) { auto s = emoji_utf8(i); if (rich_width(s, &F) != 18) printf("emoji %d width %d\n", i, rich_width(s, &F)); }
  auto l = rich_wrap("@[Bob] hi 😀 there friend", 60, &F);
  for (auto& x : l) printf("[%s] ", x.c_str());
  puts("\nRICH OK");
}
