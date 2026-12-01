#pragma once
#include <Arduino.h>

constexpr int MSBFIRST = 0, SPI_MODE0 = 0;
struct SPISettings { SPISettings(unsigned, int, int) {} };
struct TestSPI {
    void begin() {}
    void beginTransaction(const SPISettings &) {}
    void endTransaction() {}
    uint8_t transfer(uint8_t);
};
extern TestSPI SPI;
