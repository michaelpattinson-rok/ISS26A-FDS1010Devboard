#pragma once
#include "UnoOLED.h"

namespace uno_panel {
constexpr uint8_t clickPin = 2;
constexpr uint32_t previewRate = 2000;

enum class Input : uint8_t { none, up, down, left, right, click, hold, back };
void resetClick(uint32_t now, bool down);
Input read(uint32_t now, bool live, bool down, int16_t vrx, int16_t vry, bool repeatVertical = true);
void reset(uint32_t hz);
void gap(unsigned count);
void samples(const uint16_t *words, unsigned count);
void dots(uint8_t row, uint8_t *columns, uint8_t page, bool focused);
void plot(uint8_t row, uint8_t *columns);
void plotLabel(char *text, size_t size);
void noise(uno_oled::Lines &lines);
uint32_t condition();
void quality(uno_oled::Lines &lines);
}
