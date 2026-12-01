#include "UnoHeadless.h"
#include "UnoCardSPI.h"
#include "UnoOLED.h"
#include "UnoPanel.h"
#include "EEPROM.h"
extern "C" {
#include "diskio.h"
}
#include <cassert>
#include <cstdlib>
#include <fcntl.h>
#include <cmath>
#include <string>
#include <unistd.h>
#include <vector>

namespace {
constexpr LBA_t sectors = 16u * 1024 * 1024;
constexpr uint64_t capacity = uint64_t(sectors) * 512;
uint64_t cid = 0x0123456789abcdef;
uint32_t timeMS;
uint64_t guardedCID;
int16_t stickX = 8192, stickY = 8192;
uint8_t framePixels[16][128];
bool idlePreview, previewStopFailure, previewStartFailure;
unsigned previewStarts, previewStops;
bool infoIcon;
bool pushed, stickPushed, host, stopped, present = true;
void (*cardService)();
bool formatTest, failFormatWrite, preparingShown, checkingShown, completionShown, formatPreviewSaved;
unsigned lastFormatPercent;
int disk = -1;
unsigned starts;
uint64_t runTarget;
uno_oled::Lines screen{};
char answer[384];

uint32_t crc(const uint8_t *bytes, size_t size, uint32_t value) {
    while (size--) {
        value ^= *bytes++;
        for (unsigned bit = 0; bit < 8; ++bit) value = (value >> 1) ^ (value & 1 ? 0xedb88320u : 0);
    }
    return value;
}
uint64_t timeUS() { return uint64_t(timeMS) * 1000 + 1; }
uint64_t start(uint64_t stream, uint64_t target) {
    assert(stream);
    ++starts;
    runTarget = target;
    return timeUS();
}
void stop(bool fault) { assert(!fault); stopped = true; }
void step(uint32_t stepMS = 0) { timeMS += stepMS; uno_headless::service(host, false, false, 0, 0); }
void tilt(int16_t x, int16_t y) {
    stickX = x; stickY = y; step(30);
    stickX = stickY = 8192; step(30);
}
void select() {
    stickPushed = true; step(1); step(25);
    stickPushed = false; step(1); step(25);
    step(300);
}
void screenshot(const char *name) {
    const char *folder = getenv("UNO_OLED_FRAMES");
    if (!folder) return;
    const auto path = std::string(folder) + "/" + name + ".pbm";
    auto *file = fopen(path.c_str(), "wb");
    assert(file);
    fprintf(file, "P4\n128 128\n");
    for (unsigned y = 0; y < 128; ++y) {
        for (unsigned first = 0; first < 128; first += 8) {
            uint8_t byte = 0;
            for (unsigned x = 0; x < 8; ++x)
                if (!(framePixels[y / 8][first + x] & (1u << (y % 8)))) byte |= 0x80 >> x;
            fputc(byte, file);
        }
    }
    assert(fclose(file) == 0);
}

void checkOLEDOrientation() {
    // Use an asymmetric pattern across all 128 rows and columns.
    const auto lit = [](unsigned x, unsigned y) { return (29 * x + 17 * y + x * y) % 37 < 17; };
    for (uint8_t logicalPage = 0; logicalPage < 16; ++logicalPage) {
        uint8_t page[128]{};
        for (unsigned x = 0; x < sizeof page; ++x)
            for (unsigned bit = 0; bit < 8; ++bit)
                if (lit(x, logicalPage * 8 + bit)) page[x] |= 1u << bit;
        for (uint8_t bit = 0; bit < 8; ++bit) {
            uint8_t column[16];
            const auto x = uno_oled::rotateColumnClockwise(page, logicalPage, bit, column);
            assert(x == 127 - (logicalPage * 8 + bit));
            for (unsigned y = 0; y < 128; ++y)
                assert(bool(column[y / 8] & (1u << (y % 8))) == lit(y, 127 - x));
        }
    }
}

void checkFormatBar(unsigned percent) {
    const auto &bar = framePixels[9];
    assert(bar[1] == 0 && bar[2] == 0xff && bar[125] == 0xff && bar[126] == 0);
    for (unsigned x = 3; x < 125; ++x)
        assert(bar[x] == (x <= 2 + 122 * percent / 100 ? 0xff : 0x81));
}
void press() { pushed = true; step(); step(30); }
void release() { pushed = false; step(); step(30); }
const char *request(const std::string &action) {
    assert(uno_headless::command(("SB1 HEADLESS a1 " + action).c_str(), answer, sizeof answer));
    assert(strstr(answer, "id=000000a1"));
    return answer;
}
std::string field(const char *name) {
    std::string line(answer);
    const auto start = line.find(std::string(" ") + name + "=");
    assert(start != std::string::npos);
    const auto value = start + strlen(name) + 2;
    return line.substr(value, line.find_first_of(" \n", value) - value);
}
void copyFixture(const char *sourcePath, const char *path) {
    FIL source{};
    assert(f_open(&source, sourcePath, FA_READ) == FR_OK);
    auto *target = fopen(path, "wb");
    assert(target);
    char bytes[2048];
    UINT count = 0;
    do {
        assert(f_read(&source, bytes, sizeof bytes, &count) == FR_OK);
        assert(fwrite(bytes, 1, count, target) == count);
    } while (count);
    assert(fclose(target) == 0);
    assert(f_close(&source) == FR_OK);
}
}

