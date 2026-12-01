#include "UnoJournal.h"

namespace uno_journal {
namespace {
FIL events{};
CRC checksum;
uint64_t stream;
uint8_t sector[512];
constexpr size_t recordBytes = 32;
size_t used;
uint32_t position, omitted;
bool open, fault, flagPending, flagSaved;

void put(uint8_t *bytes, uint64_t value, unsigned count) {
    while (count--) { *bytes++ = uint8_t(value); value >>= 8; }
}
}

void clear() {
    used = position = omitted = 0;
    open = fault = flagPending = flagSaved = false;
}
bool attach(const char *directory, uint64_t run, CRC crc) {
    clear();
    stream = run;
    checksum = crc;
    char path[42];
    snprintf(path, sizeof path, "%s/EVENTS.BIN", directory);
    open = f_open(&events, path, FA_WRITE | FA_CREATE_NEW) == FR_OK;
    if (!open) return false;
    if (f_expand(&events, reserveBytes, 1) == FR_OK) return true;
    f_close(&events);
    open = false;
    return false;
}
bool record(Event event, uint64_t ticks, uint64_t sample, uint32_t value) {
    if (!open || fault || position >= reserveBytes) return false;
    // Keep slots for flags, final status and the omission count.
    if (used == sizeof sector ||
        (used >= sizeof sector - 3 * recordBytes && (event == Event::page || event == Event::menu))) {
        if (omitted != UINT32_MAX) ++omitted;
        return false;
    }
    auto *entry = sector + used;
    put(entry, uint32_t(stream) ^ uint32_t(stream >> 32), 4);
    put(entry + 4, uint32_t(event), 4);
    put(entry + 8, ticks, 8);
    put(entry + 16, sample, 8);
    put(entry + 24, value, 4);
    put(entry + 28, checksum(entry, 28, 0xffffffffu) ^ 0xffffffffu, 4);
    used += recordBytes;
    if (event == Event::flag) flagPending = true;
    return true;
}
bool flush(bool urgent) {
    if (!open || fault || !used) return !fault;
    if (!urgent && used < sizeof sector) return true;
    if (omitted && used <= sizeof sector - recordBytes) {
        const uint32_t count = omitted;
        omitted = 0;
        record(Event::omitted, 0, 0, count);
    }
    if (position > reserveBytes - sizeof sector) { fault = true; return false; }
    memset(sector + used, 0, sizeof sector - used);
    UINT wrote = 0;
    if (f_write(&events, sector, sizeof sector, &wrote) != FR_OK || wrote != sizeof sector ||
        f_sync(&events) != FR_OK) {
        fault = true;
        return false;
    }
    position += sizeof sector;
    used = 0;
    flagSaved |= flagPending;
    flagPending = false;
    return true;
}

void close() {
    if (!open) return;
    flush(true);
    if (!fault && f_truncate(&events) != FR_OK) fault = true;
    if (f_close(&events) != FR_OK) fault = true;
    open = false;
}
bool takeFlagSaved() {
    const bool saved = flagSaved;
    flagSaved = false;
    return saved;
}
bool failed() { return fault; }
}
