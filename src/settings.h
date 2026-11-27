#pragma once
#include <Arduino.h>
#include <string>

// Small things remembered across reboots (ESP32 NVS).
void settings_init();

bool settings_last_node(std::string& addr, uint8_t& type, std::string& name);
void settings_set_last_node(const std::string& addr, uint8_t type, const std::string& name);
void settings_clear_last_node();

uint32_t settings_pin_for(const std::string& addr);  // 123456 if never set
void settings_set_pin(const std::string& addr, uint32_t pin);

uint8_t settings_trackball_speed();
void settings_set_trackball_speed(uint8_t s);

std::string settings_password_for(const uint8_t* pubKey);  // "" if never set
void settings_set_password(const uint8_t* pubKey, const std::string& pw);
