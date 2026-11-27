#pragma once
#include <Arduino.h>

enum class Key : uint8_t {
  None, Up, Down, Left, Right, Click, LongClick, Char, Enter, Backspace,
  Tap,       // touch: x,y
  LongTap,   // touch held: x,y
  Drag,      // touch drag: dy = pixels moved since last Drag (+ = finger moved down)
  LockHold   // trackball held down for 3 seconds
};

struct InputEvent {
  Key key = Key::None;
  char ch = 0;
  int16_t x = 0, y = 0, dy = 0;
};

// Trackball speed: 0 = slow, 1 = normal, 2 = fast
void input_set_trackball_speed(uint8_t s);
uint8_t input_trackball_speed();

void input_init();
bool input_poll(InputEvent& ev);
uint32_t input_last_activity();
bool input_has_touch();
// true while the trackball is being held (for the lock progress ring)
bool input_click_held_ms(uint32_t& ms);
