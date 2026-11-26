// MeshCore T-Deck Connect Lite
// A simple screen + keyboard for a separate MeshCore companion node over Bluetooth.
#include <Arduino.h>
#include "ble_link.h"
#include "board.h"
#include "display.h"
#include "input.h"
#include "mesh_client.h"
#include "settings.h"
#include "ui.h"

void setup() {
  Serial.begin(115200);
  board_init();
  display_init();
  input_init();
  settings_init();
  ble_init();
  ui_init();
}

void loop() {
  mesh_loop();
  InputEvent ev;
  while (input_poll(ev)) ui_handle(ev);
  ui_tick();
  delay(5);
}
