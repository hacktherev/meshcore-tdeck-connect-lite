#include "input.h"
#include <Wire.h>
#include "board.h"

// ------------------------------------------------------------------
// Event queue
// ------------------------------------------------------------------
static InputEvent pending[16];
static uint8_t pendHead = 0, pendTail = 0;
static uint32_t lastActivity = 0;

static void push(const InputEvent& e) {
  uint8_t next = (pendTail + 1) % 16;
  if (next == pendHead) return;
  pending[pendTail] = e;
  pendTail = next;
  lastActivity = millis();
}
static void pushKey(Key k, char c = 0) {
  InputEvent e;
  e.key = k;
  e.ch = c;
  push(e);
}

// ------------------------------------------------------------------
// Trackball: every roll makes edges on one of four pins
// ------------------------------------------------------------------
static volatile uint32_t tbCount[4] = {0, 0, 0, 0};  // up, down, left, right
static uint32_t tbSeen[4] = {0, 0, 0, 0};
static uint32_t tbLastEdgeMs[4] = {0, 0, 0, 0};
static void IRAM_ATTR isrUp() { tbCount[0]++; }
static void IRAM_ATTR isrDown() { tbCount[1]++; }
static void IRAM_ATTR isrLeft() { tbCount[2]++; }
static void IRAM_ATTR isrRight() { tbCount[3]++; }

// edges needed per step, per speed setting   {vertical, horizontal}
static const uint8_t SPEED_TABLE[3][2] = {{6, 8}, {4, 6}, {2, 4}};
static uint8_t tbSpeed = 0;

void input_set_trackball_speed(uint8_t s) { tbSpeed = s > 2 ? 2 : s; }
uint8_t input_trackball_speed() { return tbSpeed; }

static void scanTrackball() {
  static const Key dirs[4] = {Key::Up, Key::Down, Key::Left, Key::Right};
  static uint32_t lastRaw[4] = {0, 0, 0, 0};
  uint32_t now = millis();
  for (int i = 0; i < 4; i++) {
    uint32_t th = SPEED_TABLE[tbSpeed][i < 2 ? 0 : 1];
    uint32_t c = tbCount[i];
    if (c != lastRaw[i]) {
      lastRaw[i] = c;
      tbLastEdgeMs[i] = now;
    }
    while (c - tbSeen[i] >= th) {
      tbSeen[i] += th;
      pushKey(dirs[i]);
    }
    // forget partial movement after a pause so stray edges don't add up
    if (now - tbLastEdgeMs[i] > 350) tbSeen[i] = c;
  }
}

// ------------------------------------------------------------------
// Trackball click
// ------------------------------------------------------------------
static bool clickDown = false;
static uint32_t clickStart = 0;
static bool lockFired = false;
static const uint32_t LONG_PRESS_MS = 600;
static const uint32_t LOCK_HOLD_MS = 3000;

// Short press = Click, 0.6-3 s = LongClick (on release), 3 s = LockHold (while held)
static void scanClick() {
  bool down = digitalRead(pins::TB_CLICK) == LOW;
  uint32_t now = millis();
  if (down && !clickDown) {
    clickDown = true;
    clickStart = now;
    lockFired = false;
  } else if (down && clickDown) {
    if (!lockFired && now - clickStart >= LOCK_HOLD_MS) {
      lockFired = true;
      pushKey(Key::LockHold);
    }
  } else if (!down && clickDown) {
    clickDown = false;
    uint32_t held = now - clickStart;
    if (lockFired) return;
    if (held >= LONG_PRESS_MS) pushKey(Key::LongClick);
    else if (held > 30) pushKey(Key::Click);
  }
}

bool input_click_held_ms(uint32_t& ms) {
  if (!clickDown || lockFired) return false;
  ms = millis() - clickStart;
  return true;
}

// ------------------------------------------------------------------
// Keyboard (ESP32-C3 on I2C 0x55, sends one ASCII byte per read)
// ------------------------------------------------------------------
static bool kbPresent = false;
static uint32_t lastKbPoll = 0;

static void scanKeyboard() {
  if (!kbPresent) return;
  uint32_t now = millis();
  if (now - lastKbPoll < 15) return;
  lastKbPoll = now;
  if (Wire.requestFrom(pins::KB_ADDR, (uint8_t)1) != 1) return;
  int c = Wire.read();
  if (c <= 0) return;
  if (c == 0x0D || c == 0x0A) pushKey(Key::Enter);
  else if (c == 0x08) pushKey(Key::Backspace);
  else if (c >= 32 && c < 127) pushKey(Key::Char, (char)c);
}

// ------------------------------------------------------------------
// Touch (GT911 on the same I2C bus)
// ------------------------------------------------------------------
// Raw touch is in the panel's native portrait coordinates (240 x 320).
// Our screen is landscape (rotation 1). Flip these if taps land in the wrong place.
#ifndef TOUCH_SWAP_XY
#define TOUCH_SWAP_XY 1
#endif
#ifndef TOUCH_MIRROR_X
#define TOUCH_MIRROR_X 0
#endif
#ifndef TOUCH_MIRROR_Y
#define TOUCH_MIRROR_Y 1
#endif