TestEEPROM EEPROM;
uint32_t millis() { return timeMS; }
int digitalRead(uint8_t pin) {
    assert(pin == uno_headless::buttonPin || pin == uno_panel::clickPin);
    return (pin == uno_headless::buttonPin ? pushed : stickPushed) ? LOW : HIGH;
}
void pinMode(uint8_t pin, int mode) { assert((pin == uno_headless::buttonPin || pin == uno_panel::clickPin) && mode == INPUT_PULLUP); }
const HardwareID *R_BSP_UniqueIdGet() {
    static const HardwareID identity{{0x101, 0x102, 0x103, 0x104}};
    return &identity;
}
void uno_card::setupSPI() {}
void uno_card::guardMedia(uint64_t identity) { guardedCID = identity; }
void uno_card::setService(void (*callback)()) { cardService = callback; }
bool uno_card::inspect(uint64_t &identity, uint64_t &bytes) {
    identity = cid;
    bytes = capacity;
    return present && (!guardedCID || guardedCID == cid);
}
void uno_oled::setup() {}
void uno_oled::draw(const Lines &lines, Paint paint) {
    memcpy(screen, lines, sizeof screen);
    for (uint8_t row = 0; row < 16; ++row) rasterize(lines, paint, row, framePixels[row]);
    const auto &pixels = framePixels[0];
    infoIcon = std::any_of(pixels + 116, pixels + 128, [](uint8_t value) { return value != 0; });
    if (!formatTest) return;
    if (!strcmp(screen[3], "PREPARING CARD")) {
        preparingShown = true;
        checkFormatBar(0);
        screenshot("10-format-prepare");
    } else if (!strcmp(screen[3], "WRITING FAT32")) {
        unsigned percent = 0;
        assert(preparingShown && sscanf(screen[4], "%u%%", &percent) == 1);
        assert(percent >= lastFormatPercent && percent <= 99);
        lastFormatPercent = percent;
        checkFormatBar(percent);
        if (!failFormatWrite && !formatPreviewSaved && percent >= 50) {
            screenshot("11-format-progress");
            formatPreviewSaved = true;
        }
    } else if (!strcmp(screen[3], "CHECKING CARD")) {
        checkingShown = true;
        checkFormatBar(99);
        screenshot("12-format-check");
    } else if (!strcmp(screen[4], "FORMAT COMPLETE")) {
        completionShown = true;
        checkFormatBar(100);
        screenshot("13-format-complete");
    }
}
void uno_oled::service() {}

