#include "UnoOLED.h"
#include <IRQManager.h>

namespace {
uno_oled::Lines screen{};
uno_oled::Paint painter;
uint8_t page[128], column[16];
uint32_t pageHash, displayedHash[16];
uint16_t displayedPages;
uint8_t logicalPage = 16, columnBit = 0, address = 0;
uint32_t nextProbe;
bool addressing = true, redraw, initialized;

// A4/P101 and A5/P100 are on IIC1. Use the core's FSP driver without
// Wire.begin(), which enables pullups to the Uno's 5 V rail.
constexpr uint8_t iicChannel = 1;
constexpr uint32_t pinModeIIC =
    IOPORT_CFG_PERIPHERAL_PIN | IOPORT_PERIPHERAL_IIC | IOPORT_CFG_DRIVE_MID;
const iic_master_extended_cfg_t iicTiming{
    IIC_MASTER_TIMEOUT_MODE_SHORT, IIC_MASTER_TIMEOUT_SCL_LOW_DISABLED,
    {2, 26, 27} // Arduino standard mode timing, with the Minima's 24 MHz PCLKB.
};
iic_master_instance_ctrl_t iic{};
i2c_master_cfg_t iicConfig{};
enum class Transfer : uint8_t { pending, sent, failed };
volatile Transfer transfer = Transfer::pending;
bool busReady;
enum class Operation : uint8_t { idle, probe, position, pixels };
Operation pending = Operation::idle;
uint32_t transferStarted;
void transferFinished(i2c_master_callback_args_t *args) {
    transfer = args->event == I2C_MASTER_EVENT_TX_COMPLETE ? Transfer::sent : Transfer::failed;
}

bool openBus() {
    if (R_IIC_MASTER_Open(&iic, &iicConfig) != FSP_SUCCESS) return false;
    // Select the 2.2 V SMBus high threshold before the first transaction.
    iic.p_reg->ICMR3 |= R_IIC0_ICMR3_SMBS_Msk;
    return true;
}

void failed(Operation operation) {
    initialized = false;
    address = operation == Operation::probe && address == 0x3c ? 0x3d : 0;
}
void send(Operation operation, uint8_t control, const uint8_t *data, unsigned count) {
    // Keep the transmit buffer live while the I2C IRQs send the packet.
    static uint8_t packet[27];
    if (count >= sizeof packet ||
        R_IIC_MASTER_SlaveAddressSet(&iic, address, I2C_MASTER_ADDR_MODE_7BIT) != FSP_SUCCESS) {
        failed(operation);
        return;
    }
    packet[0] = control;
    memcpy(packet + 1, data, count);
    transfer = Transfer::pending;
    if (R_IIC_MASTER_Write(&iic, packet, count + 1, false) != FSP_SUCCESS) {
        failed(operation);
        return;
    }
    pending = operation;
    transferStarted = micros();
}

bool finishTransfer() {
    if (pending == Operation::idle) return true;
    const Transfer result = transfer;
    if (result == Transfer::pending && uint32_t(micros() - transferStarted) < 3600) return false;
    const Operation completed = pending;
    pending = Operation::idle;
    if (result != Transfer::sent) {
        if (result == Transfer::pending) {
            R_IIC_MASTER_Close(&iic);
            busReady = openBus();
        }
        failed(completed);
        return false;
    }
    switch (completed) {
    case Operation::probe:
        initialized = true;
        displayedPages = 0;
        redraw = true;
        break;
    case Operation::position:
        addressing = false;
        break;
    case Operation::pixels:
        addressing = true;
        if (++columnBit == 8) {
            displayedPages |= 1u << logicalPage;
            displayedHash[logicalPage++] = pageHash;
            columnBit = 0;
        }
        break;
    case Operation::idle: break;
    }
    return true;
}
}

void uno_oled::setup() {
    iicConfig.channel = iicChannel;
    iicConfig.rate = I2C_MASTER_RATE_STANDARD;
    iicConfig.addr_mode = I2C_MASTER_ADDR_MODE_7BIT;
    iicConfig.p_callback = transferFinished;
    iicConfig.p_extend = &iicTiming;
    iicConfig.txi_irq = iicConfig.rxi_irq = iicConfig.tei_irq = iicConfig.eri_irq = FSP_INVALID_VECTOR;
    I2CIrqReq_t request{&iicConfig, nullptr};
    if (!IRQManager::getInstance().addPeripheral(IRQ_I2C_MASTER, &request) || !openBus()) return;
    busReady = R_IOPORT_PinCfg(&g_ioport_ctrl, BSP_IO_PORT_01_PIN_01, pinModeIIC) == FSP_SUCCESS &&
               R_IOPORT_PinCfg(&g_ioport_ctrl, BSP_IO_PORT_01_PIN_00, pinModeIIC) == FSP_SUCCESS;
    if (!busReady) R_IIC_MASTER_Close(&iic);
}

void uno_oled::draw(const Lines &lines, Paint paint) {
    if (!paint && !painter && memcmp(screen, lines, sizeof screen) == 0) return;
    painter = paint;
    memcpy(screen, lines, sizeof screen);
    redraw = true;
}

void uno_oled::service() {
    if (!busReady || !finishTransfer()) return;
    if (!initialized) {
        if (!address) {
            const uint32_t now = millis();
            if (int32_t(now - nextProbe) < 0) return;
            nextProbe = now + 2500;
            address = 0x3c;
        }
        // Keep the scan directions and select vertical writes for the rotated columns.
        const uint8_t commands[] = {0xae, 0xd5, 0x50, 0xa8, 0x7f, 0xd3, 0, 0xdc, 0, 0x21, 0xad, 0x8b,
                                    0xa0, 0xc0, 0xda, 0x12, 0x81, 0x60, 0xd9, 0x22, 0xdb,
                                    0x35, 0xa4, 0xa6, 0xaf};
        send(Operation::probe, 0, commands, sizeof commands);
        return;
    }
    if (redraw) {
        redraw = false;
        logicalPage = columnBit = 0;
        addressing = true;
    }
    if (logicalPage >= 16) return;
    if (addressing) {
        if (columnBit == 0) {
            rasterize(screen, painter, logicalPage, page);
            pageHash = 2166136261u;
            for (uint8_t value : page) pageHash = (pageHash ^ value) * 16777619u;
            const uint16_t mask = 1u << logicalPage;
            if ((displayedPages & mask) && displayedHash[logicalPage] == pageHash) { ++logicalPage; return; }
            displayedPages &= ~mask;
        }
        const uint8_t x = rotateColumnClockwise(page, logicalPage, columnBit, column);
        const uint8_t commands[] = {0xb0, uint8_t(x & 0x0f), uint8_t(0x10 | x >> 4)};
        send(Operation::position, 0, commands, sizeof commands);
    } else {
        send(Operation::pixels, 0x40, column, sizeof column);
    }
}