static uint8_t gtAddr = 0;
static uint32_t lastTouchPoll = 0;
static bool touching = false;
static int16_t tStartX, tStartY, tLastX, tLastY, tDragY;
static uint32_t tStartMs = 0;
static bool tLongFired = false, tDragging = false;

static bool gtRead(uint16_t reg, uint8_t* buf, uint8_t n) {
  Wire.beginTransmission(gtAddr);
  Wire.write(reg >> 8);
  Wire.write(reg & 0xFF);
  if (Wire.endTransmission() != 0) return false;
  if (Wire.requestFrom(gtAddr, n) != n) return false;
  for (uint8_t i = 0; i < n; i++) buf[i] = Wire.read();
  return true;
}
static void gtWrite(uint16_t reg, uint8_t v) {
  Wire.beginTransmission(gtAddr);
  Wire.write(reg >> 8);
  Wire.write(reg & 0xFF);
  Wire.write(v);
  Wire.endTransmission();
}

static void mapTouch(int16_t rx, int16_t ry, int16_t& sx, int16_t& sy) {
  int16_t x = rx, y = ry;
  if (TOUCH_SWAP_XY) { x = ry; y = rx; }
  if (TOUCH_MIRROR_X) x = 319 - x;
  if (TOUCH_MIRROR_Y) y = 239 - y;
  if (x < 0) x = 0;
  if (x > 319) x = 319;
  if (y < 0) y = 0;
  if (y > 239) y = 239;
  sx = x;
  sy = y;
}

static void scanTouch() {
  if (!gtAddr) return;
  uint32_t now = millis();
  if (now - lastTouchPoll < 20) return;
  lastTouchPoll = now;

  uint8_t st;
  if (!gtRead(0x814E, &st, 1)) return;
  bool fresh = st & 0x80;
  uint8_t n = st & 0x0F;
  bool down = touching;
  int16_t sx = tLastX, sy = tLastY;
  if (fresh) {
    if (n > 0) {
      uint8_t p[8];
      if (gtRead(0x814F, p, 8)) {
        int16_t rx = p[1] | (p[2] << 8);
        int16_t ry = p[3] | (p[4] << 8);
        mapTouch(rx, ry, sx, sy);
        down = true;
      }
    } else {
      down = false;
    }
    gtWrite(0x814E, 0);
  }

  if (down && !touching) {
    touching = true;
    tStartX = tLastX = sx;
    tStartY = tLastY = tDragY = sy;
    tStartMs = now;
    tLongFired = tDragging = false;
  } else if (down && touching) {
    tLastX = sx;
    tLastY = sy;
    if (!tDragging && abs(sy - tStartY) > 12) tDragging = true;
    if (tDragging) {
      int16_t d = sy - tDragY;
      if (abs(d) >= 6) {
        InputEvent e;
        e.key = Key::Drag;
        e.dy = d;
        e.x = sx;
        e.y = sy;
        push(e);
        tDragY = sy;
      }
    } else if (!tLongFired && now - tStartMs > LONG_PRESS_MS && abs(sx - tStartX) < 12) {
      tLongFired = true;
      InputEvent e;
      e.key = Key::LongTap;
      e.x = tStartX;
      e.y = tStartY;
      push(e);
    }
  } else if (!down && touching) {
    touching = false;
    if (!tDragging && !tLongFired && abs(tLastX - tStartX) < 14 && abs(tLastY - tStartY) < 14) {
      InputEvent e;
      e.key = Key::Tap;
      e.x = tStartX;
      e.y = tStartY;
      push(e);
    }
  }
}

// ------------------------------------------------------------------
void input_init() {
  Wire.begin(pins::I2C_SDA, pins::I2C_SCL);
  Wire.setClock(400000);
  // keyboard MCU needs a moment after power on
  for (int i = 0; i < 10 && !kbPresent; i++) {
    Wire.beginTransmission(pins::KB_ADDR);
    kbPresent = (Wire.endTransmission() == 0);
    if (!kbPresent) delay(100);
  }
  // GT911 answers on 0x5D or 0x14 depending on how it was reset
  const uint8_t addrs[2] = {0x5D, 0x14};
  for (uint8_t a : addrs) {
    Wire.beginTransmission(a);
    if (Wire.endTransmission() == 0) {
      gtAddr = a;
      break;
    }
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

bool input_poll(InputEvent& ev) {
  scanTrackball();
  scanClick();
  scanKeyboard();
  scanTouch();
  if (pendHead == pendTail) return false;
  ev = pending[pendHead];
  pendHead = (pendHead + 1) % 16;
  return true;
}

uint32_t input_last_activity() { return lastActivity; }
bool input_has_touch() { return gtAddr != 0; }
