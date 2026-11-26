#pragma once
#define LGFX_USE_V1
#include <LovyanGFX.hpp>
#include "board.h"

// If the picture is upside down on your unit, change to 3.
#ifndef TDECK_ROTATION
#define TDECK_ROTATION 1
#endif
// If colours look inverted (white background shows black), flip this.
#ifndef TDECK_INVERT
#define TDECK_INVERT true
#endif

class LGFX_TDeck : public lgfx::LGFX_Device {
  lgfx::Panel_ST7789 _panel;
  lgfx::Bus_SPI _bus;
  lgfx::Light_PWM _light;

 public:
  LGFX_TDeck() {
    {
      auto cfg = _bus.config();
      cfg.spi_host = SPI2_HOST;
      cfg.spi_mode = 0;
      cfg.freq_write = 40000000;
      cfg.freq_read = 16000000;
      cfg.spi_3wire = false;
      cfg.use_lock = true;
      cfg.dma_channel = SPI_DMA_CH_AUTO;
      cfg.pin_sclk = pins::SPI_SCK;
      cfg.pin_mosi = pins::SPI_MOSI;
      cfg.pin_miso = pins::SPI_MISO;
      cfg.pin_dc = pins::TFT_DC;
      _bus.config(cfg);
      _panel.setBus(&_bus);
    }
    {
      auto cfg = _panel.config();
      cfg.pin_cs = pins::TFT_CS;
      cfg.pin_rst = -1;
      cfg.pin_busy = -1;
      cfg.panel_width = 240;
      cfg.panel_height = 320;
      cfg.offset_x = 0;
      cfg.offset_y = 0;
      cfg.offset_rotation = 0;
      cfg.readable = false;
      cfg.invert = TDECK_INVERT;
      cfg.rgb_order = false;
      cfg.dlen_16bit = false;
      cfg.bus_shared = true;
      _panel.config(cfg);
    }
    {
      auto cfg = _light.config();
      cfg.pin_bl = pins::TFT_BL;
      cfg.invert = false;
      cfg.freq = 12000;
      cfg.pwm_channel = 7;
      _light.config(cfg);
      _panel.setLight(&_light);
    }
    setPanel(&_panel);
  }
};

extern LGFX_TDeck tft;
extern LGFX_Sprite canvas;

void display_init();
void display_push();
