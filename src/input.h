#pragma once
#include <Arduino.h>

enum class Key : uint8_t { None, Up, Down, Left, Right, Click, LongClick, Char, Enter, Backspace };

struct InputEvent {
  Key key = Key::None;
  char ch = 0;
};

void input_init();
bool input_poll(InputEvent& ev);
uint32_t input_last_activity();
