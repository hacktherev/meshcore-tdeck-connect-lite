#pragma once
#include <Arduino.h>

// LilyGo T-Deck / T-Deck Plus pin map
namespace pins {
constexpr int POWER_ON  = 10;  // peripheral power (keyboard, radio, etc.)
constexpr int TFT_BL    = 42;
constexpr int TFT_CS    = 12;
constexpr int TFT_DC    = 11;
constexpr int SPI_SCK   = 40;
constexpr int SPI_MOSI  = 41;
constexpr int SPI_MISO  = 38;
constexpr int SD_CS     = 39;
constexpr int LORA_CS   = 9;
constexpr int LORA_RST  = 17;
constexpr int LORA_BUSY = 13;
constexpr int I2C_SDA   = 18;
constexpr int I2C_SCL   = 8;
constexpr uint8_t KB_ADDR = 0x55;
constexpr int TB_UP     = 3;
constexpr int TB_DOWN   = 15;
constexpr int TB_LEFT   = 1;
constexpr int TB_RIGHT  = 2;
constexpr int TB_CLICK  = 0;
constexpr int BAT_ADC   = 4;
}

void board_init();
uint16_t board_batt_mv();
int board_batt_percent();