extern "C" DSTATUS disk_initialize(BYTE drive) { return disk_status(drive); }
extern "C" DSTATUS disk_status(BYTE drive) { return drive || !present || (guardedCID && guardedCID != cid) ? STA_NOINIT : 0; }
extern "C" DRESULT disk_read(BYTE drive, BYTE *out, LBA_t first, UINT count) {
    if (disk_status(drive) || first >= sectors || count > sectors - first) return RES_PARERR;
    const size_t size = size_t(count) * 512;
    if (formatTest) cardService();
    return pread(disk, out, size, off_t(first) * 512) == ssize_t(size) ? RES_OK : RES_ERROR;
}
extern "C" DRESULT disk_write(BYTE drive, const BYTE *bytes, LBA_t first, UINT count) {
    if (disk_status(drive) || first >= sectors || count > sectors - first) return RES_PARERR;
    const size_t size = size_t(count) * 512;
    if (formatTest) {
        timeMS += count;
        cardService();
        if (failFormatWrite && lastFormatPercent > 0) return RES_ERROR;
    }
    return pwrite(disk, bytes, size, off_t(first) * 512) == ssize_t(size) ? RES_OK : RES_ERROR;
}
extern "C" DRESULT disk_ioctl(BYTE drive, BYTE op, void *value) {
    if (disk_status(drive)) return RES_NOTRDY;
    switch (op) {
    case CTRL_SYNC: return RES_OK;
    case GET_SECTOR_COUNT: *static_cast<LBA_t *>(value) = sectors; return RES_OK;
    case GET_SECTOR_SIZE: *static_cast<WORD *>(value) = 512; return RES_OK;
    case GET_BLOCK_SIZE: *static_cast<DWORD *>(value) = 1; return RES_OK;
    default: return RES_PARERR;
    }
}

void checkPanel() {
    using uno_panel::Input;
    using uno_panel::read;
    assert(read(0, false, false, -1, -1) == Input::none);
    assert(read(30, false, false, 8192, 8192) == Input::none);
    assert(read(60, false, false, 13000, 8192) == Input::down);
    assert(read(90, false, false, 3000, 8192) == Input::up);
    assert(read(120, false, false, 8192, 13000) == Input::left);
    assert(read(150, false, false, 8192, 3000) == Input::right);
    assert(read(180, true, false, 13000, 8192) == Input::down);
    assert(read(210, false, false, 8192, 8192) == Input::none);
    assert(read(240, false, false, 3000, 8192, false) == Input::up);
    assert(read(850, false, false, 3000, 8192, false) == Input::none);
    assert(read(880, false, false, 8192, 8192) == Input::none);
    uint16_t waveform[2000];
    for (unsigned i = 0; i < 2000; ++i)
        waveform[i] = uint16_t(8000 + 30 * std::sin(6.28318530718 * 60 * i / 2000));
    uno_panel::reset(2000);
    for (unsigned j = 0; j < 4; ++j) uno_panel::samples(waveform, 2000);
    assert(uno_panel::condition() == 0);
    uno_panel::samples(waveform, 2000);
    assert(uno_panel::condition() == 4);
    uint8_t page[128]{};
    uno_panel::plot(8, page);
    uno_panel::dots(8, page, 1, false);
    assert(page[125] == 0x3c && page[124] != 0);
    assert(std::any_of(page, page + 120, [](uint8_t item) { return item != 0; }));
    uint8_t frozen[128]{};
    uno_panel::plot(8, frozen);
    std::fill(waveform, waveform + 2000, uint16_t(8192));
    for (unsigned j = 0; j < 4; ++j) uno_panel::samples(waveform, 2000);
    uint8_t betweenUpdates[128]{};
    uno_panel::plot(8, betweenUpdates);
    assert(!memcmp(frozen, betweenUpdates, sizeof frozen));
    assert(uno_panel::condition() == 4);
    uno_panel::samples(waveform, 2000);
    assert(uno_panel::condition() == 1);
    waveform[0] = 0;
    for (unsigned j = 0; j < 5; ++j) uno_panel::samples(waveform, 2000);
    assert(uno_panel::condition() == 2);
    uno_panel::gap(10);
    waveform[0] = 8192;
    for (unsigned j = 0; j < 5; ++j) uno_panel::samples(waveform, 2000);
    assert(uno_panel::condition() == 3);
}

