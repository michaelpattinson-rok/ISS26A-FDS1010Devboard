#include "UnoCardSPI.h"
#include <SPI.h>
extern "C" {
#include "diskio.h"
}

namespace {
constexpr unsigned sectorBytes = 512;
DSTATUS status = STA_NOINIT;
LBA_t sectors;
uint64_t expectedCard, initializedCard;
void (*serviceHook)() = nullptr;
bool transaction = false;

uint8_t transfer(uint8_t value = 0xff) { return SPI.transfer(value); }

bool ready(unsigned limitMS) {
    const uint32_t start = millis();
    do {
        if (transfer() == 0xff) return true;
    } while (uint32_t(millis() - start) < limitMS);
    return false;
}

void select(bool active) {
    digitalWrite(uno_card::chipSelect, active ? LOW : HIGH);
    if (!active) transfer();
}

uint8_t command(uint8_t op, uint32_t arg) {
    select(false);
    select(true);
    if (!ready(250)) return 0xff;
    transfer(0x40u | op);
    for (int shift = 24; shift >= 0; shift -= 8) transfer(uint8_t(arg >> shift));
    transfer(op == 0 ? 0x95 : op == 8 ? 0x87 : 0x01);
    for (unsigned n = 0; n < 10; ++n) {
        const uint8_t response = transfer();
        if (!(response & 0x80)) return response;
    }
    return 0xff;
}

bool readData(uint8_t *out, unsigned count) {
    const uint32_t start = millis();
    uint8_t token;
    do { token = transfer(); } while (token == 0xff && uint32_t(millis() - start) < 100);
    if (token != 0xfe) return false;
    for (unsigned i = 0; i < count; ++i) out[i] = transfer();
    transfer(); transfer();
    return true;
}

uint64_t readIdentity() {
    uint8_t cid[16];
    if (command(10, 0) != 0 || !readData(cid, sizeof cid)) return 0;
    uint64_t hash = 14695981039346656037ull;
    for (uint8_t value : cid) hash = (hash ^ value) * 1099511628211ull;
    return hash;
}

bool writeData(uint8_t token, const uint8_t *data) {
    if (!ready(250)) return false;
    transfer(token);
    for (unsigned i = 0; i < sectorBytes; ++i) transfer(data[i]);
    transfer(); transfer();
    for (unsigned n = 0; n < 8; ++n) {
        const uint8_t response = transfer();
        if (response != 0xff) return (response & 0x1f) == 5 && ready(250);
    }
    return false;
}

void beginSPI(unsigned hz = 8000000) {
    SPI.beginTransaction(SPISettings(hz, MSBFIRST, SPI_MODE0));
    transaction = true;
}
void endSPI() {
    if (!transaction) return;
    select(false);
    SPI.endTransaction();
    transaction = false;
}
bool inRange(LBA_t first, UINT count) { return count && first < sectors && count <= sectors - first; }

bool initialize() {
    for (unsigned n = 0; n < 10; ++n) transfer();
    if (command(0, 0) != 1) {
        delay(10);
        if (command(0, 0) != 1) return false;
    }
    if (command(8, 0x1aa) != 1) return false;
    uint32_t check = 0;
    for (unsigned n = 0; n < 4; ++n) check = (check << 8) | transfer();
    if ((check & 0xfff) != 0x1aa) return false;
    const uint32_t start = millis();
    for (;;) {
        if (command(55, 0) > 1) return false;
        if (command(41, 0x40000000) == 0) break;
        if (uint32_t(millis() - start) >= 1500) return false;
        if (serviceHook) serviceHook();
        delay(5);
    }
    if (command(58, 0) != 0) return false;
    const uint8_t ocr = transfer();
    transfer(); transfer(); transfer();
    if ((ocr & 0xc0) != 0xc0) return false;
    uint8_t csd[16];
    if (command(9, 0) != 0 || !readData(csd, sizeof csd) || (csd[0] >> 6) != 1) return false;
    const uint32_t size = (uint32_t(csd[7] & 0x3f) << 16) | (uint32_t(csd[8]) << 8) | csd[9];
    const uint64_t count = (uint64_t(size) + 1) * 1024;
    if (count > UINT32_MAX) return false;
    sectors = LBA_t(count);
    return true;
}
}

