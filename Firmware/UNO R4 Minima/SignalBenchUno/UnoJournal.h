#pragma once
#include <Arduino.h>
extern "C" {
#include "ff.h"
}

namespace uno_journal {
constexpr uint32_t reserveBytes = 16u * 1024 * 1024;
enum class Event : uint8_t {
    prepare = 1, start, heartbeat, page, flag, stop, finish, storage, menu, omitted
};
using CRC = uint32_t (*)(const uint8_t *, size_t, uint32_t);
void clear();
bool attach(const char *directory, uint64_t stream, CRC crc);
bool record(Event event, uint64_t ticks, uint64_t sample, uint32_t value = 0);
bool flush(bool urgent);
void close();
bool takeFlagSaved();
bool failed();
}
