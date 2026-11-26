#include "input.h"
#include <Wire.h>
#include "board.h"

// Trackball: each roll produces edges on one of four pins.
static volatile uint32_t tbCount[4] = {0, 0, 0, 0};  // up, down, left, right
static uint32_t tbSeen[4] = {0, 0, 0, 0};
static uint32_t tbLastEdgeMs[4] = {0, 0, 0, 0};

static void IRAM_ATTR isrUp() { tbCount[0]++; }
static void IRAM_ATTR isrDown() { tbCount[1]++; }
static void IRAM_ATTR isrLeft() { tbCount[2]++; }
static void IRAM_ATTR isrRight() { tbCount[3]++; }

// How many edges make one step. Horizontal is less sensitive so tabs
// don't flip by accident while scrolling.
static const uint8_t TB_THRESHOLD[4] = {1, 1, 3, 3};

static bool kbPresent = false;
static uint32_t lastKbPoll = 0;

static bool clickDown = false;
static uint32_t clickStart = 0;
static bool longFired = false;
static const uint32_t LONG_PRESS_MS = 600;

static uint32_t lastActivity = 0;

static InputEvent pending[8];
static uint8_t pendHead = 0, pendTail = 0;
static void push(Key k, char c = 0) {
  uint8_t next = (pendTail + 1) % 8;
  if (next == pendHead) return;
  pending[pendTail].key = k;
  pending[pendTail].ch = c;
  pendTail = next;
  lastActivity = millis();
}

void input_init() {
  Wire.begin(pins::I2C_SDA, pins::I2C_SCL);
  // keyboard MCU needs a moment after power on
  for (int i = 0; i < 10 && !kbPresent; i++) {
    Wire.beginTransmission(pins::KB_ADDR);
    kbPresent = (Wire.endTransmission() == 0);
    if (!kbPresent) delay(100);
  }

  pinMode(pins::TB_UP, INPUT_PULLUP);
  pinMode(pins::TB_DOWN, INPUT_PULLUP);
  pinMode(pins::TB_LEFT, INPUT_PULLUP);
  pinMode(pins::TB_RIGHT, INPUT_PULLUP);
  pinMode(pins::TB_CLICK, INPUT_PULLUP);
  attachInterrupt(pins::TB_UP, isrUp, CHANGE);
  attachInterrupt(pins::TB_DOWN, isrDown, CHANGE);
  attachInterrupt(pins::TB_LEFT, isrLeft, CHANGE);
  attachInterrupt(pins::TB_RIGHT, isrRight, CHANGE);
  lastActivity = millis();
}

static void scanTrackball() {
  static const Key dirs[4] = {Key::Up, Key::Down, Key::Left, Key::Right};
  uint32_t now = millis();
  static uint32_t lastRaw[4] = {0, 0, 0, 0};
  for (int i = 0; i < 4; i++) {
    uint32_t c = tbCount[i];
    if (c != lastRaw[i]) {
      lastRaw[i] = c;
      tbLastEdgeMs[i] = now;
    }
    while (c - tbSeen[i] >= TB_THRESHOLD[i]) {
      tbSeen[i] += TB_THRESHOLD[i];
      push(dirs[i]);
    }
    // forget partial movement after a pause so stray edges don't add up
    if (now - tbLastEdgeMs[i] > 400) tbSeen[i] = c;
  }
}

static void scanClick() {
  bool down = digitalRead(pins::TB_CLICK) == LOW;
  uint32_t now = millis();
  if (down && !clickDown) {
    clickDown = true;
    clickStart = now;
    longFired = false;
  } else if (down && clickDown) {
    if (!longFired && now - clickStart >= LONG_PRESS_MS) {
      longFired = true;
      push(Key::LongClick);
    }
  } else if (!down && clickDown) {
    clickDown = false;
    if (!longFired && now - clickStart > 30) push(Key::Click);
  }
}

static void scanKeyboard() {
  if (!kbPresent) return;
  uint32_t now = millis();
  if (now - lastKbPoll < 15) return;
  lastKbPoll = now;
  if (Wire.requestFrom(pins::KB_ADDR, (uint8_t)1) != 1) return;
  int c = Wire.read();
  if (c <= 0) return;
  if (c == 0x0D || c == 0x0A) push(Key::Enter);
  else if (c == 0x08) push(Key::Backspace);
  else if (c >= 32 && c < 127) push(Key::Char, (char)c);
}

bool input_poll(InputEvent& ev) {
  scanTrackball();
  scanClick();
  scanKeyboard();
  if (pendHead == pendTail) return false;
  ev = pending[pendHead];
  pendHead = (pendHead + 1) % 8;
  return true;
}

uint32_t input_last_activity() { return lastActivity; }
