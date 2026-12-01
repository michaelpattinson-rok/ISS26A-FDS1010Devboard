#pragma once
#include <Arduino.h>

namespace uno_headless {
constexpr char firmwareVersion[] = "1.6.5";
constexpr uint8_t buttonPin = 7;
constexpr uint32_t reservedGPIO = (1u << 2) | (1u << 7) | (15u << 10) | (1u << 16) | (3u << 18);
constexpr uint32_t rate = 100000;
constexpr uint16_t blockSamples = 1024;
constexpr uint32_t defaultDuration = 3600;
constexpr uint32_t maxDuration = 86400;
constexpr uint32_t partBlocks = 500000;
constexpr uint64_t maxSamples = uint64_t(rate) * maxDuration;
constexpr uint16_t envelopeBytes = 64;
constexpr uint16_t frameHeaderBytes = 64;
constexpr uint16_t endBytes = frameHeaderBytes + 32;

enum class State : uint8_t { ready, prepare, settle, recording, saving, saved, fault };

struct Engine {
    uint64_t (*start)(uint64_t stream, uint64_t target);
    void (*stop)(bool storageFault);
    void (*background)();
    uint32_t (*checksum)(const uint8_t *, size_t, uint32_t);
    uint64_t (*ticks)();
    uint64_t (*boot)();
    bool (*hostConnected)();
    uint32_t (*stackMargin)();
    bool (*readStick)(int16_t &x, int16_t &y) = nullptr;
    bool (*preview)(bool enabled) = nullptr;
};
void setup(const Engine &engine, uint8_t *scratch, size_t scratchBytes);
void service(bool host, bool usbRun, bool manual, uint64_t usbSamples, uint32_t usbSeconds, bool storageSlack = true);
bool command(const char *input, char *output, size_t size);
bool endPreview(bool interrupted = false);
bool ownsADC();
bool busy();
bool saveBlock(const uint16_t *words, uint16_t count, uint64_t tick);
void finished(uint32_t reason, uint64_t boundary, uint64_t tick, uint32_t peak);
}
