#include "display.h"

LGFX_TDeck tft;
LGFX_Sprite canvas(&tft);

void display_init() {
  tft.init();
  tft.setRotation(TDECK_ROTATION);
  tft.setBrightness(200);
  tft.fillScreen(TFT_BLACK);

  canvas.setPsram(true);
  canvas.setColorDepth(16);
  canvas.createSprite(tft.width(), tft.height());
}

void display_push() { canvas.pushSprite(0, 0); }
