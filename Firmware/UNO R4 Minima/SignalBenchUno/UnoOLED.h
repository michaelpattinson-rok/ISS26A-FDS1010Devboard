#pragma once
#include <Arduino.h>

namespace uno_oled {
using Lines = char[8][22];
void setup();
using Paint = void (*)(uint8_t row, uint8_t *columns);
void paintText(const char *text, unsigned left, uint8_t *pixels);
void rasterize(const Lines &lines, Paint paint, uint8_t row, uint8_t (&pixels)[128]);
uint8_t rotateColumnClockwise(const uint8_t (&page)[128], uint8_t logicalPage, uint8_t bit, uint8_t (&column)[16]);
void draw(const Lines &lines, Paint paint = nullptr);
void service();
}
