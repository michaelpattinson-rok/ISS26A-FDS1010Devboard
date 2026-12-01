#pragma once
#include <cstdint>
#include <cstring>
struct TestEEPROM {
    uint8_t bytes[2048]{};
    template<class T> void get(int position, T &value) {
        std::memcpy(&value, bytes + position, sizeof(T));
    }
    template<class T> void put(int position, const T &value) {
        std::memcpy(bytes + position, &value, sizeof(T));
    }
};
extern TestEEPROM EEPROM;
