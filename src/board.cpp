#include "board.h"
#include <SPI.h>

// The T-Deck's own LoRa radio is not used by this app (we talk to a separate
// node over Bluetooth), so we put the SX1262 into sleep to save power.
static void radio_sleep() {
  pinMode(pins::LORA_RST, OUTPUT);
  digitalWrite(pins::LORA_RST, LOW);
  delay(2);
  digitalWrite(pins::LORA_RST, HIGH);
  pinMode(pins::LORA_BUSY, INPUT);
  uint32_t t0 = millis();
  while (digitalRead(pins::LORA_BUSY) == HIGH && millis() - t0 < 50) delay(1);

  SPI.begin(pins::SPI_SCK, pins::SPI_MISO, pins::SPI_MOSI);
  SPI.beginTransaction(SPISettings(1000000, MSBFIRST, SPI_MODE0));
  digitalWrite(pins::LORA_CS, LOW);
  SPI.transfer(0x84);  // SX126x SetSleep
  SPI.transfer(0x00);  // cold start, no RTC wakeup
  digitalWrite(pins::LORA_CS, HIGH);
  SPI.endTransaction();
  SPI.end();
}

void board_init() {
  pinMode(pins::POWER_ON, OUTPUT);
  digitalWrite(pins::POWER_ON, HIGH);

  // keep every chip on the shared SPI bus deselected
  pinMode(pins::SD_CS, OUTPUT);
  digitalWrite(pins::SD_CS, HIGH);
  pinMode(pins::LORA_CS, OUTPUT);
  digitalWrite(pins::LORA_CS, HIGH);
  pinMode(pins::TFT_CS, OUTPUT);
  digitalWrite(pins::TFT_CS, HIGH);

  delay(100);
  radio_sleep();

  analogReadResolution(12);
}

uint16_t board_batt_mv() {
  uint32_t sum = 0;
  for (int i = 0; i < 8; i++) sum += analogReadMilliVolts(pins::BAT_ADC);
  return (uint16_t)((sum / 8) * 2);  // 1:2 divider
}

int board_batt_percent() {
  int mv = board_batt_mv();
  int pct = (mv - 3300) * 100 / (4150 - 3300);
  if (pct < 0) pct = 0;
  if (pct > 100) pct = 100;
  return pct;
}
