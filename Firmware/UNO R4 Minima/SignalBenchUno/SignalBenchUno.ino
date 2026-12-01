#include <Arduino.h>
#include <FspTimer.h>
#include <IRQManager.h>
#include <r_adc.h>
#include <r_dtc.h>
#include <r_elc.h>
#include "tusb.h"
#include "UnoAverage.h"
#include "UnoSignalHealth.h"
#include "UnoPulseCandidates.h"
#include "UnoHeadless.h"
#include "UnoPanel.h"
#include <inttypes.h>

extern "C" uint32_t __StackLimit;

namespace {
constexpr uint32_t stackMark = 0x83A41FDE;
uint32_t *markedStackEnd;
void markStack() {
    const uint32_t interrupts = __get_PRIMASK();
    __disable_irq();
    markedStackEnd = reinterpret_cast<uint32_t *>(__get_MSP() - 128);
    for (auto *word = &__StackLimit; word < markedStackEnd; ++word) *word = stackMark;
    __set_PRIMASK(interrupts);
}
uint32_t stackMargin() {
    auto *word = &__StackLimit;
    while (word < markedStackEnd && *word == stackMark) ++word;
    return uint32_t(word - &__StackLimit) * sizeof(uint32_t);
}
constexpr uint32_t clockHz = uno_sampling::clockHz;
constexpr uint16_t blockSamples = 1024;
constexpr uint8_t queueSlots = 6;
constexpr uint8_t headerBytes = 64;
constexpr uint8_t healthFrame = 5;
constexpr uint8_t pulseFrame = 6;
constexpr uint32_t leaseMillis = 3000;
constexpr uint64_t maxRunSamples = 3605000000ULL;
constexpr uint8_t analogChannels[] = {9, 0};
constexpr uint16_t analogPins[] = {A0, A1};

struct Block {
    uint16_t words[blockSamples];
    uint64_t endUS;
};
Block blocks[queueSlots];
uint8_t tx[headerBytes + 2 * blockSamples];
char textTX[384];
size_t textBytes, textOffset;
uint64_t sdTarget;
bool sdWriteFailed, hostClaimed, previewActive;
constexpr uint32_t usbEndBlock = uint32_t((maxRunSamples - 1) / blockSamples);
uint32_t captureEndBlock = usbEndBlock;
uint32_t shortBlockIndex;
uint16_t shortBlockSamples;
size_t txSize, txOffset;
uint32_t crcTable[256];

FspTimer timer;
adc_instance_ctrl_t adc{};
adc_cfg_t adcConfig{};
adc_extended_cfg_t adcExtra{};
adc_channel_cfg_t adcChannel{};
dtc_instance_ctrl_t dtc{};
dtc_extended_cfg_t dtcExtra{};
transfer_info_t transfer{};
GenericIrqCfg_t interrupt{}, stickInterrupt{};
bool stickGroup, acquisitionQuiescent, idleStickConfigured;
volatile bool stickReady;
volatile uint16_t stickVRX, stickVRY;
elc_instance_ctrl_t elc{};
elc_cfg_t elcConfig{};
R_GPT0_Type *sampleTimer;

volatile uint32_t produced, consumed, peak;
volatile bool armed, ended, stopRequested;
volatile uint32_t stopReason;
volatile uint64_t startUS;
uint32_t leaseAt;
uint32_t usbStartedAt, nextUSBDisplay;
uint64_t stream, boot, sentCount, stampHigh;
uint64_t txWaitAt, totalWaitUS, maximumWaitUS;
uint32_t maximumPackUS;
uint32_t previousStamp, sequence, period, directions, levels;
unsigned average = 1;
bool initialized, active, manual, outputLease, gpioPending, endQueued, packed;
char command[128];
uint8_t control[24];
size_t cmdLen, cmdControl;
bool commandOverflow;
uint32_t healthStride;
bool healthPending;
uint64_t healthIndex, healthTime;
uno_health::Summary healthSummary;
uno_pulse::Detector pulses;
bool pulseEnabled, pulsePending;
uint64_t pulseTime;
uint32_t pulseIndex, pulseCPUUS, pulsePeakUS;
uint32_t pulseSequence;

uint32_t crc(const uint8_t *data, size_t bytes, uint32_t state = 0xffffffffu) {
    while (bytes--) state = crcTable[(state ^ *data++) & 255u] ^ (state >> 8);
    return state;
}
void put(uint8_t *to, uint64_t value, uint8_t count) {
    while (count--) { *to++ = value; value >>= 8; }
}
uint64_t get(const uint8_t *from, uint8_t count) {
    uint64_t value = 0;
    while (count) value = (value << 8) | from[--count];
    return value;
}
uint64_t timeUS() {
    const uint32_t state = __get_PRIMASK();
    __disable_irq();
    uint32_t ticks = DWT->CYCCNT;
    if (ticks < previousStamp) stampHigh += (1ULL << 32);
    previousStamp = ticks;
    uint64_t time = stampHigh | ticks;
    __set_PRIMASK(state);
    return time / (clockHz / 1000000u) + 1;
}
uint64_t bootID() {
    if (!boot) {
        const auto *id = R_BSP_UniqueIdGet();
        boot = (uint64_t(id->unique_id_words[0] ^ id->unique_id_words[2]) << 32) |
               (id->unique_id_words[1] ^ id->unique_id_words[3] ^ uint32_t(timeUS()));
        if (!boot) boot = 1;
    }
    return boot;
}
void releasePins() {
    for (uint8_t pin = 2; pin <= 12; ++pin)
        if (directions & (1u << pin)) pinMode(pin, INPUT);
    directions = levels = 0;
    outputLease = false;
}
void frame(uint8_t kind, uint64_t index, uint64_t time, uint32_t count, uint32_t auxiliary, uint32_t flags, size_t bytes) {
    memcpy(tx, "SBS1", 4);
    tx[4] = 1;
    tx[5] = kind;
    put(tx + 6, headerBytes, 2);
    put(tx + 8, bytes, 4);
    put(tx + 12, kind == pulseFrame ? pulseSequence : (kind == healthFrame ? sequence - 1 : sequence++), 4);
    put(tx + 16, stream, 8);
    put(tx + 24, boot, 8);
    put(tx + 32, index, 8);
    put(tx + 40, time, 8);
    put(tx + 48, count, 4);
    put(tx + 52, auxiliary, 4);
    put(tx + 56, flags, 4);
    put(tx + 60, crc(tx + headerBytes, bytes, crc(tx, 60)) ^ 0xffffffffu, 4);
    txSize = headerBytes + bytes;
    txOffset = 0;
}
void haltADC(uint32_t reason) {
    sampleTimer->GTCR_b.CST = 0;
    armed = false;
    stopReason = reason;
    ended = true;
}
void captureComplete() {
    R_BSP_IrqStatusClear(interrupt.irq);
    if (!armed) return;
    if (transfer.length != 0) {
        haltADC(2);
        return;
    }
    const uint32_t count = produced + 1;
    const uint32_t depth = count - consumed;

    // Stop if the timer or ADC reached another conversion before rearming.
    if (!stopRequested && depth < queueSlots && count < captureEndBlock) {
        // This vector has reached transfer end. Rearm its descriptor without
        // the general driver reset, which is too slow between ADC triggers.
        auto *next = blocks[count % queueSlots].words;
        const uint16_t length = count == shortBlockIndex ? shortBlockSamples : blockSamples;
        R_ICU->IELSR_b[interrupt.irq].DTCE = 0;
        R_DTC->DTCCR = 0x08;
        transfer.p_dest = next;
        transfer.length = length;
        __DMB();
        R_DTC->DTCCR = 0x18;
        if (R_ICU->IELSR_b[interrupt.irq].IR) haltADC(2);
        else R_ICU->IELSR_b[interrupt.irq].DTCE = 1;
    } else {
        haltADC(stopRequested || (sdTarget && count >= captureEndBlock) ? 0 : 1);
    }
    blocks[produced % queueSlots].endUS = timeUS();
    if (depth > peak) peak = depth;
    __DMB();
    produced = count;
}
void stickComplete() {
    R_BSP_IrqStatusClear(stickInterrupt.irq);
    stickVRX = R_ADC0->ADDR[1] & 0x3fff;
    stickVRY = R_ADC0->ADDR[2] & 0x3fff;
    stickReady = true;
}
bool waitForADCIdle() {
    constexpr uint16_t ourTransfer = 0x8000u | ELC_EVENT_ADC0_SCAN_END;
    const uint32_t began = DWT->CYCCNT;
    while (R_ADC0->ADCSR_b.ADST || R_DTC->DTCSTS == ourTransfer) {
        if (uint32_t(DWT->CYCCNT - began) >= clockHz / 10000) return false;
    }
    return true;
}
bool stopAcquisition() {
    sampleTimer->GTCR_b.CST = 0;
    armed = false;
    R_BSP_IrqDisable(interrupt.irq);
    R_ICU->IELSR[interrupt.irq] = 0; // Also disables the DTC activation route.
    if (stickInterrupt.irq != FSP_INVALID_VECTOR) {
        R_BSP_IrqDisable(stickInterrupt.irq);
        R_ICU->IELSR[stickInterrupt.irq] = 0;
    }

    // RA4M1 ADC14 requires removing group priority and triggers before
    // clearing ADST. A Group B joystick scan may still be in progress.
    R_ADC0->ADGSPCR = 0;
    R_ADC0->ADSTRGR = 0x3f3f;
    R_ADC0->ADCSR_b.GBADIE = 0;
    R_ADC0->ADCSR_b.TRGE = 0;
    R_ADC0->ADCSR_b.ADST = 0;
    acquisitionQuiescent = waitForADCIdle();
    R_BSP_IrqClearPending(interrupt.irq);
    if (stickInterrupt.irq != FSP_INVALID_VECTOR) R_BSP_IrqClearPending(stickInterrupt.irq);
    stickReady = false;
    idleStickConfigured = false;
    if (!acquisitionQuiescent) return false;

    // Restore single scan for the main menu only after conversion has stopped.
    R_ADC0->ADCSR = 0;
    R_ADC0->ADANSB[0] = 0;
    return true;
}
bool initAcquisition() {
    uint8_t type = GPT_TIMER;
    int8_t channel = FspTimer::get_available_timer(type);
    if (type != GPT_TIMER || channel < 0 || channel > 7) return false;
    R_GPT0_Type *const timers[] = {R_GPT0, R_GPT1, R_GPT2, R_GPT3, R_GPT4, R_GPT5, R_GPT6, R_GPT7};
    sampleTimer = timers[channel];
    const elc_event_t events[] = {ELC_EVENT_GPT0_COUNTER_OVERFLOW, ELC_EVENT_GPT1_COUNTER_OVERFLOW,
                                 ELC_EVENT_GPT2_COUNTER_OVERFLOW, ELC_EVENT_GPT3_COUNTER_OVERFLOW,
                                 ELC_EVENT_GPT4_COUNTER_OVERFLOW, ELC_EVENT_GPT5_COUNTER_OVERFLOW,
                                 ELC_EVENT_GPT6_COUNTER_OVERFLOW, ELC_EVENT_GPT7_COUNTER_OVERFLOW};
    if (!timer.begin(TIMER_MODE_PERIODIC, GPT_TIMER, channel, 480u, 0u, TIMER_SOURCE_DIV_1) ||
        !timer.open()) return false;
    if (R_ELC_Open(&elc, &elcConfig) != FSP_SUCCESS ||
        R_ELC_LinkSet(&elc, ELC_PERIPHERAL_ADC0, events[channel]) != FSP_SUCCESS ||
        R_ELC_Enable(&elc) != FSP_SUCCESS) return false;

    interrupt.irq = FSP_INVALID_VECTOR;
    interrupt.ipl = 1;
    interrupt.event = ELC_EVENT_ADC0_SCAN_END;
    if (!IRQManager::getInstance().addGenericInterrupt(interrupt, captureComplete)) return false;
    stickInterrupt.irq = FSP_INVALID_VECTOR;
    stickInterrupt.ipl = 12;
    stickInterrupt.event = ELC_EVENT_ADC0_SCAN_END_B;
    stickGroup = IRQManager::getInstance().addGenericInterrupt(stickInterrupt, stickComplete) &&
        R_ELC_LinkSet(&elc, ELC_PERIPHERAL_ADC0_B, ELC_EVENT_ELC_SOFTWARE_EVENT_0) == FSP_SUCCESS;
    dtcExtra.activation_source = interrupt.irq;
    transfer.transfer_settings_word_b.dest_addr_mode = TRANSFER_ADDR_MODE_INCREMENTED;
    transfer.transfer_settings_word_b.src_addr_mode = TRANSFER_ADDR_MODE_FIXED;
    transfer.transfer_settings_word_b.irq = TRANSFER_IRQ_END;
    transfer.transfer_settings_word_b.size = TRANSFER_SIZE_2_BYTE;
    transfer.transfer_settings_word_b.mode = TRANSFER_MODE_NORMAL;
    transfer.p_src = const_cast<const uint16_t *>(&R_ADC0->ADDR[9]);
    transfer.p_dest = blocks[0].words;
    transfer.length = blockSamples;
    const transfer_cfg_t transferConfig{&transfer, &dtcExtra};
    if (R_DTC_Open(&dtc, &transferConfig) != FSP_SUCCESS) return false;

    adcExtra.adc_vref_control = ADC_VREF_CONTROL_AVCC0_AVSS0;
    adcExtra.window_a_irq = adcExtra.window_b_irq = FSP_INVALID_VECTOR;
    adcExtra.window_a_ipl = adcExtra.window_b_ipl = BSP_IRQ_DISABLED;
    adcConfig.unit = 0;
    adcConfig.mode = ADC_MODE_SINGLE_SCAN;
    adcConfig.resolution = ADC_RESOLUTION_14_BIT;
    adcConfig.alignment = ADC_ALIGNMENT_RIGHT;
    adcConfig.trigger = ADC_TRIGGER_SYNC_ELC;
    adcConfig.scan_end_irq = adcConfig.scan_end_b_irq = FSP_INVALID_VECTOR;
    adcConfig.scan_end_ipl = adcConfig.scan_end_b_ipl = BSP_IRQ_DISABLED;
    adcConfig.p_extend = &adcExtra;
    return R_ADC_Open(&adc, &adcConfig) == FSP_SUCCESS && stopAcquisition();
}
void configureCaptureADC(bool withStick) {
    // ADSTRGR source 0x09 is ELC_AD00; 0x0a is ELC_AD01 (RA4M1 ADC14).
    constexpr uint16_t detectorTrigger = 0x09u << R_ADC0_ADSTRGR_TRSA_Pos;
    R_ADC0->ADCSR_b.TRGE = 0;
    constexpr uint16_t modeBits = R_ADC0_ADCSR_ADCS_Msk | R_ADC0_ADCSR_GBADIE_Msk;
    const uint16_t groupMode = (uint16_t(ADC_MODE_GROUP_SCAN) << R_ADC0_ADCSR_ADCS_Pos) | R_ADC0_ADCSR_GBADIE_Msk;
    adc.scan_start_adcsr = (adc.scan_start_adcsr & ~modeBits) | (withStick ? groupMode : 0);
    R_ADC0->ADCSR = adc.scan_start_adcsr & ~R_ADC0_ADCSR_TRGE_Msk;
    R_ADC0->ADANSB[0] = withStick ? (1u << 1) | (1u << 2) : 0;
    R_ADC0->ADSSTR[1] = R_ADC0->ADSSTR[2] = 64;
    R_ADC0->ADSTRGR = detectorTrigger | (withStick ? 0x0au : 0x3fu);
    R_ADC0->ADGSPCR = withStick ? R_ADC0_ADGSPCR_PGS_Msk | R_ADC0_ADGSPCR_GBRSCN_Msk : 0;
}
bool start(uint8_t channel, bool withStick) {
    if (!acquisitionQuiescent && !stopAcquisition()) return false;
    idleStickConfigured = false;
    const uint8_t input = analogChannels[channel];
    if (R_IOPORT_PinCfg(&g_ioport_ctrl, digitalPinToBspPin(analogPins[channel]), IOPORT_CFG_ANALOG_ENABLE) != FSP_SUCCESS)
        return false;
    adcChannel.scan_mask = 1u << input;
    if (R_ADC_ScanCfg(&adc, &adcChannel) != FSP_SUCCESS) return false;
    const bool grouped = withStick && stickGroup;
    configureCaptureADC(grouped);
    R_ADC0->ADSSTR[input] = 64;
    acquisitionQuiescent = false;
    R_ICU->IELSR[interrupt.irq] = interrupt.event;
    R_BSP_IrqClearPending(interrupt.irq);
    if (grouped) {
        R_ICU->IELSR[stickInterrupt.irq] = stickInterrupt.event;
        R_BSP_IrqClearPending(stickInterrupt.irq);
    }
    if (R_DTC_Reset(&dtc, const_cast<const uint16_t *>(&R_ADC0->ADDR[input]), blocks[0].words, blockSamples) != FSP_SUCCESS ||
        !timer.set_period(period) || !timer.reset() || R_ADC_ScanStart(&adc) != FSP_SUCCESS) {
        stopAcquisition();
        return false;
    }
    startUS = timeUS();
    armed = true;
    NVIC_EnableIRQ(interrupt.irq);
    if (grouped) NVIC_EnableIRQ(stickInterrupt.irq);
    if (timer.start()) return true;
    stopAcquisition();
    return false;
}
bool setPreview(bool enabled) {
    if (enabled == previewActive) return true;
    if (!enabled) {
        const bool stopped = stopAcquisition();
        previewActive = false;
        consumed = produced;
        return stopped;
    }
    if (!initialized || armed || active || sdTarget) return false;
    period = clockHz / uno_panel::previewRate;
    captureEndBlock = usbEndBlock;
    shortBlockIndex = 0;
    produced = consumed = peak = stopReason = 0;
    stopRequested = ended = false;
    previewActive = start(0, true);
    return previewActive;
}
void drainPreview() {
    if (!previewActive) return;
    if (ended) {
        uno_headless::endPreview(true);
        return;
    }
    if (consumed == produced) return;
    __DMB();
    const auto &block = blocks[consumed % queueSlots];
    uno_panel::samples(block.words, blockSamples);
    __DMB();
    ++consumed;
}
bool readStick(int16_t &x, int16_t &y) {
    if (!initialized || active) return false;
    if (armed) {
        if (!stickGroup || (!sdTarget && !previewActive)) return false;
        const uint32_t interrupts = __get_PRIMASK();
        __disable_irq();
        const bool ready = stickReady;
        if (ready) { x = stickVRX; y = stickVRY; }
        stickReady = false;
        __set_PRIMASK(interrupts);
        // Group A can preempt and restart this lower priority conversion.
        (void)R_ELC_SoftwareEventGenerate(&elc, ELC_SOFTWARE_EVENT_0);
        return ready;
    }
    if (sdTarget || previewActive) return false;
    if (!acquisitionQuiescent && !stopAcquisition()) return false;
    // While idle only the joystick uses the ADC and its IRQ routes are off.
    if (!idleStickConfigured) {
        adcChannel.scan_mask = (1u << 1) | (1u << 2);
        if (R_ADC_ScanCfg(&adc, &adcChannel) != FSP_SUCCESS) return false;
        R_ADC0->ADSSTR[1] = R_ADC0->ADSSTR[2] = 64;
        idleStickConfigured = true;
    }
    R_ADC0->ADCSR_b.ADST = 1;
    if (!waitForADCIdle()) {
        stopAcquisition();
        return false;
    }
    x = R_ADC0->ADDR[1] & 0x3fff;
    y = R_ADC0->ADDR[2] & 0x3fff;
    return true;
}
void queueText(const char *text) {
    const size_t length = strlen(text);
    if (!textBytes && length < sizeof(textTX)) {
        memcpy(textTX, text, length);
        textBytes = length;
        textOffset = 0;
    }
}
void parseStart() {
    uint64_t token = 0;
    char tokenHex[17]{};
    unsigned channel = 0, hz = 0;
    char mode[9]{}, packing[8]{};
    int length = 0;
    const int fields = sscanf(command, "SB1 STREAM %16[0123456789abcdefABCDEF] %1u %8s %6u %7s%n", tokenHex, &channel, mode, &hz, packing, &length);
    for (const char ch : tokenHex) {
        if (!ch) break;
        const char hex = ch | 0x20;
        token = (token << 4) | unsigned(hex <= '9' ? hex - '0' : hex - 'a' + 10);
    }
    const bool averaged = !strcmp(packing, "AVG14");
    unsigned factor = 1;
    int suffix = 0;
    if (fields == 5 && averaged &&
        (sscanf(command + length, " %2u%n", &factor, &suffix) != 1 || !uno_sampling::validFactor(factor))) {
        queueText("SB1 ERROR unsupported_average\n");
        return;
    }
    const char *trailer = command + length + suffix;
    const bool health = !strcmp(trailer, " HEALTH1");
    uno_pulse::Settings pulse{};
    int pulseLength = 0;
    const bool candidates = sscanf(trailer, " PULSE1 %5u %4u %4u %4u %4u %4u%n", &pulse.threshold,
        &pulse.minimum, &pulse.maximum, &pulse.separation, &pulse.drift, &pulse.noise, &pulseLength) == 6 &&
        !trailer[pulseLength] && pulse.valid() && hz == 100000 && channel == 0 && !averaged;
    const uint32_t timerPeriod = uno_sampling::period(hz);
    if (!initialized || strlen(tokenHex) != 16 || fields != 5 || (*trailer && !health && !candidates) || !token || channel >= sizeof analogChannels ||
        (!averaged && strcmp(packing, "RAW14") && strcmp(packing, "PACK14")) ||
        (strcmp(mode, "RAW") && strcmp(mode, "DIAG") && strcmp(mode, "MANUAL")) ||
        (channel != 0 && strcmp(mode, "DIAG"))) {
        queueText("SB1 ERROR unsupported_start\n");
        return;
    }
    if (!timerPeriod) {
        queueText("SB1 ERROR UNO rate range is 10000 to 250000 samples/s\n");
        return;
    }
    if (uno_headless::busy()) {
        queueText("SB1 ERROR standalone_sd_busy\n");
        return;
    }
    hostClaimed = true;
    if (!uno_headless::endPreview()) { queueText("SB1 ERROR adc_stop\n"); return; }
    stream = token;
    period = timerPeriod;
    healthStride = health ? uno_health::stride(clockHz, period, blockSamples) : 0;
    healthPending = false;
    pulseEnabled = candidates;
    pulsePending = false;
    pulseCPUUS = pulsePeakUS = 0;
    pulses = {};
    pulses.settings = pulse;
    average = factor;
    packed = !strcmp(packing, "PACK14");
    manual = !strcmp(mode, "MANUAL");
    outputLease = manual;
    captureEndBlock = usbEndBlock;
    shortBlockIndex = 0;
    produced = consumed = peak = sequence = stopReason = sentCount = 0;
    endQueued = ended = gpioPending = stopRequested = false;
    txWaitAt = totalWaitUS = maximumWaitUS = maximumPackUS = 0;
    leaseAt = millis();
    usbStartedAt = nextUSBDisplay = leaseAt;
    if (!start(channel, false)) { releasePins(); queueText("SB1 ERROR adc_start\n"); return; }
    active = true;
    put(tx + headerBytes, clockHz, 4);
    put(tx + headerBytes + 4, period, 4);
    if (averaged) put(tx + headerBytes + 8, average, 4);
    frame(1, 0, startUS, 0, hz, channel, averaged ? 12 : 8);
}
void controls() {
    if (control[4] != 1 || control[7] != 0 || get(control + 8, 8) != stream ||
        get(control + 16, 4) != 0 || get(control + 20, 4) != (crc(control, 20) ^ 0xffffffffu)) return;
    const uint8_t op = control[5], pin = control[6];
    if (op == 1 && pin == 0) {
        releasePins();
        stopRequested = true;
        gpioPending = manual;
    } else if (op == 6 && pin == 0) {
        if (pulseEnabled && directions) pulses.warmFailed = true;
        releasePins();
        gpioPending = manual;
    } else if (!stopRequested && !ended && op == 2 && pin == 0) {
        leaseAt = millis();
        gpioPending = manual;
    } else if (!stopRequested && !ended && manual && outputLease && pin >= 2 && pin <= 12 && !(uno_headless::reservedGPIO & (1u << pin)) && op >= 3 && op <= 5 &&
               uint32_t(millis() - leaseAt) < leaseMillis) {
        const uint32_t bit = 1u << pin;
        if (pulseEnabled && (op != 3 || directions & bit)) pulses.warmFailed = true;
        if (op == 3) {
            pinMode(pin, INPUT);
            directions &= ~bit;
            levels &= ~bit;
        } else {
            digitalWrite(pin, op == 5 ? HIGH : LOW);
            pinMode(pin, OUTPUT);
            directions |= bit;
            levels = op == 5 ? levels | bit : levels & ~bit;
        }
        gpioPending = true;
    }
}
void receiveUSB() {
    if (textBytes) return;
    for (unsigned n = 0; n < 256 && tud_cdc_available(); ++n) {
        const int byte = tud_cdc_read_char();
        if (byte < 0) break;
        if (active) {
            const char *signature = "SBC1";
            if (cmdControl < 4 && byte != signature[cmdControl]) cmdControl = byte == 'S' ? 1 : 0;
            else {
                control[cmdControl++] = uint8_t(byte);
                if (cmdControl == sizeof(control)) { controls(); cmdControl = 0; }
            }
        } else if (!cmdLen && !commandOverflow && byte == '?') {
            hostClaimed = true;
            bootID();
            char line[384];
            snprintf(line, sizeof(line), "SB1 HELLO version=1 target=uno_r4_minima fixture=0 firmware=%s stream=%u boot_id=%08lx%08lx"
                " rates=10000,25000,50000,100000,125000,200000,250000 diag_channels=0,1 adc=raw14 pack14=1 uno_range=10000-250000 avg14=1 health=1 pulse=1 headless=1 reserved_gpio=%lx\nSB1 STATUS pending=-\n",
                uno_headless::firmwareVersion, initialized ? 1u : 0u, static_cast<unsigned long>(boot >> 32), static_cast<unsigned long>(uint32_t(boot)),
                static_cast<unsigned long>(uno_headless::reservedGPIO));
            queueText(line);
            break;
        } else if (byte == '\n') {
            if (cmdLen && !commandOverflow && !txSize && !textBytes) {
                command[cmdLen] = 0;
                if (uno_headless::command(command, textTX, sizeof textTX)) {
                    hostClaimed = true;
                    textBytes = strlen(textTX);
                    textOffset = 0;
                } else parseStart();
            }
            cmdLen = 0;
            commandOverflow = false;
            if (textBytes || txSize) break;
        } else if (byte != '\r' && !commandOverflow) {
            if (cmdLen < sizeof(command) - 1) command[cmdLen++] = char(byte);
            else commandOverflow = true;
        }
    }
}
void releasePulseBlock(bool gap) {
    if (!pulsePending) return;
    if (gap) pulses.resetPulse();
    pulsePending = false;
    __DMB();
    ++consumed;
}
void pulseWork() {
    const uint64_t start = timeUS();
    if (pulses.filled == 0 || pulses.first != pulseIndex || pulses.filled == blockSamples) pulses.begin(pulseIndex);
    const unsigned end = min(unsigned(blockSamples), pulses.filled + 64u);
    const auto &words = blocks[consumed % queueSlots].words;
    while (pulses.filled < end) pulses.append(words[pulses.filled]);
    if (end == blockSamples) pulses.complete();
    pulseCPUUS += uint32_t(timeUS() - start);
    if (end != blockSamples) return;
    pulsePeakUS = max(pulsePeakUS, pulseCPUUS);
    const unsigned size = 8 + 20 * pulses.count;
    if (produced != consumed + 1 || tud_cdc_write_available() < headerBytes + size) {
        releasePulseBlock(true);
        return;
    }
    uint8_t *to = tx + headerBytes;
    put(to, pulses.coverage, 1);
    put(to + 1, pulses.count, 1);
    put(to + 2, 1, 2);
    put(to + 4, pulseCPUUS, 4);
    to += 8;
    for (unsigned i = 0; i < pulses.count; ++i, to += 20) {
        const auto &item = pulses.records[i];
        put(to, item.start, 4);
        put(to + 4, item.peak, 4);
        put(to + 8, item.end, 4);
        put(to + 12, item.height, 2);
        put(to + 14, item.baseline, 2);
        put(to + 16, item.decision, 1);
        put(to + 17, 0, 3);
    }
    frame(pulseFrame, pulseIndex, pulseTime, 0, blockSamples, 0, size);
    releasePulseBlock(false);
}

void dispatch() {
    if (pulsePending && (stopRequested || ended || gpioPending || produced != consumed + 1)) releasePulseBlock(true);
    if (txSize) return;
    if (endQueued) { active = false; return; }
    if (gpioPending && !directions && (stopRequested || ended)) {
        memset(tx + headerBytes, 0, 16);
        frame(3, uint64_t(produced) * blockSamples, timeUS(), 0, 0, 0, 16);
        gpioPending = false;
        return;
    }
    if (pulsePending) {
        pulseWork();
    } else if (consumed != produced) {
        healthPending = false;
        __DMB();
        const auto &block = blocks[consumed % queueSlots];
        const uint64_t index = uint64_t(consumed) * blockSamples;
        const uint32_t count = blockSamples;
        uint8_t *dest = tx + headerBytes;
        const uint64_t packingStart = timeUS();
        if (average > 1) {
            for (unsigned i = 0; i < count; i += average)
                dest += uno_sampling::encodeGroup(dest, block.words + i, average);
            frame(2, index, block.endUS, count / average, 0, 16, size_t(dest - (tx + headerBytes)));
        } else {
            bool canPack = packed;
            if (canPack) {
                for (unsigned i = 0; i < count; i += 4) {
                    const uint16_t a=block.words[i], b=block.words[i+1], c=block.words[i+2], d=block.words[i+3];
                    if ((a|b|c|d) & 0xc000) { canPack = false; break; }
                    dest[0]=uint8_t(a); dest[1]=uint8_t((a>>8)|(b<<6)); dest[2]=uint8_t(b>>2);
                    dest[3]=uint8_t((b>>10)|(c<<4)); dest[4]=uint8_t(c>>4);
                    dest[5]=uint8_t((c>>12)|(d<<2)); dest[6]=uint8_t(d>>6);
                    dest += 7;
                }
            }
            if (!canPack) memcpy(tx + headerBytes, block.words, count * sizeof(uint16_t));
            frame(2, index, block.endUS, count, 0, canPack ? 8 : 0, count * (canPack ? 7 : 8) / 4);
        }
        if (healthStride && (consumed + 1) % healthStride == 0 &&
            produced == consumed + 1 && !stopRequested && !ended &&
            tud_cdc_write_available() >= headerBytes + uno_health::payloadBytes) {
            healthIndex = index;
            healthTime = block.endUS;
            healthSummary = uno_health::summarize(block.words, count);
            healthPending = true;
        }
        maximumPackUS = max(maximumPackUS, uint32_t(timeUS() - packingStart));
        if (pulseEnabled && !stopRequested && !ended && produced == consumed + 1) {
            pulseIndex = uint32_t(index);
            pulseTime = block.endUS;
            pulseSequence = sequence - 1;
            pulseCPUUS = 0;
            pulsePending = true;
        }
        sentCount += count / average;
        __DMB();
        if (!pulsePending) ++consumed;
    } else if (gpioPending) {
        healthPending = false;
        uint32_t input = 0;
        for (uint8_t pin = 2; pin <= 12; ++pin)
            if (!(uno_headless::reservedGPIO & (1u << pin)) && digitalRead(pin)) input |= 1u << pin;
        put(tx + headerBytes, directions, 4);
        put(tx + headerBytes + 4, input, 4);
        put(tx + headerBytes + 8, levels, 4);
        put(tx + headerBytes + 12, outputLease ? 1 : 0, 4);
        frame(3, uint64_t(produced) * blockSamples, timeUS(), 0, 0, 0, 16);
        gpioPending = false;
    } else if (!ended && !stopRequested && healthPending) {
        healthPending = false;
        if (tud_cdc_write_available() >= headerBytes + uno_health::payloadBytes) {
            uint8_t *payload = tx + headerBytes;
            put(payload, healthSummary.sum, 4);
            put(payload + 4, healthSummary.squares, 8);
            put(payload + 12, healthSummary.minimum, 2);
            put(payload + 14, healthSummary.maximum, 2);
            put(payload + 16, healthSummary.low, 2);
            put(payload + 18, healthSummary.high, 2);
            put(payload + 20, healthSummary.errors, 2);
            put(payload + 22, 0, 2);
            frame(healthFrame, healthIndex, healthTime, 0, blockSamples, 0, uno_health::payloadBytes);
        }
    } else if (ended && consumed == produced) {
        // The ADC IRQ can publish its final block after the earlier queue check.
        if (!stopAcquisition() && !stopReason) stopReason = 2;
        put(tx + headerBytes, sentCount, 8);
        put(tx + headerBytes + 8, peak, 4);
        put(tx + headerBytes + 12, maximumPackUS, 4);
        put(tx + headerBytes + 16, maximumWaitUS, 8);
        put(tx + headerBytes + 24, totalWaitUS, 8);
        if (pulseEnabled) put(tx + headerBytes + 32, pulsePeakUS, 4);
        frame(4, uint64_t(produced) * blockSamples, timeUS(), 0, stopReason, stopReason ? 1 : 0, pulseEnabled ? 36 : 32);
        endQueued = true;
    }
}
uint64_t startCard(uint64_t token, uint64_t target) {
    if (!initialized || active) return false;
    if (!setPreview(false)) return 0;
    sdTarget = target;
    captureEndBlock = uint32_t((target + blockSamples - 1) / blockSamples);
    shortBlockIndex = captureEndBlock - 1;
    shortBlockSamples = uint16_t(target - uint64_t(shortBlockIndex) * blockSamples);
    sdWriteFailed = false;
    stream = token;
    period = uno_sampling::period(uno_headless::rate);
    produced = consumed = peak = stopReason = 0;
    stopRequested = ended = false;
    if (start(0, true)) return startUS;
    sdTarget = 0;
    return false;
}
void stopCard(bool fault) {
    sdWriteFailed = sdWriteFailed || fault;
    stopRequested = true;
}
void drainCard() {
    if (!sdTarget) return;
    if (!sdWriteFailed && consumed != produced) {
        __DMB();
        const uint64_t first = uint64_t(consumed) * blockSamples;
        const uint16_t size = uint16_t(min(uint64_t(blockSamples), sdTarget - first));
        const auto &block = blocks[consumed % queueSlots];
        if (!uno_headless::saveBlock(block.words, size, block.endUS)) stopCard(true);
        else if (produced - consumed <= 2) uno_panel::samples(block.words, size);
        else uno_panel::gap(size);
        __DMB();
        ++consumed;
    }
    if (!ended || (!sdWriteFailed && consumed != produced)) return;
    if (!stopAcquisition() && !stopReason) stopReason = 2;
    const uint64_t boundary = min(sdTarget, uint64_t(produced) * blockSamples);
    uno_headless::finished(sdWriteFailed ? 1 : stopReason, boundary, timeUS(), peak);
    sdTarget = 0;
}
} // namespace