void uno_card::setupSPI() {
    pinMode(chipSelect, OUTPUT);
    digitalWrite(chipSelect, HIGH);
    SPI.begin();
}
void uno_card::guardMedia(uint64_t identity) { expectedCard = identity; }
void uno_card::setService(void (*service)()) { serviceHook = service; }

bool uno_card::inspect(uint64_t &identity, uint64_t &bytes) {
    if (status) {
        if (disk_initialize(0)) return false;
    } else {
        beginSPI();
        const uint64_t observed = readIdentity();
        endSPI();
        if (!observed || (expectedCard && observed != expectedCard)) {
            status = STA_NOINIT;
            return false;
        }
        // A replacement can already be initialized. Refresh its capacity
        // before exposing it to FatFs and retain the identity from the same probe.
        if (observed != initializedCard && disk_initialize(0)) return false;
    }
    identity = initializedCard;
    bytes = uint64_t(sectors) * sectorBytes;
    return true;
}

extern "C" {
DSTATUS disk_initialize(BYTE drive) {
    if (drive) return STA_NOINIT;
    sectors = 0;
    beginSPI(400000);
    initializedCard = initialize() ? readIdentity() : 0;
    endSPI();
    status = initializedCard && (!expectedCard || initializedCard == expectedCard) ? 0 : STA_NOINIT;
    return status;
}
DSTATUS disk_status(BYTE drive) { return drive ? STA_NOINIT : status; }

DRESULT disk_read(BYTE drive, BYTE *data, LBA_t first, UINT count) {
    if (drive) return RES_PARERR;
    if (status) return RES_NOTRDY;
    if (!inRange(first, count)) return RES_PARERR;
    beginSPI();
    bool ok = !expectedCard || readIdentity() == expectedCard;
    for (UINT i = 0; ok && i < count; ++i) {
        ok = command(17, first + i) == 0 && readData(data + i * sectorBytes, sectorBytes);
        if (serviceHook) serviceHook();
    }
    endSPI();
    if (!ok) status = STA_NOINIT;
    return ok ? RES_OK : RES_ERROR;
}

DRESULT disk_write(BYTE drive, const BYTE *data, LBA_t first, UINT count) {
    if (drive) return RES_PARERR;
    if (status) return RES_NOTRDY;
    if (!inRange(first, count)) return RES_PARERR;
    beginSPI();
    const bool multiple = count > 1;
    const bool started = (!expectedCard || readIdentity() == expectedCard) && command(multiple ? 25 : 24, first) == 0;
    bool ok = started;
    for (UINT i = 0; ok && i < count; ++i) {
        ok = writeData(multiple ? 0xfc : 0xfe, data + i * sectorBytes);
        if (serviceHook) serviceHook();
    }
    if (started && multiple) {
        if (ready(250)) {
            transfer(0xfd);
            ok = ready(250) && ok;
        } else ok = false;
    }
    endSPI();
    if (!ok) status = STA_NOINIT;
    return ok ? RES_OK : RES_ERROR;
}

DRESULT disk_ioctl(BYTE drive, BYTE command, void *data) {
    if (drive) return RES_PARERR;
    if (status) return RES_NOTRDY;
    switch (command) {
    case CTRL_SYNC: {
        beginSPI();
        select(true);
        const bool ok = (!expectedCard || readIdentity() == expectedCard) && ready(250);
        endSPI();
        if (!ok) status = STA_NOINIT;
        return ok ? RES_OK : RES_ERROR;
    }
    case GET_SECTOR_COUNT: *static_cast<LBA_t *>(data) = sectors; return RES_OK;
    case GET_SECTOR_SIZE: *static_cast<WORD *>(data) = sectorBytes; return RES_OK;
    case GET_BLOCK_SIZE: *static_cast<DWORD *>(data) = 1; return RES_OK;
    default: return RES_PARERR;
    }
}
DWORD get_fattime() { return (44ul << 25) | (1ul << 21) | (1ul << 16); }
}
