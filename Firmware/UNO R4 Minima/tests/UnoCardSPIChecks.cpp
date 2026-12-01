#include "UnoCardSPI.h"
#include <SPI.h>
#include <array>
#include <cassert>
#include <deque>
extern "C" {
#include "diskio.h"
}

namespace {
struct Card {
    uint8_t cid;
    uint8_t size;
};
constexpr Card first{3, 7}, second{65, 15};
const Card *card = &first;
std::array<uint8_t, 6> packet{};
std::deque<uint8_t> reply;
bool selected, idle;
unsigned incoming, mediaWrites;
uint32_t timeMS;

template <size_t N>
void queueData(const std::array<uint8_t, N> &payload) {
    reply.push_back(0);
    reply.push_back(0xfe);
    for (uint8_t byte : payload) reply.push_back(byte);
    reply.push_back(0xff);
    reply.push_back(0xff);
}

void respond() {
    switch (packet[0] & 0x3f) {
    case 0: idle = true; reply = {1}; break;
    case 8: reply = {1, 0, 0, 1, 0xaa}; break;
    case 9: {
        std::array<uint8_t, 16> csd{};
        csd[0] = 0x40;
        csd[9] = card->size;
        queueData(csd);
        break;
    }
    case 10: {
        std::array<uint8_t, 16> cid{};
        cid[0] = card->cid;
        queueData(cid);
        break;
    }
    case 17: {
        std::array<uint8_t, 512> sector{};
        sector.fill(card->cid);
        queueData(sector);
        break;
    }
    case 24:
    case 25:
        ++mediaWrites;
        reply = {0};
        break;
    case 41: idle = false; reply = {0}; break;
    case 55: reply = {uint8_t(idle)}; break;
    case 58: reply = {0, 0xc0, 0, 0, 0}; break;
    default: assert(false);
    }
}
}

TestSPI SPI;
uint32_t millis() { return ++timeMS; }
void delay(unsigned elapsed) { timeMS += elapsed; }
void pinMode(uint8_t pin, int mode) { assert(pin == uno_card::chipSelect && mode == OUTPUT); }
void digitalWrite(uint8_t pin, int value) {
    assert(pin == uno_card::chipSelect);
    selected = value == LOW;
    if (!selected) { incoming = 0; reply.clear(); }
}
uint8_t TestSPI::transfer(uint8_t byte) {
    if (!selected || !card) return 0xff;
    if (!reply.empty()) {
        const uint8_t result = reply.front();
        reply.pop_front();
        return result;
    }
    if (incoming || (byte & 0xc0) == 0x40) {
        packet[incoming++] = byte;
        if (incoming == packet.size()) { incoming = 0; respond(); }
    }
    return 0xff;
}

int main() {
    uno_card::setupSPI();
    uint64_t identity = 0, capacity = 0;
    assert(uno_card::inspect(identity, capacity));
    assert(identity && capacity == 8u * 1024 * 512);
    const uint64_t firstID = identity;
    uno_card::guardMedia(firstID);
    uint8_t sector[512]{};
    assert(disk_read(0, sector, 0, 1) == RES_OK && sector[511] == first.cid);

    card = &second;
    assert(disk_write(0, sector, 0, 1) != RES_OK && mediaWrites == 0);
    assert(disk_ioctl(0, CTRL_SYNC, nullptr) != RES_OK);
    assert(!uno_card::inspect(identity, capacity));
    uno_card::guardMedia(0);
    assert(uno_card::inspect(identity, capacity));
    assert(identity != firstID && capacity == 16u * 1024 * 512);

    card = &first;
    assert(uno_card::inspect(identity, capacity));
    assert(identity == firstID && capacity == 8u * 1024 * 512);
    uno_card::guardMedia(firstID);
    card = nullptr;
    assert(disk_read(0, sector, 0, 1) != RES_OK);
    assert(disk_status(0) == STA_NOINIT);
    card = &first;
    assert(uno_card::inspect(identity, capacity));
    assert(disk_ioctl(0, CTRL_SYNC, nullptr) == RES_OK);
    puts("PASS: production SPI driver rejects a swapped card before writing, checks removal and reloads capacity.");
}