void setup() {
    markStack();
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    DWT->CYCCNT = 0;
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
    for (unsigned i = 0; i < 256; ++i) {
        uint32_t value = i;
        for (int bit = 0; bit < 8; ++bit)
            value = (value >> 1) ^ ((value & 1u) ? 0xedb88320u : 0);
        crcTable[i] = value;
    }
    for (uint8_t pin = 2; pin <= 12; ++pin) pinMode(pin, INPUT);
    initialized = initAcquisition();
    (void)R_IOPORT_PinCfg(&g_ioport_ctrl, digitalPinToBspPin(A2), IOPORT_CFG_ANALOG_ENABLE);
    (void)R_IOPORT_PinCfg(&g_ioport_ctrl, digitalPinToBspPin(A3), IOPORT_CFG_ANALOG_ENABLE);
    const uno_headless::Engine engine{startCard, stopCard, [] { tud_task(); (void)timeUS(); },
        crc, timeUS, bootID, []() -> bool { return tud_cdc_connected(); }, stackMargin, readStick, setPreview};
    uno_headless::setup(engine, tx, sizeof tx);
}
void loop() {
    tud_task();
    // The capture ISR advances the extended cycle clock during a run.
    if (!armed) (void)timeUS();
    if (!tud_cdc_connected()) {
        releasePins();
        if (active) stopAcquisition();
        active = false;
        txSize = textBytes = cmdLen = cmdControl = 0;
        hostClaimed = false;
        commandOverflow = false;
    } else {
        receiveUSB();
        if (textBytes) {
            const size_t sent = tud_cdc_write(textTX + textOffset, textBytes - textOffset);
            textOffset += sent;
            if (textOffset == textBytes) textBytes = textOffset = 0;
            if (sent) tud_cdc_write_flush();
        }
    }
    drainCard();
    drainPreview();
    // Send the accepted action reply before starting a lengthy format.
    if (!active && !textBytes) uno_headless::service(hostClaimed, false, false, 0, 0,
        (!sdTarget && !previewActive) || consumed == produced);
    if (!tud_cdc_connected()) return;
    if (active && !ended && uint32_t(millis() - leaseAt) >= leaseMillis) {
        releasePins();
        const uint32_t state = __get_PRIMASK();
        __disable_irq();
        if (armed) haltADC(4);
        __set_PRIMASK(state);
        gpioPending = manual;
    }
    if (active && ended && outputLease) { releasePins(); gpioPending = manual; }
    if (active) dispatch();
    if (txSize) {
        if (!tud_cdc_write_available()) {
            if (!txWaitAt && active) txWaitAt = timeUS();
            else if ((healthPending || pulsePending) && txWaitAt && timeUS() - txWaitAt >= 2000) {
                healthPending = false;
                releasePulseBlock(true);
            }
            return;
        }
        if (txWaitAt) {
            const uint64_t wait = timeUS() - txWaitAt;
            maximumWaitUS = max(maximumWaitUS, wait);
            totalWaitUS += wait;
            txWaitAt = 0;
        }
        const size_t written = tud_cdc_write(tx + txOffset, txSize - txOffset);
        txOffset += written;
        if (txOffset == txSize) txSize = txOffset = 0;
        if (written && !txSize && (!active || endQueued || pulsePending || consumed == produced)) tud_cdc_write_flush();
    }
    // Let the screen refresh in the gaps between USB blocks. Keep display
    // traffic out of the path that drains samples and handles Stop.
    if (active && !ended && !txSize && consumed == produced) {
        const uint32_t now = millis();
        if (int32_t(now - nextUSBDisplay) >= 0) {
            nextUSBDisplay = now + 5;
            uno_headless::service(true, true, manual, sentCount, (now - usbStartedAt) / 1000);
        }
    }
}
