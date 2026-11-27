#pragma once
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <string>
extern uint32_t fake_ms;
inline uint32_t millis() { return fake_ms; }
