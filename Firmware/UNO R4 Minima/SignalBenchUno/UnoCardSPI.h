#pragma once
#include <Arduino.h>
#include "ff.h"

namespace uno_card {
constexpr uint8_t chipSelect = 10;
void setupSPI();
bool inspect(uint64_t &identity, uint64_t &bytes);
void guardMedia(uint64_t identity);
void setService(void (*service)());
}