int main(int argc, char **argv) {
    assert(argc == 3);
    checkOLEDOrientation();
    checkPanel();
    disk = open(argv[1], O_CREAT | O_EXCL | O_RDWR, 0600);
    assert(disk >= 0 && ftruncate(disk, capacity) == 0);
    uint8_t scratch[2112];
    uno_headless::setup({start, stop, [] {}, crc, timeUS, [] { return uint64_t(0xFEED90); },
                         [] { return host; }, [] { return uint32_t(2600); },
                         [](int16_t &x, int16_t &y) { x = stickX; y = stickY; return true; },
                         [](bool active) {
                             assert(active != idlePreview);
                             if (active) {
                                 if (previewStartFailure) return false;
                                 ++previewStarts;
                                 idlePreview = true;
                                 return true;
                             }
                             ++previewStops;
                             idlePreview = false;
                             return !previewStopFailure;
                         }}, scratch, sizeof scratch);
    host = true;
    request("STATUS");
    assert(field("seconds") == "3600" && field("mounted") == "0");
    assert(field("cid") == "0123456789abcdef" && field("bytes") == "8589934592");
    assert(field("saved") == "0" && field("ticket") == "00000000" && field("stack") == "2600");
    assert(field("space") == "0" && field("free") == "0");
    step(31);
    assert(!strcmp(screen[0], "SIGNAL BENCH") && !strcmp(screen[2], "> RECORD"));
    assert(framePixels[5][12] == 0x03 && framePixels[7][12] == 0x02);
    assert(framePixels[4][0] == 0x7f);
    screenshot("01-home");
    tilt(3000, 8192);
    assert(!strcmp(screen[7], "> ABOUT"));
    stickPushed = true; step(1); step(25);
    stickPushed = false; step(1); step(25);
    step(250);
    assert(!strcmp(screen[0], "<  ABOUT") && infoIcon);
    assert(!strcmp(screen[2], "FIRMWARE 1.6.5"));
    assert(!strcmp(screen[4], "TOTAL 8.5 GB") && !strcmp(screen[5], "FAT32 REQUIRED"));
    present = false;
    step(2500);
    assert(!strcmp(screen[4], "NO MICROSD CARD"));
    present = true;
    step(2500);
    tilt(3000, 8192);
    assert(framePixels[0][0] == 0xff);
    assert(!strcmp(screen[0], "<  ABOUT"));
    select();
    tilt(13000, 8192);
    tilt(13000, 8192);
    assert(!strcmp(screen[4], "> LIVE VIEW"));
    select();
    assert(idlePreview && !strcmp(screen[0], "<  A0 NOISE"));
    assert(!strcmp(screen[3], "COLLECTING 5 SEC"));
    uint16_t ambient[2000];
    for (unsigned i = 0; i < 2000; ++i)
        ambient[i] = uint16_t(8200 + (25 + 12 * std::sin(6.28318530718 * 3 * i / 2000)) *
                              std::sin(6.28318530718 * 60 * i / 2000));
    for (unsigned i = 0; i < 10; ++i) { uno_panel::samples(ambient, 2000); step(1000); }
    assert(!strncmp(screen[2], "RMS ", 4));
    screenshot("02-ambient");
    tilt(8192, 3000);
    assert(framePixels[6][121] == 0x7e);
    tilt(13000, 8192);
    assert(!strcmp(screen[0], "<  QUALITY"));
    assert(framePixels[8][121] == 0x7e);
    screenshot("03-quality");
    tilt(13000, 8192);
    assert(!strcmp(screen[0], "<  LAST 10S"));
    assert(framePixels[10][121] == 0x7e);
    screenshot("04-waveform");
    tilt(3000, 8192);
    assert(!strcmp(screen[0], "<  QUALITY"));
    tilt(8192, 13000); // Return from the dots to the page.
    assert(framePixels[8][121] == 0);
    tilt(8192, 13000); // Back from the page once the dot rail is left.
    assert(!idlePreview && !strcmp(screen[4], "> LIVE VIEW"));
    for (unsigned cycle = 0; cycle < 16; ++cycle) {
        select();
        assert(idlePreview && !strcmp(screen[0], "<  A0 NOISE"));
        if (cycle & 1) {
            tilt(3000, 8192);
            select(); // Focused Back.
        } else tilt(8192, 13000); // Direct Back.
        assert(!idlePreview && !strcmp(screen[4], "> LIVE VIEW"));
    }
    assert(previewStarts == 17 && previewStops == previewStarts);

    select();
    stickPushed = true; step(1); step(25);
    assert(uno_headless::endPreview(true)); // ADC stops while a click is held.
    stickPushed = false; step(1); step(25); step(300);
    assert(!idlePreview && !strcmp(screen[0], "SIGNAL BENCH"));
    assert(!strcmp(screen[1], "LIVE VIEW STOPPED"));

    select();
    previewStopFailure = true;
    const unsigned beforeStop = previewStops;
    assert(!uno_headless::endPreview());
    step();
    assert(!idlePreview && !strcmp(screen[1], "ADC STOP FAILED"));
    assert(uno_headless::endPreview() && previewStops == beforeStop + 1);
    previewStopFailure = false;

    select();
    assert(idlePreview);
    assert(uno_headless::endPreview()); // Handoff to USB.
    step();
    assert(!idlePreview && !strcmp(screen[4], "> LIVE VIEW"));
    assert(previewStops == previewStarts);

    previewStartFailure = true;
    select();
    assert(!idlePreview && !strcmp(screen[3], "PREVIEW UNAVAILABLE"));
    previewStartFailure = false;
    tilt(8192, 13000);
    tilt(3000, 8192);
    tilt(3000, 8192);
    assert(!strcmp(screen[6], "> CLOCK"));
    select();
    assert(!strcmp(screen[2], "UTC TIME UNSET"));
    assert(framePixels[7][12] == 0x03 && framePixels[8][12] == 0);

    const auto checkClock = [](const char *text) {
        uint8_t expected[128]{};
        uno_oled::paintText(text, 15, expected);
        for (unsigned i = 15; i < 63; ++i) assert(framePixels[0][i] == (expected[i] | 0x80));
    };
    request("CLOCK 1832934896");
    step();
    checkClock("12:34:56");
    assert(!strcmp(screen[2], "DATE  2028-01-31"));
    assert(!strcmp(screen[4], "  +1 SECOND") && !strcmp(screen[5], "  -1 SECOND"));
    assert(framePixels[9][12] == 0x02 && framePixels[11][12] == 0x02);
    screenshot("07-clock");
    step(1000);
    checkClock("12:34:57");
    tilt(13000, 8192);
    select();
    checkClock("12:34:58");
    tilt(13000, 8192);
    select();
    checkClock("12:34:57");
    tilt(3000, 8192);
    tilt(3000, 8192);
    select(); // January 31 to leap February. Left through the first field drops the draft.
    tilt(8192, 3000);
    tilt(3000, 8192);
    assert(!strcmp(screen[2], "DATE  2028-02-29"));
    tilt(8192, 13000);
    tilt(8192, 13000);
    assert(!strcmp(screen[0], "<  CLOCK") && !strcmp(screen[2], "DATE  2028-01-31"));

    request("CLOCK 1772323199");
    select();
    assert(!strcmp(screen[0], "<  SET UTC") && !strcmp(screen[4], "TIME  23:59:59"));
    for (unsigned field = 0; field < 5; ++field) tilt(8192, 3000);
    stickX = 3000; step(30); step(600);
    stickX = 8192; step(30);
    assert(!strcmp(screen[2], "DATE  2026-03-01") && !strcmp(screen[4], "TIME  00:00:00"));
    assert(framePixels[9][72] == 0x03 && framePixels[9][36] == 0x02);
    screenshot("08-seconds");
    tilt(13000, 8192);
    assert(!strcmp(screen[2], "DATE  2026-02-28") && !strcmp(screen[4], "TIME  23:59:59"));
    tilt(3000, 8192);
    tilt(8192, 3000);
    assert(!strcmp(screen[6], "> SAVE UTC") && framePixels[13][12] == 0x03);
    screenshot("09-save-clock");
    select();
    assert(!strcmp(screen[2], "DATE  2026-03-01"));
    checkClock("00:00:00");

    tilt(8192, 13000);
    assert(!strcmp(screen[0], "SIGNAL BENCH"));
    tilt(13000, 8192);
    tilt(13000, 8192);
    tilt(13000, 8192);
    tilt(13000, 8192);
    select();
    assert(!strcmp(screen[0], "<  CLOCK"));
    tilt(13000, 8192);
    request("CLOCK 4102444799");
    step();
    select();
    assert(!strcmp(screen[7], "CLOCK LIMIT"));
    tilt(8192, 13000);
    request("DURATION 60");
    assert(field("seconds") == "60");
    request("DURATION 86401");
    assert(field("result") == "duration_error" && field("seconds") == "60");

    request("ARM 10123456789abcdef");
    assert(field("result") == "invalid" && field("ticket") == "00000000");
    request("ARM 0123456789ABCDEF");
    assert(field("result") == "ok");
    const auto stale = field("ticket");
    cid = 0x2222;
    request("FORMAT " + stale);
    assert(field("result") == "accepted");
    step();
    request("STATUS");
    assert(field("state") == "fault" && field("mounted") == "0");
    step(2500);
    request("ARM 2222");
    const auto disconnected = field("ticket");
    host = false;
    step();
    host = true;
    request("FORMAT " + disconnected);
    assert(field("result") == "expired");
    formatTest = failFormatWrite = true;
    request("ARM 2222");
    request("FORMAT " + field("ticket"));
    assert(field("result") == "accepted");
    step();
    assert(preparingShown && lastFormatPercent > 0 && !checkingShown && !completionShown && guardedCID == 0);
    request("STATUS");
    assert(field("state") == "fault" && field("mounted") == "0");
    assert(!strcmp(screen[3], "FORMAT FAILED"));
    screenshot("14-format-failed");
    failFormatWrite = preparingShown = false;
    lastFormatPercent = 0;
    request("ARM 2222");
    request("FORMAT " + field("ticket"));
    assert(field("result") == "accepted");
    step();
    assert(preparingShown && lastFormatPercent > 0 && checkingShown && completionShown);
    formatTest = false;
    request("STATUS");
    assert(field("mounted") == "1" && field("state") == "ready");
    assert(field("space") == "1" && std::stoull(field("free")) > 0);
    assert(std::stoull(field("bytes")) == std::stoull(field("free")) + std::stoull(field("used")));
    uint8_t mbr[512];
    assert(disk_read(0, mbr, 0, 1) == RES_OK && mbr[510] == 0x55 && mbr[511] == 0xaa);
    assert(mbr[450] == 0x0b || mbr[450] == 0x0c);

    FIL previous{};
    assert(f_open(&previous, "0:/PRIOR.TXT", FA_CREATE_NEW | FA_WRITE) == FR_OK);
    assert(f_close(&previous) == FR_OK);
    press(); step(6000); release();
    assert(starts == 0 && f_stat("0:/PRIOR.TXT", nullptr) == FR_OK);
    host = false;
    press(); step(4999); release();
    assert(starts == 0 && f_stat("0:/PRIOR.TXT", nullptr) == FR_OK);
    request("DURATION 86400");
    press(); step(5000); release();
    assert(starts == 0 && f_stat("0:/PRIOR.TXT", nullptr) == FR_OK);
    assert(!strcmp(screen[3], "NOT ENOUGH SPACE"));
    request("DURATION 60");
    request("CLOCK 1795977600");
    assert(field("result") == "ok" && field("clock") == "1");
    press(); step(5000);
    assert(starts == 0 && f_stat("0:/PRIOR.TXT", nullptr) == FR_OK);
    assert(!strcmp(screen[2], "15 SECONDS LEFT"));
    release();
    step(14900);
    assert(starts == 0);
    step(100);
    assert(starts == 1 && runTarget == 6'000'000 && uno_headless::ownsADC());
    uint16_t readings[1024]{};
    readings[1] = 0x3fff;
    readings[2] = 0x8000;
    stickPushed = true; step(1); step(25);
    stickPushed = false; step(1); step(25);
    for (unsigned i = 0; i < 4; ++i) {
        step(11);
        assert(uno_headless::saveBlock(readings, 1024, timeUS()));
    }
    step(300);
    assert(!strcmp(screen[5], "> ADD FLAG"));
    screenshot("05-recording");
    tilt(8192, 3000);
    tilt(13000, 8192);
    assert(!strcmp(screen[0], "<  QUALITY") && uno_headless::ownsADC());
    tilt(8192, 13000);
    tilt(8192, 13000);
    assert(!strcmp(screen[0], "<  RUN MENU") && uno_headless::ownsADC());
    assert(!strcmp(screen[5], "> SIGNAL QUALITY"));
    screenshot("06-run-menu");
    tilt(3000, 8192);
    tilt(3000, 8192);
    assert(framePixels[0][0] == 0xff);
    select();
    assert(!strcmp(screen[0], "<  QUALITY") && uno_headless::ownsADC());
    tilt(8192, 13000);
    tilt(13000, 8192);
    select();
    assert(!strcmp(screen[0], "<  LAST 10S") && uno_headless::ownsADC());
    step(5000);
    press(); step(5000);
    assert(stopped);
    uno_headless::finished(0, 4096, timeUS(), 2);
    release();
    request("STATUS");
    assert(field("saved") == "4096" && field("state") == "saved");
    timeMS += 1000;
    uno_headless::service(true, true, true, 8'640'000'000, 86400);
    assert(!strcmp(screen[5], "SENT 8640000000"));
    const auto copyRun = [&](const char *name) {
        for (const std::string file : {"U0000000.SBR", "RUNMETA.BIN", "EVENTS.BIN", "RESULT.BIN", "FWVER.TXT"}) {
            const std::string tail = std::string(name) + "/" + file;
            copyFixture(("0:/SBRUNS/" + tail).c_str(), (std::string(argv[2]) + "/" + tail).c_str());
        }
    };
    copyRun("R0000001");
    stopped = false;
    step(30);
    press(); step(5000); release(); step(15000);
    assert(starts == 2 && uno_headless::ownsADC());
    step(11);
    assert(uno_headless::saveBlock(readings, 1024, timeUS()));
    press(); step(5000);
    assert(stopped);
    uno_headless::finished(0, 1024, timeUS(), 2);
    release();
    assert(f_stat("0:/PRIOR.TXT", nullptr) == FR_OK);
    assert(f_stat("0:/SBRUNS/R0000001/U0000000.SBR", nullptr) == FR_OK);
    copyRun("R0000001");
    copyRun("R0000002");

    present = false;
    step(2500);
    request("STATUS");
    assert(field("state") == "ready" && field("saved") == "0" && field("mounted") == "0");
    present = true;
    step(2500);
    request("STATUS");
    assert(field("state") == "saved" && field("saved") == "1024");
    // Damage the receipt without touching its raw part, then simulate a remount.
    const char *receiptPath = "0:/SBRUNS/R0000002/RESULT.BIN";
    FIL receipt{};
    assert(f_open(&receipt, receiptPath, FA_READ | FA_WRITE) == FR_OK);
    uint8_t receiptBytes[16]{};
    UINT receiptSize = 0;
    assert(f_read(&receipt, receiptBytes, sizeof receiptBytes, &receiptSize) == FR_OK && receiptSize == sizeof receiptBytes);
    assert(f_lseek(&receipt, 0) == FR_OK);
    uint8_t damaged = receiptBytes[0] ^ 1;
    assert(f_write(&receipt, &damaged, 1, &receiptSize) == FR_OK && receiptSize == 1 && f_close(&receipt) == FR_OK);
    present = false; step(2500);
    present = true; step(2500);
    request("STATUS");
    assert(field("state") == "fault" && field("saved") == "0" && !strcmp(screen[3], "RUN MAY BE INCOMPLETE"));
    assert(f_stat("0:/SBRUNS/R0000002/U0000000.SBR", nullptr) == FR_OK);
    assert(f_open(&receipt, receiptPath, FA_WRITE) == FR_OK);
    assert(f_write(&receipt, receiptBytes, sizeof receiptBytes, &receiptSize) == FR_OK &&
           receiptSize == sizeof receiptBytes && f_close(&receipt) == FR_OK);

    press(); step(5000); release();
    assert(uno_headless::busy() && !uno_headless::ownsADC() && guardedCID == cid);
    press(); step(5000); release();
    assert(starts == 2 && !uno_headless::busy() && !guardedCID);
    assert(f_stat("0:/SBRUNS/R0000003", nullptr) == FR_NO_FILE);
    assert(f_stat("0:/SBRUNS/R0000002/U0000000.SBR", nullptr) == FR_OK);

    press(); step(5000); release();
    const uint64_t priorCID = cid;
    cid ^= 1;
    step(15000);
    assert(starts == 2 && !uno_headless::busy() && !guardedCID);
    request("STATUS");
    assert(field("state") == "fault");
    cid = priorCID;
    step(2500);
    assert(f_stat("0:/SBRUNS/R0000001/U0000000.SBR", nullptr) == FR_OK);
    assert(f_stat("0:/SBRUNS/R0000002/U0000000.SBR", nullptr) == FR_OK);

    press(); step(5000); release(); step(15000);
    assert(starts == 3 && uno_headless::ownsADC() && guardedCID == cid);
    assert(uno_headless::saveBlock(readings, 1024, timeUS()));
    present = false;
    assert(!uno_headless::saveBlock(readings, 1024, timeUS()));
    uno_headless::finished(1, 1024, timeUS(), 2);
    assert(!uno_headless::busy() && !guardedCID);
    present = true;
    step(2500);
    assert(f_stat("0:/SBRUNS/R0000001/U0000000.SBR", nullptr) == FR_OK);
    assert(f_stat("0:/SBRUNS/R0000002/U0000000.SBR", nullptr) == FR_OK);

    // A natural end during a partial Stop hold must never reserve a new run.
    press(); step(5000); release(); step(15000);
    assert(starts == 4 && uno_headless::ownsADC());
    assert(uno_headless::saveBlock(readings, 1024, timeUS()));
    stopped = false;
    press(); step(2000);
    uno_headless::finished(0, 1024, timeUS(), 2);
    step(3100);
    assert(starts == 4 && !uno_headless::busy() && !stopped);
    request("STATUS");
    assert(field("state") == "saved" && field("saved") == "1024");
    release();

    tilt(8192, 13000);
    assert(!strcmp(screen[0], "SIGNAL BENCH"));
    for (unsigned i = 0; i < 3; ++i) tilt(13000, 8192);
    select();
    assert(!strcmp(screen[0], "<  CARD"));
    select();
    assert(!strcmp(screen[0], "<  ERASE CARD"));
    select(); // Cancel preserves the existing virtual recordings.
    assert(f_stat("0:/SBRUNS/R0000001/U0000000.SBR", nullptr) == FR_OK);
    select();
    tilt(13000, 8192);
    preparingShown = checkingShown = completionShown = false;
    lastFormatPercent = 0;
    formatTest = true;
    select();
    assert(preparingShown && lastFormatPercent > 0 && checkingShown && completionShown);
    formatTest = false;
    assert(f_stat("0:/SBRUNS/R0000001/U0000000.SBR", nullptr) == FR_NO_PATH);
    present = false;
    step(2500);
    assert(!strcmp(screen[2], "NO SD CARD") && !*screen[4] && framePixels[9][2] == 0);
    assert(close(disk) == 0);
    assert(unlink(argv[1]) == 0);
    puts("PASS: OLED rotation, navigation, clock, Live View, virtual FAT32 runs and media recovery, button hold isolation, receipt validation, card removal, and format progress with write failure coverage.");
}
