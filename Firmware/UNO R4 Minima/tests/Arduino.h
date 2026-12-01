#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
using std::min;
constexpr int LOW = 0, HIGH = 1, INPUT_PULLUP = 2, OUTPUT = 3;
uint32_t millis();
int digitalRead(uint8_t);
void pinMode(uint8_t, int);
void digitalWrite(uint8_t, int);
void delay(unsigned);
struct HardwareID { uint32_t unique_id_words[4]; };
const HardwareID *R_BSP_UniqueIdGet();
