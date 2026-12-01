#include "UnoHeadless.h"
#include "UnoCardSPI.h"
#include "UnoOLED.h"
#include "UnoAverage.h"
#include "UnoJournal.h"
#include "UnoPanel.h"
#include <EEPROM.h>

namespace uno_headless {
namespace {
constexpr uint32_t holdMS = 5000, settlingMS = 15000;
constexpr uint32_t settingsMagic = 0x53424844;
constexpr unsigned settingsStride = 1024;
constexpr uint32_t noCardRefreshMS = 2500;
constexpr uint32_t formatRefreshMS = 350;
constexpr const char *directory = "0:/SBRUNS";
constexpr uint32_t lastOrdinal = 9999999;
constexpr uint32_t oldestClock = 946684800, newestClock = 4102444799;
constexpr uint32_t secondsPerDay = 86400;
constexpr uint32_t initialClockDraft = 1767225600; // 2026-01-01 00:00 UTC.
constexpr uint32_t profiles[] = {60, 300, 900, 1800, 3600, 7200, 21600, 43200, 86400};
constexpr uint8_t profileCount = sizeof profiles / sizeof *profiles;
enum class ClockField : uint8_t { year, month, day, hour, minute, second, save };
struct Calendar { uint16_t year; uint8_t month, day, hour, minute, second; };
enum class Focus : uint8_t { body, back, pages };
enum class FormatPhase : uint8_t { preparing, writing, checking };
enum class ButtonHold : uint8_t { none, start, stop };
enum class Menu : uint8_t { home, record, duration, custom, card, erase, clock, clockEdit, about, live, duringRun };
using Event = uno_journal::Event;
using Input = uno_panel::Input;
struct Settings { uint32_t magic, generation, seconds, crc; };
struct Result { uint64_t samples; uint32_t status, crc; };
Engine engine{};
FATFS fs{};
FIL file{};
State state = State::ready;
uint8_t *buffer;
size_t capacity;
uint64_t cardID, cardBytes, usedBytes, runStream, target, written;
uint32_t duration = defaultDuration, generation, runNumber, part, partFrames, sequence;
uint32_t deadline, nextDisplay, nextCard, rawAt, holdAt, armUntil, ticket;
uint64_t armedCard;
bool rawDown, down, requireRelease, refreshMount;
ButtonHold hold;
bool open, error, mounted, formatPending;
const char *faultText = "";
uint64_t lastSaved, freeBytes, requiredBytes, newFormatCard, runStartedAt, clockAt, pressedAt, nextHeartbeat;
uint32_t clockSeconds, ordinal, nextOrdinal, clusterBytes, nextStick, flagMessageUntil;
char runDirectory[28];
int16_t stickX = -1, stickY = -1;
Menu menu = Menu::home;
Focus focus = Focus::body;
uint8_t selection, cell, page, digits[4], clockSource;
Calendar clockDraft{};
ClockField clockField;
FormatPhase formatPhase;
uint8_t formatPercent;
uint32_t nextFormatDisplay;
bool formatDisplayDirty, formatComplete;
struct Display {
    char title[22], time[9];
    uint8_t actionEnds[8];
    uint8_t selectedRows;
    Menu menu;
    Focus focus;
    ClockField clockField;
    uint8_t page, cell, formatPercent;
    bool back, formatBar;
} display{};
bool previewing, clickDown, preparingRun, haveFree, logUrgent;
const char *editorError = "", *flagMessage = "";
uint64_t currentClock(uint64_t ticks) {
    return clockSeconds ? uint64_t(clockSeconds) * 1000000 + ticks - clockAt : 0;
}
void setClock(uint32_t epoch, uint8_t source) {
    clockAt = engine.ticks();
    clockSeconds = epoch;
    clockSource = source;
    nextDisplay = millis();
}
void logEvent(Event event, uint32_t value = 0) {
    const uint64_t now = engine.ticks();
    uno_journal::record(event, now, runStartedAt && now >= runStartedAt ? (now - runStartedAt) / 10 : UINT64_MAX, value);
}

uint32_t checksum(const uint8_t *p, size_t size) { return engine.checksum(p, size, 0xffffffffu) ^ 0xffffffffu; }

void storeValue(unsigned offset, uint64_t value, unsigned bytes) {
    while (bytes--) { buffer[offset++] = uint8_t(value); value >>= 8; }
}

bool goodSettings(Settings &record, unsigned slot) {
    EEPROM.get(int(slot * settingsStride), record);
    return record.magic == settingsMagic && record.seconds >= 60 && record.seconds <= maxDuration &&
           checksum(reinterpret_cast<const uint8_t *>(&record), 12) == record.crc;
}

bool setDuration(uint32_t seconds) {
    if (duration == seconds) return true;
    Settings record{settingsMagic, generation + 1, seconds, 0};
    record.crc = checksum(reinterpret_cast<const uint8_t *>(&record), 12);
    const unsigned slot = record.generation & 1;
    EEPROM.put(int(slot * settingsStride), record);
    Settings confirmed{};
    if (!goodSettings(confirmed, slot) || confirmed.generation != record.generation || confirmed.seconds != seconds) return false;
    duration = seconds;
    generation = record.generation;
    return true;
}

void directoryPath(char *path, size_t size, uint32_t number) {
    snprintf(path, size, "%s/R%07lu", directory, static_cast<unsigned long>(number));
}
void partPath(char (&path)[42], uint32_t partNumber) {
    snprintf(path, sizeof path, "%s/U%07lu.SBR", runDirectory, static_cast<unsigned long>(partNumber));
}
bool locateNewest() {
    DIR folder{};
    nextOrdinal = 1;
    if (f_opendir(&folder, directory) != FR_OK) return false;
    FILINFO info{};
    FRESULT result;
    while ((result = f_readdir(&folder, &info)) == FR_OK && info.fname[0]) {
        if (!(info.fattrib & AM_DIR) || info.fname[0] != 'R' || strlen(info.fname) != 8) continue;
        uint32_t number = 0;
        bool valid = true;
        for (unsigned i = 1; i < 8; ++i) {
            if (info.fname[i] < '0' || info.fname[i] > '9') { valid = false; break; }
            number = number * 10 + unsigned(info.fname[i] - '0');
        }
        if (valid && number >= nextOrdinal) nextOrdinal = number + 1;
    }
    return f_closedir(&folder) == FR_OK && result == FR_OK;
}

bool append(size_t bytes) {
    UINT put = 0;
    return open && bytes <= capacity && f_write(&file, buffer, UINT(bytes), &put) == FR_OK && put == bytes;
}

bool closePart(bool truncate) {
    if (!open) return true;
    bool ok = !truncate || f_truncate(&file) == FR_OK;
    ok = f_close(&file) == FR_OK && ok;
    open = false;
    return ok;
}

bool openPart(uint32_t ordinal) {
    char path[42];
    partPath(path, ordinal);
    open = f_open(&file, path, FA_WRITE | FA_OPEN_EXISTING) == FR_OK;
    if (!open) return false;
    memset(buffer, 0, envelopeBytes);
    memcpy(buffer, "SBUNOSD1", 8);
    storeValue(8, runStream, 8);
    storeValue(16, engine.boot(), 8);
    const auto *id = R_BSP_UniqueIdGet();
    storeValue(24, (uint64_t(id->unique_id_words[0]) << 32) | id->unique_id_words[1], 8);
    storeValue(32, duration, 4);
    storeValue(36, ordinal, 4);
    storeValue(40, rate, 4);
    storeValue(44, uno_sampling::clockHz, 4);
    storeValue(48, uno_sampling::period(rate), 4);
    storeValue(52, partBlocks, 4);
    storeValue(56, 14, 4);
    storeValue(60, checksum(buffer, 60), 4);
    return append(envelopeBytes) && f_sync(&file) == FR_OK;
}

bool frame(uint8_t kind, uint64_t index, uint64_t tick, uint32_t count, uint32_t auxiliary, uint32_t flags,
           size_t payloadBytes) {
    memcpy(buffer, "SBS1", 4);
    buffer[4] = 1;
    buffer[5] = kind;
    storeValue(6, frameHeaderBytes, 2);
    storeValue(8, payloadBytes, 4);
    storeValue(12, sequence++, 4);
    storeValue(16, runStream, 8);
    storeValue(24, engine.boot(), 8);
    storeValue(32, index, 8);
    storeValue(40, tick, 8);
    storeValue(48, count, 4);
    storeValue(52, auxiliary, 4);
    storeValue(56, flags, 4);
    storeValue(60, engine.checksum(buffer + frameHeaderBytes, payloadBytes,
        engine.checksum(buffer, 60, 0xffffffffu)) ^ 0xffffffffu, 4);
    return append(frameHeaderBytes + payloadBytes);
}

uint32_t plannedParts() {
    const uint64_t blocks = (target + blockSamples - 1) / blockSamples;
    return uint32_t((blocks + partBlocks - 1) / partBlocks);
}

bool refreshSpace() {
    haveFree = false;
    if (!mounted) { usedBytes = freeBytes = 0; return false; }
    DWORD freeClusters = 0;
    FATFS *volume = nullptr;
    if (f_getfree("0:", &freeClusters, &volume) != FR_OK ||
        !volume || !volume->csize || volume->n_fatent < 2 || freeClusters > volume->n_fatent - 2) return false;
    clusterBytes = uint32_t(volume->csize) * 512;
    freeBytes = min(cardBytes, uint64_t(freeClusters) * clusterBytes);
    usedBytes = cardBytes - freeBytes;
    haveFree = true;
    return true;
}

void readResult() {
    lastSaved = 0;
    if (!mounted) return;
    char path[42];
    if (locateNewest() && nextOrdinal > 1) {
        directoryPath(runDirectory, sizeof runDirectory, nextOrdinal - 1);
        snprintf(path, sizeof path, "%s/RESULT.BIN", runDirectory);
    } else snprintf(path, sizeof path, "%s/LAST.RUN", directory);
    FIL entry{};
    if (f_open(&entry, path, FA_READ) != FR_OK) {
        if (nextOrdinal > 1) partPath(path, 0);
        else snprintf(path, sizeof path, "%s/U0000000.SBR", directory);
        if (f_stat(path, nullptr) == FR_OK) {
            state = State::fault;
            faultText = "RUN MAY BE INCOMPLETE";
        }
        return;
    }
    Result result{};
    UINT bytes = 0;
    const bool valid = f_read(&entry, &result, sizeof result, &bytes) == FR_OK &&
        bytes == sizeof result && result.samples <= maxSamples && result.status <= 1 &&
        result.crc == checksum(reinterpret_cast<const uint8_t *>(&result), 12);
    if (f_close(&entry) != FR_OK || !valid) {
        state = State::fault;
        faultText = "RUN MAY BE INCOMPLETE";
        return;
    }
    lastSaved = result.samples;
    state = result.status ? State::fault : State::saved;
    faultText = result.status ? "RUN INTERRUPTED" : "";
}

bool writeSmall(const char *name, const void *data, UINT size) {
    char path[42];
    snprintf(path, sizeof path, "%s/%s", runDirectory, name);
    FIL entry{};
    if (f_open(&entry, path, FA_WRITE | FA_CREATE_NEW) != FR_OK) return false;
    UINT bytes = 0;
    const bool ok = f_write(&entry, data, size, &bytes) == FR_OK && bytes == size;
    return f_close(&entry) == FR_OK && ok;
}
bool writeResult(bool failed) {
    Result result{written, failed ? 1u : 0u, 0};
    result.crc = checksum(reinterpret_cast<const uint8_t *>(&result), 12);
    return writeSmall("RESULT.BIN", &result, sizeof result);
}
bool writeMetadata() {
    const uint64_t tick = engine.ticks();
    memcpy(buffer, "SBUMETA1", 8);
    storeValue(8, runStream, 8);
    storeValue(16, tick, 8);
    storeValue(24, currentClock(tick), 8);
    storeValue(32, clockSource, 4);
    storeValue(36, checksum(buffer, 36), 4);
    return writeSmall("RUNMETA.BIN", buffer, 40) &&
        writeSmall("FWVER.TXT", firmwareVersion, sizeof firmwareVersion - 1);
}

bool inspect(bool force = false) {
    const uint32_t now = millis();
    if (!force && int32_t(now - nextCard) < 0) return cardID != 0;
    uint64_t identity = 0, bytes = 0;
    const bool found = uno_card::inspect(identity, bytes);
    nextCard = millis() + noCardRefreshMS;
    if (!found) {
        if (cardID || mounted) f_mount(nullptr, "0:", 0);
        cardID = cardBytes = usedBytes = freeBytes = lastSaved = 0;
        haveFree = false;
        mounted = false;
        if (state == State::saved) state = State::ready;
        formatComplete = false;
        ticket = 0;
        return false;
    }
    if (identity != cardID || bytes != cardBytes || refreshMount) {
        ticket = 0;
        formatComplete = false;
        state = State::ready;
        cardID = identity;
        cardBytes = bytes;
        refreshMount = false;
        mounted = f_mount(&fs, "0:", 1) == FR_OK && fs.fs_type == FS_FAT32;
        usedBytes = 0;
        refreshSpace();
        readResult();
    }
    return true;
}

bool format() {
    mounted = false;
    lastSaved = usedBytes = freeBytes = 0;
    haveFree = false;
    nextOrdinal = 1;
    f_mount(nullptr, "0:", 0);
    MKFS_PARM options{};
    options.fmt = FM_FAT32;
    options.n_fat = 2;
    uno_card::guardMedia(cardID);
    const FRESULT formatted = f_mkfs("0:", &options, buffer, UINT(capacity / 512 * 512));
    if (formatted != FR_OK) return false;
    formatPhase = FormatPhase::checking;
    formatDisplayDirty = true;
    nextFormatDisplay = millis();
    mounted = f_mount(&fs, "0:", 1) == FR_OK && fs.fs_type == FS_FAT32;
    if (mounted && f_mkdir(directory) != FR_OK) return false;
    uno_card::guardMedia(0);
    refreshSpace();
    return mounted;
}

uint32_t allocationBytes(uint64_t samples, uint32_t index) {
    return envelopeBytes + endBytes + uint32_t(2 * samples) +
           uint32_t((samples + blockSamples - 1) / blockSamples) * frameHeaderBytes +
           (index == 0 ? frameHeaderBytes + 8 : 0);
}
uint64_t requiredSpace() {
    uint64_t required = 32u * 1024 * 1024 + uno_journal::reserveBytes + 4 * clusterBytes;
    uint64_t left = target;
    for (uint32_t i = 0; i < plannedParts(); ++i) {
        const uint64_t samples = min(left, uint64_t(partBlocks) * blockSamples);
        required += (uint64_t(allocationBytes(samples, i)) + clusterBytes - 1) / clusterBytes * clusterBytes;
        left -= samples;
    }
    return required;
}

bool reserve() {
    uint64_t remaining = target;
    for (uint32_t i = 0; i < plannedParts(); ++i) {
        char path[42];
        partPath(path, i);
        if (f_open(&file, path, FA_WRITE | FA_CREATE_NEW) != FR_OK) return false;
        open = true;
        const uint64_t samples = min(remaining, uint64_t(partBlocks) * blockSamples);
        const bool ok = f_expand(&file, allocationBytes(samples, i), 1) == FR_OK;
        if (!closePart(false) || !ok) return false;
        remaining -= samples;
    }
    refreshSpace();
    return remaining == 0;
}

void showDuration(char *line, size_t size, const char *label, uint32_t seconds) {
    snprintf(line, size, "%s %02lu:%02lu:%02lu", label, static_cast<unsigned long>(seconds / 3600),
        static_cast<unsigned long>(seconds / 60 % 60), static_cast<unsigned long>(seconds % 60));
}

// The Uno core links newlib nano, whose printf and scanf omit long long.
const char *decimal(char (&text)[21], uint64_t value) {
    char *cursor = text + sizeof text - 1;
    *cursor = '\0';
    do {
        *--cursor = char('0' + value % 10);
        value /= 10;
    } while (value);
    return cursor;
}

void showCount(char *line, size_t size, const char *label, uint64_t value) {
    char text[21];
    snprintf(line, size, "%s %s", label, decimal(text, value));
}

bool parseCardID(const char *text, uint64_t &identity) {
    if (!*text) return false;
    for (unsigned i = 0; *text; ++text, ++i) {
        if (i == 16) return false;
        const unsigned ch = *text | 0x20u;
        unsigned digit;
        if (ch >= '0' && ch <= '9') digit = ch - '0';
        else if (ch >= 'a' && ch <= 'f') digit = ch - 'a' + 10;
        else return false;
        identity = (identity << 4) | digit;
    }
    return identity != 0;
}

void moveMenu(Menu to) {
    clickDown = digitalRead(uno_panel::clickPin) == LOW;
    uno_panel::resetClick(millis(), clickDown);
    menu = to;
    focus = Focus::body;
    selection = 0;
    editorError = "";
    formatComplete = false;
    nextDisplay = millis();
}
void line(uno_oled::Lines &lines, unsigned row, const char *text) {
    snprintf(lines[row], sizeof lines[row], "%s", text);
}
void option(uno_oled::Lines &lines, unsigned row, const char *text, bool selected) {
    const bool active = selected && focus == Focus::body;
    snprintf(lines[row], sizeof lines[row], "%c %s", active ? '>' : ' ', text);
    display.actionEnds[row] = uint8_t(strlen(lines[row]) * 6 - 1);
    if (active) display.selectedRows |= 1u << row;
}
void showBytes(char *text, size_t size, const char *name, uint64_t bytes) {
    if (bytes >= 1000000000u) {
        const uint32_t tenths = uint32_t(bytes / 100000000u);
        snprintf(text, size, "%s %lu.%lu GB", name, (unsigned long)(tenths / 10), (unsigned long)(tenths % 10));
    } else if (bytes >= 1000000u) {
        snprintf(text, size, "%s %lu MB", name, (unsigned long)(bytes / 1000000u));
    } else if (bytes) snprintf(text, size, "%s <1 MB", name);
    else snprintf(text, size, "%s 0 B", name);
}
bool leap(unsigned year) { return year % 4 == 0; } // Editor is limited to 2000–2099.
unsigned daysInMonth(unsigned year, unsigned month) {
    constexpr uint8_t lengths[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    return lengths[month - 1] + (month == 2 && leap(year));
}
void setDigits(unsigned index, unsigned value) {
    digits[index] = value / 10;
    digits[index + 1] = value % 10;
}
Calendar calendarAt(uint32_t epoch) {
    const uint32_t elapsed = epoch - oldestClock;
    uint32_t days = elapsed / secondsPerDay;
    Calendar date{2000, 1, 1, uint8_t(elapsed / 3600 % 24),
                  uint8_t(elapsed / 60 % 60), uint8_t(elapsed % 60)};
    while (days >= 365u + leap(date.year)) { days -= 365u + leap(date.year); ++date.year; }
    while (days >= daysInMonth(date.year, date.month)) {
        days -= daysInMonth(date.year, date.month);
        ++date.month;
    }
    date.day = uint8_t(days + 1);
    return date;
}
uint32_t epochAt(const Calendar &date) {
    uint32_t days = date.day - 1;
    for (unsigned year = 2000; year < date.year; ++year) days += 365u + leap(year);
    for (unsigned month = 1; month < date.month; ++month) days += daysInMonth(date.year, month);
    return oldestClock + days * secondsPerDay + date.hour * 3600u + date.minute * 60u + date.second;
}
uint32_t utcNow() {
    const uint64_t epoch = currentClock(engine.ticks()) / 1000000;
    return epoch >= oldestClock && epoch <= newestClock ? uint32_t(epoch) : 0;
}
void openClockEditor() {
    const uint32_t epoch = utcNow();
    clockDraft = calendarAt(epoch ? epoch : initialClockDraft);
    clockField = ClockField::year;
    moveMenu(Menu::clockEdit);
}
void adjustClockDraft(int direction) {
    switch (clockField) {
    case ClockField::year: {
        const int year = clockDraft.year + direction;
        if (year >= 2000 && year <= 2099) clockDraft.year = uint16_t(year);
        break;
    }
    case ClockField::month: {
        const int months = (int(clockDraft.year) - 2000) * 12 + clockDraft.month - 1;
        const int updated = months + direction;
        if (updated < 0 || updated >= 1200) return;
        clockDraft.year = uint16_t(2000 + updated / 12);
        clockDraft.month = uint8_t(updated % 12 + 1);
        break;
    }
    case ClockField::day:
    case ClockField::hour:
    case ClockField::minute:
    case ClockField::second: {
        constexpr int32_t units[] = {secondsPerDay, 3600, 60, 1};
        const int64_t epoch = int64_t(epochAt(clockDraft)) +
            int64_t(units[unsigned(clockField) - unsigned(ClockField::day)]) * direction;
        if (epoch >= oldestClock && epoch <= newestClock) clockDraft = calendarAt(uint32_t(epoch));
        return;
    }
    case ClockField::save: return;
    }
    clockDraft.day = uint8_t(min(unsigned(clockDraft.day), daysInMonth(clockDraft.year, clockDraft.month)));
}
void nudgeClock(int direction) {
    const int64_t updated = int64_t(utcNow()) + direction;
    if (updated < oldestClock || updated > newestClock) {
        editorError = "CLOCK LIMIT";
        return;
    }
    // Keep the existing subsecond phase while adjusting the live clock.
    clockSeconds = uint32_t(int64_t(clockSeconds) + direction);
    clockSource = 1;
    editorError = direction > 0 ? "ADVANCED 1 SECOND" : "MOVED BACK 1 SECOND";
}
unsigned pair(unsigned offset) { return digits[offset] * 10 + digits[offset + 1]; }

struct FieldMark { uint8_t row, column, width; };
constexpr FieldMark clockMarks[] = {{2, 6, 4}, {2, 11, 2}, {2, 14, 2},
                                    {4, 6, 2}, {4, 9, 2}, {4, 12, 2}};
constexpr FieldMark durationMarks[] = {{2, 0, 1}, {2, 1, 1}, {2, 3, 1}, {2, 4, 1}};
void paintField(uint8_t row, uint8_t *pixels, FieldMark mark, bool selected) {
    const unsigned left = mark.column * 6;
    const unsigned right = left + mark.width * 6 - 1;
    if (row == mark.row * 2 && selected) {
        for (unsigned x = left; x < right; ++x) pixels[x] ^= 0x7f;
    } else if (row == mark.row * 2 + 1) {
        for (unsigned x = left; x < right; ++x) pixels[x] |= selected ? 0x03 : 0x02;
    }
}
void paintScreen(uint8_t row, uint8_t *pixels) {
    if (row == 0) {
        memset(pixels, 0, 128);
        const uint8_t clockX = display.back ? 15 : 2;
        uno_oled::paintText(display.time, clockX, pixels);
        for (unsigned x = clockX - 1; x <= clockX + 48; ++x) pixels[x] |= 0x80;
        pixels[clockX - 1] |= 0x7f;
        pixels[clockX + 48] |= 0x7f;
        if (display.back) {
            uno_oled::paintText("<", 2, pixels);
            for (unsigned x = 0; x < 9; ++x) pixels[x] |= 0x80;
            if (display.focus == Focus::back)
                for (unsigned x = 0; x < 9; ++x) pixels[x] ^= 0x7f;
        }
        const unsigned end = display.menu == Menu::live ? 119 : display.menu == Menu::about ? 115 : 128;
        uno_oled::paintText(display.title, end - strlen(display.title) * 6, pixels);
        if (display.menu == Menu::about) {
            constexpr uint8_t icon[] = {0x3c, 0x42, 0x81, 0xb5, 0x81, 0x42, 0x3c};
            memcpy(pixels + 118, icon, sizeof icon);
        }
    } else if (row == 1) {
        const unsigned clockX = display.back ? 15 : 2;
        uno_oled::paintText("UTC", clockX, pixels);
        for (unsigned x = clockX + 22; x < 128; ++x) pixels[x] |= 0x04;
    } else {
        const unsigned item = row / 2;
        const bool selected = display.selectedRows & (1u << item);
        if (display.actionEnds[item]) {
            if (row & 1) {
                for (unsigned x = 12; x < display.actionEnds[item]; ++x) pixels[x] |= selected ? 0x03 : 0x02;
            } else if (selected) {
                for (unsigned x = 0; x < 7; ++x) pixels[x] ^= 0x7f;
            }
        }
        if (display.menu == Menu::clockEdit) {
            for (unsigned i = 0; i < sizeof clockMarks / sizeof *clockMarks; ++i)
                paintField(row, pixels, clockMarks[i], display.focus == Focus::body && i == unsigned(display.clockField));
        } else if (display.menu == Menu::custom) {
            for (unsigned i = 0; i < sizeof durationMarks / sizeof *durationMarks; ++i)
                paintField(row, pixels, durationMarks[i], display.focus == Focus::body && i == display.cell);
        }
    }
    if (display.menu == Menu::live) {
        if (display.page == 2) uno_panel::plot(row, pixels);
        uno_panel::dots(row, pixels, display.page, display.focus == Focus::pages);
        if (row == 0 && display.focus == Focus::body) uno_oled::paintText(">", 122, pixels);
    }
    if (row == 9 && display.formatBar) {
        constexpr unsigned left = 2, right = 125;
        const unsigned filled = (right - left - 1) * display.formatPercent / 100;
        pixels[left] = pixels[right] = 0xff;
        for (unsigned x = left + 1; x < right; ++x) pixels[x] = x - left <= filled ? 0xff : 0x81;
    }
}
void title(uno_oled::Lines &lines, const char *text) {
    snprintf(lines[0], sizeof lines[0], "<  %s", text);
}
void runTimes(uno_oled::Lines &lines) {
    showDuration(lines[2], sizeof lines[2], "ELAPSED", uint32_t(written / rate));
    showDuration(lines[3], sizeof lines[3], "LEFT", uint32_t((target - min(target, written) + rate - 1) / rate));
}
bool canStopWithButton() { return state == State::recording || state == State::settle; }

bool activeHold(bool host) {
    return hold == ButtonHold::stop ? canStopWithButton() :
        hold == ButtonHold::start && !host && !busy();
}

void draw(bool host, bool usbRun = false, bool manual = false, uint64_t usbSamples = 0, uint32_t usbSeconds = 0) {
    uno_oled::Lines lines{};
    const uint32_t now = millis();
    display = {};
    display.menu = Menu::home; // No interactive decorations while busy.
    if (usbRun) {
        line(lines, 0, "SIGNAL BENCH");
        line(lines, 1, manual ? "USB MANUAL" : "USB RECORDING");
        showDuration(lines[3], sizeof lines[3], "ELAPSED", usbSeconds);
        showCount(lines[5], sizeof lines[5], "SENT", usbSamples);
    } else if (state == State::prepare && !preparingRun) {
        line(lines, 0, "SIGNAL BENCH");
        line(lines, 2, "FORMATTING CARD");
        line(lines, 3, formatPhase == FormatPhase::preparing ? "PREPARING CARD" :
                      formatPhase == FormatPhase::writing ? "WRITING FAT32" : "CHECKING CARD");
        if (formatPhase == FormatPhase::writing)
            snprintf(lines[4], sizeof lines[4], "%u%%", unsigned(formatPercent));
        line(lines, 6, "KEEP POWER CONNECTED");
        line(lines, 7, "LEAVE CARD INSERTED");
        display.formatBar = true;
        display.formatPercent = formatPercent;
    } else if (state == State::prepare || state == State::saving) {
        line(lines, 0, "SIGNAL BENCH");
        line(lines, 2, state == State::saving ? "SAVING TO SD" : "PREPARING RUN");
        line(lines, 4, "KEEP POWER CONNECTED");
    } else if (state == State::settle) {
        line(lines, 0, "SIGNAL BENCH");
        snprintf(lines[2], sizeof lines[2], "%lu SECONDS LEFT",
            static_cast<unsigned long>(int32_t(deadline - now) > 0 ? (deadline - now + 999u) / 1000u : 0));
        line(lines, 4, "WAITING FOR SIGNAL");
        line(lines, 5, "HOLD D7 TO CANCEL");
        if (!clockSeconds) line(lines, 6, "CLOCK NOT SET");
    } else {
        display.menu = menu;
        display.focus = focus;
        display.page = page;
        display.cell = cell;
        display.clockField = clockField;
        switch (menu) {
        case Menu::home: {
            line(lines, 0, "SIGNAL BENCH");
            constexpr const char *choices[] = {"RECORD", "DURATION", "LIVE VIEW", "CARD", "CLOCK", "ABOUT"};
            for (unsigned i = 0; i < 6; ++i) option(lines, i + 2, choices[i], selection == i);
            line(lines, 1, *editorError ? editorError : host ? "USB CONNECTED" : mounted ? "SD READY" : "CHECK SD CARD");
            break;
        }
        case Menu::record:
            title(lines, "RECORD");
            showDuration(lines[2], sizeof lines[2], "TARGET", duration);
            if (state == State::fault) {
                line(lines, 3, faultText);
                if (!strcmp(faultText, "NOT ENOUGH SPACE")) {
                    showBytes(lines[4], sizeof lines[4], "NEED", requiredBytes);
                    showBytes(lines[5], sizeof lines[5], "FREE", freeBytes);
                }
            } else {
                if (*editorError) line(lines, 3, editorError);
                else if (!clockSeconds) line(lines, 3, "CLOCK NOT SET");
                line(lines, 4, state == State::saved ? "RUN SAVED" : mounted ? "CARD READY" : "CHECK SD CARD");
                if (lastSaved) showCount(lines[5], sizeof lines[5], "SAVED", lastSaved);
                line(lines, 6, host ? "USB CONNECTED" : "HOLD D7 TO START");
            }
            break;
        case Menu::duration: {
            title(lines, "DURATION");
            const unsigned first = selection < 4 ? 0 : min(unsigned(selection - 3), unsigned(profileCount + 1 - 4));
            for (unsigned i = 0; i < 5 && first + i <= profileCount; ++i) {
                const unsigned index = first + i;
                if (index == profileCount) option(lines, i + 2, "CUSTOM", selection == index);
                else {
                    char label[16];
                    const uint32_t seconds = profiles[index];
                    snprintf(label, sizeof label, "%lu %s",
                             (unsigned long)(seconds < 3600 ? seconds / 60 : seconds / 3600),
                             seconds < 3600 ? "MIN" : "HR");
                    option(lines, i + 2, label, selection == index);
                }
            }
            break;
        }
        case Menu::custom:
            title(lines, "DURATION");
            snprintf(lines[2], sizeof lines[2], "%u%u:%u%u", digits[0], digits[1], digits[2], digits[3]);
            option(lines, 5, "SAVE DURATION", cell == 4);
            line(lines, 6, editorError);
            line(lines, 7, cell == 4 ? "UP FOR BACK" : "UP/DOWN TO ADJUST");
            break;
        case Menu::card:
            title(lines, "CARD");
            line(lines, 2, !cardID ? "NO SD CARD" : mounted ? "FAT32 READY" : "FORMAT AS FAT32");
            if (haveFree) showBytes(lines[3], sizeof lines[3], "FREE", freeBytes);
            if (mounted && formatComplete) {
                line(lines, 4, "FORMAT COMPLETE");
                display.formatBar = true;
                display.formatPercent = 100;
            } else if (lastSaved) showCount(lines[4], sizeof lines[4], "LAST SAVED", lastSaved);
            option(lines, 6, "FORMAT SD CARD", selection == 0);
            break;
        case Menu::erase:
            title(lines, "ERASE CARD");
            line(lines, 2, "ALL RUNS WILL BE LOST");
            snprintf(lines[3], sizeof lines[3], "CARD %08lX", (unsigned long)uint32_t(newFormatCard));
            option(lines, 5, "CANCEL", selection == 0);
            option(lines, 6, "ERASE AND FORMAT", selection == 1);
            break;
        case Menu::clock: {
            title(lines, "CLOCK");
            const uint32_t epoch = utcNow();
            if (epoch) {
                const Calendar date = calendarAt(epoch);
                snprintf(lines[2], sizeof lines[2], "DATE  %04u-%02u-%02u", unsigned(date.year),
                         unsigned(date.month), unsigned(date.day));
            } else line(lines, 2, "UTC TIME UNSET");
            option(lines, 3, "SET DATE AND TIME", selection == 0);
            if (epoch) {
                option(lines, 4, "+1 SECOND", selection == 1);
                option(lines, 5, "-1 SECOND", selection == 2);
            }
            line(lines, 7, editorError);
            break;
        }
        case Menu::clockEdit:
            title(lines, "SET UTC");
            snprintf(lines[2], sizeof lines[2], "DATE  %04u-%02u-%02u", unsigned(clockDraft.year),
                     unsigned(clockDraft.month), unsigned(clockDraft.day));
            snprintf(lines[4], sizeof lines[4], "TIME  %02u:%02u:%02u", unsigned(clockDraft.hour),
                     unsigned(clockDraft.minute), unsigned(clockDraft.second));
            option(lines, 6, "SAVE UTC", clockField == ClockField::save);
            line(lines, 7, clockField == ClockField::save ? "UP FOR BACK" : "UP/DOWN TO ADJUST");
            break;
        case Menu::about:
            title(lines, "ABOUT");
            snprintf(lines[2], sizeof lines[2], "FIRMWARE %s", firmwareVersion);
            if (cardID) {
                showBytes(lines[4], sizeof lines[4], "TOTAL", cardBytes);
                if (haveFree) showBytes(lines[5], sizeof lines[5], "FREE", freeBytes);
                else line(lines, 5, mounted ? "FREE UNAVAILABLE" : "FAT32 REQUIRED");
            } else line(lines, 4, "NO MICROSD CARD");
            break;
        case Menu::duringRun:
            title(lines, "RUN MENU");
            line(lines, 1, "RECORDING TO SD");
            runTimes(lines);
            option(lines, 4, "LIVE OVERVIEW", selection == 0);
            option(lines, 5, "SIGNAL QUALITY", selection == 1);
            option(lines, 6, "LAST 10S", selection == 2);
            line(lines, 7, "HOLD D7 TO STOP");
            break;
        case Menu::live:
            if (page == 0) {
                title(lines, state == State::recording ? "SD REC" : "A0 NOISE");
                if (state == State::recording) {
                    line(lines, 1, "A0 TO MICROSD");
                    runTimes(lines);
                    line(lines, 4, uno_journal::failed() ? "JOURNAL ERROR" : clockSeconds ? "UTC CLOCK SET" : "CLOCK NOT SET");
                    option(lines, 5, "ADD FLAG", true);
                    if (int32_t(now - flagMessageUntil) < 0) line(lines, 6, flagMessage);
                    line(lines, 7, "HOLD D7 TO STOP");
                } else {
                    line(lines, 1, "A0 MONITOR");
                    uno_panel::noise(lines);
                    line(lines, 7, "RIGHT FOR PAGES");
                }
            } else if (page == 1) {
                title(lines, "QUALITY");
                uno_panel::quality(lines);
                line(lines, 7, "REFRESH 5 SEC");
            } else {
                title(lines, "LAST 10S");
                uno_panel::plotLabel(lines[1], sizeof lines[1]);
                line(lines, 7, "-10S      -5S     NOW");
            }
            break;
        }
    }
    if (activeHold(host) && !requireRelease) {
        display.actionEnds[6] = 0;
        display.selectedRows &= ~(1u << 6);
        snprintf(lines[6], sizeof lines[6], "HOLD D7 %lu/5",
            static_cast<unsigned long>(min(uint32_t(now - holdAt) / 1000, uint32_t(5))));
    }
    display.back = lines[0][0] == '<';
    const int titleLimit = !display.back ? 12 : display.menu == Menu::about || display.menu == Menu::live ? 9 : 10;
    snprintf(display.title, sizeof display.title, "%.*s", titleLimit, lines[0] + (display.back ? 3 : 0));
    const uint32_t epoch = utcNow();
    if (epoch) snprintf(display.time, sizeof display.time, "%02u:%02u:%02u", unsigned(epoch / 3600 % 24),
                        unsigned(epoch / 60 % 60), unsigned(epoch % 60));
    else memcpy(display.time, "--:--:--", sizeof display.time);
    uno_oled::draw(lines, paintScreen);
}

void refreshDuringIO() {
    engine.background();
    if (state == State::prepare && !preparingRun && formatDisplayDirty) {
        const uint32_t now = millis();
        if (int32_t(now - nextFormatDisplay) >= 0) {
            draw(false);
            formatDisplayDirty = false;
            nextFormatDisplay = now + formatRefreshMS;
        }
    }
    if (state != State::recording) uno_oled::service();
}

void fail(const char *message) {
    closePart(false);
    uno_card::guardMedia(0);
    state = State::fault;
    faultText = message;
    nextDisplay = millis();
}

bool cleanPreparation() {
    closePart(false);
    uno_journal::close();
    uint64_t identity = 0, bytes = 0;
    if (!uno_card::inspect(identity, bytes) || identity != cardID || bytes != cardBytes) {
        refreshMount = true;
        return false;
    }
    char path[42];
    bool cleaned = true;
    const auto remove = [&] {
        const FRESULT result = f_unlink(path);
        cleaned &= result == FR_OK || result == FR_NO_FILE;
    };
    for (uint32_t i = 0; i < plannedParts(); ++i) {
        partPath(path, i);
        remove();
    }
    snprintf(path, sizeof path, "%s/EVENTS.BIN", runDirectory);
    remove();
    snprintf(path, sizeof path, "%s/RUNMETA.BIN", runDirectory);
    remove();
    snprintf(path, sizeof path, "%s/FWVER.TXT", runDirectory);
    remove();
    cleaned &= f_unlink(runDirectory) == FR_OK;
    refreshSpace();
    return cleaned;
}

void prepare(bool run) {
    if (!endPreview()) { moveMenu(Menu::record); fail("ADC STOP FAILED"); return; }
    if (run && !inspect(true)) { moveMenu(Menu::record); fail("NO SD CARD"); return; }
    preparingRun = run;
    state = State::prepare;
    moveMenu(Menu::record);
    if (!run) {
        formatPhase = FormatPhase::preparing;
        formatPercent = 0;
        formatDisplayDirty = false;
        nextFormatDisplay = millis() + formatRefreshMS;
    }
    draw(false);
    if (!run) {
        if (!format()) { fail("FORMAT FAILED"); return; }
        state = State::ready;
        moveMenu(Menu::card);
        formatComplete = true;
        return;
    }
    target = uint64_t(duration) * rate;
    if (!mounted) { fail("FAT32 CARD REQUIRED"); return; }
    uno_card::guardMedia(cardID);
    if (!refreshSpace()) { fail("SPACE CHECK FAILED"); return; }
    requiredBytes = requiredSpace();
    if (freeBytes < requiredBytes) { fail("NOT ENOUGH SPACE"); return; }
    const FRESULT root = f_mkdir(directory);
    if (root != FR_OK && root != FR_EXIST) { fail("RUN FOLDER FAILED"); return; }
    if (!locateNewest()) { fail("RUN LIST FAILED"); return; }
    for (;;) {
        if (nextOrdinal > lastOrdinal) { fail("RUN FOLDER LIMIT"); return; }
        ordinal = nextOrdinal++;
        directoryPath(runDirectory, sizeof runDirectory, ordinal);
        const FRESULT made = f_mkdir(runDirectory);
        if (made == FR_EXIST) continue;
        if (made != FR_OK) { fail("RUN FOLDER FAILED"); return; }
        break;
    }
    runStream = (engine.boot() ^ cardID) * 1099511628211ull;
    runStream = (runStream ^ (uint64_t(ordinal) << 32 | ++runNumber)) * 1099511628211ull;
    runStream ^= engine.ticks();
    if (!runStream) runStream = 1;
    runStartedAt = 0;
    sequence = part = partFrames = 0;
    written = 0;
    error = false;
    logUrgent = false;
    flagMessage = "";
    flagMessageUntil = 0;
    if (!reserve() || !uno_journal::attach(runDirectory, runStream, engine.checksum)) {
        cleanPreparation();
        fail("SPACE TOO FRAGMENTED");
        return;
    }
    logEvent(Event::prepare, duration);
    if (!openPart(0)) { cleanPreparation(); fail("CARD OPEN FAILED"); return; }
    state = State::settle;
    deadline = millis() + settlingMS;
    nextDisplay = millis();
}

void startRun() {
    if (!writeMetadata()) { cleanPreparation(); fail("RUN METADATA FAILED"); return; }
    uno_panel::reset(rate);
    state = State::recording;
    moveMenu(Menu::live);
    page = 0;
    const uint64_t started = engine.start(runStream, target);
    if (!started) { cleanPreparation(); fail("ADC START FAILED"); return; }
    runStartedAt = started;
    nextHeartbeat = started + 5000000;
    logEvent(Event::start, clockSource);
    storeValue(64, uno_sampling::clockHz, 4);
    storeValue(68, uno_sampling::period(rate), 4);
    if (!frame(1, 0, started, 0, rate, 0, 8)) {
        error = true;
        state = State::saving;
        engine.stop(true);
    }
    nextDisplay = millis();
}

void button(bool host, uint32_t now) {
    const bool pressed = digitalRead(buttonPin) == LOW;
    if (pressed != rawDown) { rawDown = pressed; rawAt = now; }
    if (down != rawDown && uint32_t(now - rawAt) >= 25) {
        down = rawDown;
        if (!down) {
            requireRelease = false;
            hold = ButtonHold::none;
        } else {
            hold = canStopWithButton() ? ButtonHold::stop :
                !host && !busy() ? ButtonHold::start : ButtonHold::none;
            holdAt = now;
        }
        nextDisplay = now;
    }
    // A stop gesture must not become a start when a run finishes on its own.
    if (!activeHold(host)) hold = ButtonHold::none;
    if (hold == ButtonHold::none || requireRelease || !down || !rawDown || uint32_t(now - holdAt) < holdMS) return;
    requireRelease = true;
    hold = ButtonHold::none;
    nextDisplay = now;
    if (state == State::recording) {
        logEvent(Event::stop, 1);
        state = State::saving;
        engine.stop(false);
    } else if (state == State::settle) {
        if (cleanPreparation()) {
            uno_card::guardMedia(0);
            state = State::ready;
            readResult();
            moveMenu(Menu::record);
            editorError = "START CANCELLED";
        } else fail("CHECK SD CARD");
    } else if (!host && !busy()) prepare(true);
}

void changePage(uint8_t selected) {
    if (page == selected) return;
    page = selected;
    if (state == State::recording) logEvent(Event::page, page);
}

Menu parentMenu() {
    switch (menu) {
    case Menu::erase: return Menu::card;
    case Menu::clockEdit: return Menu::clock;
    case Menu::custom: return Menu::duration;
    default: return Menu::home;
    }
}

void backFromLive() {
    if (menu == Menu::duringRun) {
        moveMenu(Menu::live);
        logEvent(Event::menu, 1);
    } else if (previewing) {
        endPreview();
    } else {
        moveMenu(Menu::duringRun);
        selection = page;
        logEvent(Event::menu, 0);
    }
}

void liveInput(Input event, uint32_t now) {
    if (event == Input::hold && menu == Menu::live) {
        changePage((page + 1) % 3);
        return;
    }
    if (event == Input::left) {
        if (focus == Focus::pages) focus = Focus::body;
        else backFromLive();
        return;
    }
    if (event == Input::right) {
        focus = focus == Focus::back || menu == Menu::duringRun ? Focus::body : Focus::pages;
        return;
    }
    if (event == Input::back || (event == Input::click && focus == Focus::back)) {
        backFromLive();
        return;
    }
    if (event == Input::up || event == Input::down) {
        if (focus == Focus::back) {
            if (event == Input::down) focus = Focus::body;
        } else if (focus == Focus::pages) {
            changePage((page + (event == Input::up ? 2 : 1)) % 3);
        } else if (event == Input::up) {
            if (menu == Menu::duringRun && selection > 0) --selection;
            else focus = Focus::back;
        } else if (menu == Menu::duringRun && selection < 2) ++selection;
        return;
    }
    if (event != Input::click || focus != Focus::body) return;
    if (menu == Menu::duringRun) {
        changePage(selection);
        moveMenu(Menu::live);
        logEvent(Event::menu, 1);
    } else if (page == 0 && state == State::recording) {
        const uint64_t sample = pressedAt >= runStartedAt ? min((pressedAt - runStartedAt) / 10, target - 1) : 0;
        const bool queued = uno_journal::record(Event::flag, pressedAt, sample);
        logUrgent |= queued;
        flagMessage = queued ? "SAVING FLAG" : "FLAG NOT SAVED";
        flagMessageUntil = now + 2200;
    }
}

void input(bool host, uint32_t now) {
    const bool live = previewing || state == State::recording;
    const bool click = digitalRead(uno_panel::clickPin) == LOW;
    if (click && !clickDown) pressedAt = engine.ticks();
    clickDown = click;
    if ((live || !busy()) && int32_t(now - nextStick) >= 0) {
        nextStick = now + 25;
        if (!engine.readStick || !engine.readStick(stickX, stickY)) stickX = stickY = -1;
    }
    const bool preciseSeconds = menu == Menu::clockEdit && clockField == ClockField::second;
    const Input event = uno_panel::read(now, live, click, stickX, stickY, !preciseSeconds);
    if (event == Input::none) return;
    nextDisplay = now;
    if (live) {
        liveInput(event, now);
        return;
    }
    if (busy()) return;
    if (menu != Menu::home && (focus == Focus::back || event == Input::hold)) {
        if (event == Input::hold || event == Input::click || event == Input::left) moveMenu(parentMenu());
        else if (event == Input::right || event == Input::down) focus = Focus::body;
        return;
    }
    if (menu == Menu::clockEdit) {
        if (event == Input::right && clockField != ClockField::save)
            clockField = ClockField(unsigned(clockField) + 1);
        else if (event == Input::left) {
            if (clockField == ClockField::year) moveMenu(Menu::clock);
            else clockField = ClockField(unsigned(clockField) - 1);
        } else if (clockField == ClockField::save) {
            if (event == Input::up) focus = Focus::back;
            else if (event == Input::click) {
                setClock(epochAt(clockDraft), 1);
                moveMenu(Menu::clock);
            }
        } else if (event == Input::up || event == Input::down)
            adjustClockDraft(event == Input::up ? 1 : -1);
        return;
    }
    if (menu == Menu::custom) {
        if (event == Input::right && cell < 4) ++cell;
        else if (event == Input::left) {
            if (cell > 0) --cell;
            else moveMenu(Menu::duration);
        } else if ((event == Input::up || event == Input::down) && cell < 4) {
            digits[cell] = (digits[cell] + (event == Input::up ? 1 : 9)) % 10;
            editorError = "";
        } else if (event == Input::up && cell == 4) focus = Focus::back;
        else if (event == Input::click && cell == 4) {
            const unsigned h = pair(0), m = pair(2);
            const uint32_t seconds = h * 3600u + m * 60u;
            if (m >= 60 || seconds < 60 || seconds > maxDuration) editorError = "USE 00:01 TO 24:00";
            else if (setDuration(seconds)) moveMenu(Menu::record);
            else editorError = "SETTINGS SAVE FAILED";
        }
        return;
    }
    if (event == Input::left) {
        if (menu != Menu::home) moveMenu(parentMenu());
        return;
    }
    const uint8_t count = menu == Menu::home ? 6 : menu == Menu::duration ? profileCount + 1 :
        menu == Menu::erase ? 2 : menu == Menu::clock && utcNow() ? 3 : 1;
    if (event == Input::up) {
        if (selection > 0) --selection;
        else if (menu == Menu::home) selection = count - 1;
        else focus = Focus::back;
        return;
    }
    if (event == Input::down) {
        if (selection + 1 < count) ++selection;
        else if (menu == Menu::home) selection = 0;
        return;
    }
    if (event != Input::click) return;
    switch (menu) {
    case Menu::home:
        switch (selection) {
        case 0: moveMenu(Menu::record); break;
        case 1: moveMenu(Menu::duration); break;
        case 2:
            uno_panel::reset(uno_panel::previewRate);
            if (engine.preview && engine.preview(true)) {
                previewing = true;
                moveMenu(Menu::live);
                page = 0;
            } else { fail("PREVIEW UNAVAILABLE"); moveMenu(Menu::record); }
            break;
        case 3: moveMenu(Menu::card); break;
        case 4: moveMenu(Menu::clock); break;
        case 5: inspect(true); moveMenu(Menu::about); break;
        }
        break;
    case Menu::duration:
        if (selection == profileCount) {
            setDigits(0, duration / 3600);
            setDigits(2, duration / 60 % 60);
            cell = 1;
            moveMenu(Menu::custom);
        } else if (setDuration(profiles[selection])) moveMenu(Menu::record);
        else { fail("SETTINGS SAVE FAILED"); moveMenu(Menu::record); }
        break;
    case Menu::card:
        if (!host && inspect(true)) { newFormatCard = cardID; moveMenu(Menu::erase); }
        else { fail(host ? "USB CONNECTED" : "NO SD CARD"); moveMenu(Menu::record); }
        break;
    case Menu::erase:
        if (selection == 0) moveMenu(Menu::card);
        else {
            if (!host && inspect(true) && cardID == newFormatCard) {
                ticket = 0;
                prepare(false);
            } else { fail("CARD CHANGED OR BUSY"); moveMenu(Menu::record); }
        }
        break;
    case Menu::clock:
        if (selection == 0) openClockEditor();
        else if (utcNow()) nudgeClock(selection == 1 ? 1 : -1);
        break;
    default:
        moveMenu(Menu::home);
        break;
    }
}

const char *stateName() {
    switch (state) {
    case State::ready: return "ready";
    case State::prepare: return preparingRun ? "preparing" : "formatting";
    case State::settle: return "settling";
    case State::recording: return "recording";
    case State::saving: return "saving";
    case State::saved: return "saved";
    case State::fault: return "fault";
    }
    return "fault";
}
}

extern "C" void uno_format_progress(uint32_t completed, uint32_t total) {
    // The final percent is reserved for a successful mount and run directory.
    if (!total) return;
    const uint8_t percent = uint8_t(min(uint64_t(completed) * 100 / total, uint64_t(99)));
    if (formatPhase == FormatPhase::writing && formatPercent == percent) return;
    formatPhase = FormatPhase::writing;
    formatPercent = percent;
    formatDisplayDirty = true;
}

void setup(const Engine &hooks, uint8_t *scratch, size_t scratchBytes) {
    engine = hooks;
    buffer = scratch;
    capacity = scratchBytes;
    pinMode(buttonPin, INPUT_PULLUP);
    pinMode(uno_panel::clickPin, INPUT_PULLUP);
    requireRelease = rawDown = down = digitalRead(buttonPin) == LOW;
    uno_card::setupSPI();
    uno_card::setService(refreshDuringIO);
    uno_oled::setup();
    Settings first{}, second{};
    const bool a = goodSettings(first, 0), b = goodSettings(second, 1);
    if (a || b) {
        const Settings &settings = a && (!b || int32_t(first.generation - second.generation) > 0) ? first : second;
        duration = settings.seconds;
        generation = settings.generation;
    }
}

bool endPreview(bool interrupted) {
    if (!previewing) return true;
    const bool stopped = engine.preview && engine.preview(false);
    previewing = false;
    moveMenu(Menu::home);
    selection = 2;
    if (!stopped) editorError = "ADC STOP FAILED";
    else if (interrupted) editorError = "LIVE VIEW STOPPED";
    return stopped;
}

bool ownsADC() { return state == State::recording || state == State::saving; }
bool busy() { return ownsADC() || state == State::prepare || state == State::settle || formatPending; }

void service(bool host, bool usbRun, bool manual, uint64_t usbSamples, uint32_t usbSeconds, bool storageSlack) {
    uint32_t now = millis();
    if (!host) { ticket = 0; formatPending = false; }
    if (!usbRun) {
        button(host, now);
        if (formatPending && host) {
            formatPending = false;
            uint64_t identity = 0, bytes = 0;
            if (!endPreview()) { moveMenu(Menu::record); fail("ADC STOP FAILED"); }
            else if (uno_card::inspect(identity, bytes) && identity == armedCard && bytes == cardBytes &&
                     int32_t(armUntil - millis()) > 0 && engine.hostConnected())
                prepare(false);
            else fail("CARD CHANGED");
        } else if (state == State::settle && int32_t(now - deadline) >= 0) {
            uint64_t identity = 0, bytes = 0;
            if (uno_card::inspect(identity, bytes) && identity == cardID && bytes == cardBytes) startRun();
            else { uno_journal::close(); refreshMount = true; fail("CARD CHANGED"); }
        }
        if (!busy() && (!host || menu == Menu::about) && hold == ButtonHold::none && !previewing) inspect();
        now = millis();
        input(host, now);
        if (state == State::recording) {
            const uint64_t ticks = engine.ticks();
            if (ticks >= nextHeartbeat) {
                nextHeartbeat += 5000000;
                logEvent(Event::heartbeat, uno_panel::condition());
                logUrgent = true;
            }
            if (storageSlack) {
                if (uno_journal::flush(logUrgent)) logUrgent = false;
                if (uno_journal::takeFlagSaved()) {
                    flagMessage = "FLAG SAVED";
                    flagMessageUntil = millis() + 2200;
                    nextDisplay = millis();
                }
            }
        }
    }
    now = millis();
    if (int32_t(now - nextDisplay) >= 0) {
        draw(host, usbRun, manual, usbSamples, usbSeconds);
        nextDisplay = now + 1000;
    }
    if (storageSlack) uno_oled::service();
}

bool command(const char *input, char *output, size_t size) {
    constexpr char prefix[] = "SB1 HEADLESS ";
    if (strncmp(input, prefix, sizeof prefix - 1)) return false;
    unsigned long request = 0, value = 0;
    char tail;
    int offset = 0;
    output[0] = 0;
    if (sscanf(input + sizeof prefix - 1, "%8lx %n", &request, &offset) != 1 || !offset) return true;
    const char *action = input + sizeof prefix - 1 + offset;
    const char *result = "ok";
    if (!strcmp(action, "STATUS")) {
        if (!busy() && !previewing) inspect();
    } else if (busy()) result = "busy";
    else if (sscanf(action, "DURATION %lu%c", &value, &tail) == 1) {
        result = value >= 60 && value <= maxDuration && setDuration(uint32_t(value)) ? "ok" : "duration_error";
    } else if (sscanf(action, "CLOCK %lu%c", &value, &tail) == 1) {
        if (value < oldestClock || value > newestClock) result = "clock_error";
        else setClock(uint32_t(value), 2);
    } else if (!strncmp(action, "ARM ", 4)) {
        uint64_t expected = 0;
        ticket = 0;
        if (!parseCardID(action + 4, expected)) result = "invalid";
        else if (!endPreview()) result = "adc_stop";
        else if (inspect(true) && cardID == expected) {
            armedCard = expected;
            ticket = uint32_t(engine.ticks()) ^ uint32_t(engine.boot());
            if (!ticket) ticket = 1;
            armUntil = millis() + 30000u;
        } else result = "card_changed";
    } else if (sscanf(action, "FORMAT %lx%c", &value, &tail) == 1) {
        if (ticket && value == ticket && int32_t(armUntil - millis()) > 0) {
            formatPending = true;
            result = "accepted";
        } else result = "expired";
        ticket = 0;
    } else result = "invalid";
    char capacityText[21], usedText[21], savedText[21], freeText[21];
    snprintf(output, size, "SB1 HEADLESS id=%08lx state=%s result=%s seconds=%lu cid=%08lx%08lx bytes=%s used=%s saved=%s ticket=%08lx mounted=%u stack=%lu multi=1 clock=%u space=%u free=%s\n",
        request, formatPending ? "formatting" : stateName(), result, static_cast<unsigned long>(duration),
        static_cast<unsigned long>(cardID >> 32), static_cast<unsigned long>(uint32_t(cardID)),
        decimal(capacityText, cardBytes), decimal(usedText, usedBytes), decimal(savedText, lastSaved),
        static_cast<unsigned long>(ticket), unsigned(mounted), static_cast<unsigned long>(engine.stackMargin()), unsigned(clockSeconds != 0),
        unsigned(haveFree), decimal(freeText, haveFree ? freeBytes : 0));
    return true;
}

bool saveBlock(const uint16_t *words, uint16_t count, uint64_t tick) {
    if (error || !count || count > blockSamples || written > target || count > target - written) return false;
    if (partFrames == partBlocks) {
        if (!closePart(true) || !openPart(++part)) { error = true; return false; }
        partFrames = 0;
    }
    memcpy(buffer + frameHeaderBytes, words, 2u * count);
    if (!frame(2, written, tick, count, 0, 0, 2u * count)) { error = true; return false; }
    written += count;
    if (++partFrames % 128 == 0 && f_sync(&file) != FR_OK) { error = true; return false; }
    return true;
}

void finished(uint32_t reason, uint64_t boundary, uint64_t tick, uint32_t peak) {
    state = State::saving;
    draw(false);
    if (error || reason) logEvent(Event::storage, reason);
    logEvent(Event::finish, reason);
    uno_journal::close();
    if (!error) {
        memset(buffer + frameHeaderBytes, 0, 32);
        storeValue(frameHeaderBytes, written, 8);
        storeValue(frameHeaderBytes + 8, peak, 4);
        error = !frame(4, boundary, tick, 0, reason, reason ? 1 : 0, 32);
    }
    error = !closePart(!error) || error;
    if (!error) {
        for (uint32_t i = part + 1; i < plannedParts(); ++i) {
            char path[42];
            partPath(path, i);
            if (f_unlink(path) != FR_OK) { error = true; break; }
        }
    }
    lastSaved = written;
    if (!writeResult(error || reason)) error = true;
    const bool spaceOK = refreshSpace();
    uno_card::guardMedia(0);
    if (error) {
        refreshMount = !spaceOK;
        fail("CARD WRITE FAILED");
    } else if (reason) fail("RUN INTERRUPTED");
    else state = State::saved;
    moveMenu(Menu::record);
}
}
