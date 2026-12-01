#include "UnoPanel.h"
#include <math.h>

namespace uno_panel {
namespace {
constexpr unsigned columns = 120;
constexpr uint16_t empty = UINT16_MAX;
struct Range { uint16_t lo, hi; };
Range trace[columns];
constexpr uint8_t plotTop = 33, plotBottom = 103;
struct PixelRange { uint8_t top, bottom; };
PixelRange snapshot[columns];
uint16_t snapshotSpan;
bool snapshotReady;
unsigned front, filled;
uint32_t rate = previewRate, phase, windowCount, valid, clipped, errors, skipped;
uint8_t meanCount;
uint32_t meanSum;
uint64_t dcSum, squares;
Range range;
float tones[3][2];
constexpr float coefficient[] = {1.8817615f, 1.8595530f, 1.8355092f}; // 55, 60, 65 Hz at 1 kHz.
struct Health {
    uint16_t lo, hi, center, rms, hum;
    uint32_t valid, clipped, errors, skipped;
    const char *label;
} health{};
uint32_t rawAt, heldAt, repeatAt, clickAt;
bool raw, stable, fired, pending;
Input lastAxis;

void publishPlot() {
    Range bounds{empty, 0};
    for (const auto &entry : trace) {
        if (entry.lo == empty) continue;
        if (entry.lo < bounds.lo) bounds.lo = entry.lo;
        if (entry.hi > bounds.hi) bounds.hi = entry.hi;
    }
    snapshotReady = bounds.lo != empty;
    if (!snapshotReady) return;
    snapshotSpan = bounds.hi - bounds.lo;
    const unsigned oldest = (front + columns + 1 - filled) % columns;
    const auto project = [&](uint16_t code) -> uint8_t {
        return snapshotSpan ? plotBottom - unsigned(code - bounds.lo) * (plotBottom - plotTop) / snapshotSpan
                            : (plotTop + plotBottom) / 2;
    };
    for (unsigned x = 0; x < columns; ++x) {
        const Range entry = x < columns - filled ? Range{empty, 0} :
            trace[(oldest + x + filled - columns) % columns];
        snapshot[x] = entry.lo == empty ? PixelRange{UINT8_MAX, 0} : PixelRange{project(entry.hi), project(entry.lo)};
    }
}

void finishWindow() {
    health = {};
    health.valid = valid;
    health.clipped = clipped;
    health.errors = errors;
    health.skipped = skipped;
    health.label = "CHECKING";
    if (valid) {
        const double mean = double(dcSum) / valid;
        const double variance = double(squares) / valid - mean * mean;
        health.lo = range.lo;
        health.hi = range.hi;
        health.center = uint16_t(mean + 0.5);
        health.rms = uint16_t(sqrt(variance > 0 ? variance : 0) + 0.5);
        if (clipped) health.label = "CLIPPING";
        else if (errors || skipped) health.label = "CHECK COVERAGE";
        else {
            float power[3];
            for (unsigned i = 0; i < 3; ++i) {
                const float a = tones[i][0], b = tones[i][1];
                power[i] = a * a + b * b - coefficient[i] * a * b;
            }
            const float meanSquare = 2.0f * (power[1] > 0 ? power[1] : 0) / (5000.0f * 5000.0f);
            health.hum = uint16_t(sqrtf(meanSquare) + 0.5f);
            health.label = meanSquare >= 9.0f && meanSquare >= variance * 0.25 &&
                           power[1] > 4 * power[0] && power[1] > 4 * power[2] ? "60 HZ PICKUP" : "GOOD";
        }
    } else if (clipped) health.label = "CLIPPING";
    else if (skipped || errors) health.label = "CHECK COVERAGE";
    windowCount = valid = clipped = errors = skipped = meanCount = meanSum = dcSum = 0;
    squares = 0;
    range = {empty, 0};
    memset(tones, 0, sizeof tones);
}

void tick() {
    if (++windowCount == rate * 5) {
        finishWindow();
        // Freeze the complete envelope and its scale at the same boundary.
        publishPlot();
    }
    phase += 12;
    if (phase >= rate) {
        phase -= rate;
        front = (front + 1) % columns;
        trace[front] = {empty, 0};
        if (filled < columns) ++filled;
    }
}

void extend(Range &bounds, uint16_t code) {
    if (code < bounds.lo) bounds.lo = code;
    if (code > bounds.hi) bounds.hi = code;
}
}

void resetClick(uint32_t now, bool down) {
    raw = stable = down;
    rawAt = now;
    fired = down; // Suppress a release carried over from the previous screen.
    pending = false;
}

Input read(uint32_t now, bool live, bool down, int16_t vrx, int16_t vry, bool repeatVertical) {
    if (raw != down) { raw = down; rawAt = now; }
    if (stable != raw && now - rawAt >= 24) {
        stable = raw;
        if (stable) { heldAt = now; fired = false; }
        else if (!fired) {
            if (!live) return Input::click;
            if (pending && now - clickAt <= 275) { pending = false; return Input::back; }
            pending = true;
            clickAt = now;
        }
    }
    if (stable && !fired && now - heldAt >= 650) {
        fired = true;
        pending = false;
        return Input::hold;
    }
    if (pending && !stable && now - clickAt > 275) {
        pending = false;
        if (live) return Input::click;
    }
    if (raw || stable) return Input::none;
    Input axis = Input::none;
    // Map the rotated joystick axes with the connector facing up.
    if (vrx >= 0 && vrx < 4700) axis = Input::up;
    else if (vrx > 11600) axis = Input::down;
    else if (vry > 11600) axis = Input::left;
    else if (vry >= 0 && vry < 4700) axis = Input::right;
    if (axis == Input::none) { lastAxis = axis; return axis; }
    if (lastAxis != axis) {
        lastAxis = axis;
        repeatAt = now + 350;
        return axis;
    }
    if (!repeatVertical || int32_t(now - repeatAt) < 0 || axis == Input::left || axis == Input::right) return Input::none;
    repeatAt = now + 135;
    return axis;
}

void reset(uint32_t hz) {
    rate = hz;
    front = phase = 0;
    filled = 1;
    snapshotReady = false;
    snapshotSpan = 0;
    for (auto &entry : trace) entry = {empty, 0};
    windowCount = valid = clipped = errors = skipped = meanCount = meanSum = dcSum = 0;
    squares = 0;
    range = {empty, 0};
    memset(tones, 0, sizeof tones);
    health = {};
    health.label = "CHECKING";
}
void gap(unsigned count) {
    while (count--) { ++skipped; tick(); }
}
void samples(const uint16_t *words, unsigned count) {
    for (unsigned index = 0; index < count; ++index) {
        const uint16_t word = words[index], code = word & 0x3fff;
        if (word & 0x8000) ++errors;
        else {
            extend(trace[front], code);
            if (code == 0 || code == 0x3fff) ++clipped;
            else {
                extend(range, code);
                ++valid;
                dcSum += code;
                squares += uint32_t(code) * code;
            }
        }
        meanSum += code;
        if (++meanCount == rate / 1000) {
            const float value = float(meanSum) / meanCount - 8192.0f;
            for (unsigned i = 0; i < 3; ++i) {
                const float next = value + coefficient[i] * tones[i][0] - tones[i][1];
                tones[i][1] = tones[i][0];
                tones[i][0] = next;
            }
            meanCount = meanSum = 0;
        }
        tick();
    }
}
void dots(uint8_t row, uint8_t *pixels, uint8_t page, bool focused) {
    if (row != 6 && row != 8 && row != 10) return;
    const bool current = (row - 6) / 2 == page;
    pixels[124] = current ? 0x18 : 0;
    pixels[125] = current ? 0x3c : 0x18;
    pixels[126] = current ? 0x18 : 0;
    if (focused && current) {
        pixels[121] = pixels[127] = 0x7e;
        pixels[122] |= 0x42;
        pixels[123] |= 0x42;
        pixels[124] |= 0x42;
        pixels[125] |= 0x42;
        pixels[126] |= 0x42;
    }
}
void plot(uint8_t row, uint8_t *pixels) {
    if (row < plotTop / 8 || row > plotBottom / 8 || !snapshotReady) return;
    for (unsigned x = 0; x < columns; ++x) {
        const PixelRange entry = snapshot[x];
        if (entry.top != UINT8_MAX) {
            if (entry.top / 8 == row) pixels[x] |= 1u << (entry.top & 7);
            if (entry.bottom / 8 == row) pixels[x] |= 1u << (entry.bottom & 7);
            if ((x & 3u) == 0) {
                for (unsigned mark : {2u, 6u}) {
                    const unsigned y = row * 8 + mark;
                    if (entry.top < y && y < entry.bottom) pixels[x] |= 1u << mark;
                }
            }
        }
        if (x == 0 || x == columns / 2 || x == columns - 1) pixels[x] |= row == plotTop / 8 ? 0x40 : 0x44;
        if (row == plotBottom / 8 && (x & 1) == 0) pixels[x] |= 0x80;
    }
}
void plotLabel(char *text, size_t size) {
    if (snapshotReady) snprintf(text, size, "SPAN %u ADC CODES", unsigned(snapshotSpan));
    else snprintf(text, size, "%s", condition() == 0 ? "COLLECTING A0" : "NO PLOT COVERAGE");
}
uint32_t condition() {
    if (!health.label || !strcmp(health.label, "CHECKING")) return 0;
    if (health.clipped) return 2;
    if (health.errors || health.skipped) return 3;
    return !strcmp(health.label, "60 HZ PICKUP") ? 4 : 1;
}
void noise(uno_oled::Lines &lines) {
    if (!condition()) {
        snprintf(lines[3], sizeof lines[3], "COLLECTING 5 SEC");
        return;
    }
    if (health.valid) {
        snprintf(lines[2], sizeof lines[2], "RMS %u ADC CODES", unsigned(health.rms));
        snprintf(lines[3], sizeof lines[3], "P-P %u ADC CODES", unsigned(health.hi - health.lo));
    }
    snprintf(lines[5], sizeof lines[5], "%s", health.label);
}
void quality(uno_oled::Lines &lines) {
    snprintf(lines[1], sizeof lines[1], "%s", health.label ? health.label : "CHECKING");
    if (!health.valid && !health.clipped && !health.errors && !health.skipped) return;
    snprintf(lines[2], sizeof lines[2], "BASE %u RMS %u", unsigned(health.center), unsigned(health.rms));
    snprintf(lines[3], sizeof lines[3], "MIN %u MAX %u", unsigned(health.lo), unsigned(health.hi));
    snprintf(lines[4], sizeof lines[4], "P-P %u 60HZ %u", unsigned(health.hi - health.lo), unsigned(health.hum));
    snprintf(lines[5], sizeof lines[5], "CLIP %lu ERR %lu", (unsigned long) health.clipped, (unsigned long) health.errors);
    const uint32_t examined = health.valid + health.clipped + health.errors;
    snprintf(lines[6], sizeof lines[6], "CHECKED %lu%%", (unsigned long)(examined * 100 / (rate * 5)));
}
}
