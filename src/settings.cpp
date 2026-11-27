#include "settings.h"
#include <Preferences.h>

static Preferences prefs;

static std::string hashKey(char prefix, const std::string& s) {
  uint32_t h = 2166136261u;  // FNV-1a
  for (char c : s) {
    h ^= (uint8_t)c;
    h *= 16777619u;
  }
  char buf[12];
  snprintf(buf, sizeof(buf), "%c%08lx", prefix, (unsigned long)h);
  return buf;
}

static std::string keyKey(char prefix, const uint8_t* pub) {
  char buf[12];
  snprintf(buf, sizeof(buf), "%c%02x%02x%02x%02x", prefix, pub[0], pub[1], pub[2], pub[3]);
  return buf;
}

void settings_init() { prefs.begin("mclite", false); }

bool settings_last_node(std::string& addr, uint8_t& type, std::string& name) {
  String a = prefs.getString("lastAddr", "");
  if (a.length() == 0) return false;
  addr = a.c_str();
  type = prefs.getUChar("lastType", 0);
  name = prefs.getString("lastName", "").c_str();
  return true;
}

void settings_set_last_node(const std::string& addr, uint8_t type, const std::string& name) {
  prefs.putString("lastAddr", addr.c_str());
  prefs.putUChar("lastType", type);
  prefs.putString("lastName", name.c_str());
}

void settings_clear_last_node() { prefs.remove("lastAddr"); }

uint32_t settings_pin_for(const std::string& addr) {
  return prefs.getULong(hashKey('p', addr).c_str(), 123456);
}

void settings_set_pin(const std::string& addr, uint32_t pin) {
  prefs.putULong(hashKey('p', addr).c_str(), pin);
}

std::string settings_password_for(const uint8_t* pubKey) {
  return prefs.getString(keyKey('w', pubKey).c_str(), "").c_str();
}

void settings_set_password(const uint8_t* pubKey, const std::string& pw) {
  prefs.putString(keyKey('w', pubKey).c_str(), pw.c_str());
}

uint8_t settings_trackball_speed() { return prefs.getUChar("tbSpeed", 0); }
void settings_set_trackball_speed(uint8_t s) { prefs.putUChar("tbSpeed", s); }
uint8_t settings_screen_timeout() { return prefs.getUChar("scrTo", 1); }
void settings_set_screen_timeout(uint8_t i) { prefs.putUChar("scrTo", i); }
