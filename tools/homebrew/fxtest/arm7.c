// fxtest - ARM7 side: the chips on the ARM7's SPI bus. Reads the firmware
// and power chip once, then reads the touchscreen over and over, leaving
// what it found in main RAM for tests/test_nds.cpp.
#include <stdint.h>

#define REG16(a) (*(volatile uint16_t*)(a))
#define REG32(a) (*(volatile uint32_t*)(a))
#define SPICNT    REG16(0x040001C0)
#define SPIDATA   REG16(0x040001C2)
#define EXTKEYIN  REG16(0x04000136)

// SPICNT: bit 15 on, bits 8-9 which chip, bit 11 keep it selected, bits 0-1 speed.
#define SPI_ON    0x8000
#define SPI_HOLD  0x0800
#define DEV_POWER    (0 << 8)
#define DEV_FIRMWARE (1 << 8)
#define DEV_TOUCH    (2 << 8)

#define TOUCH_RESULTS ((volatile uint32_t*)0x02300200)

void* memset(void* d, int c, unsigned n) { uint8_t* p = d; while (n--) *p++ = (uint8_t)c; return d; }
void* memcpy(void* d, const void* s, unsigned n) { uint8_t* p = d; const uint8_t* q = s; while (n--) *p++ = *q++; return d; }

static uint8_t spi(uint16_t device, uint8_t v, int last) {
    SPICNT = SPI_ON | device | 1 | (last ? 0 : SPI_HOLD);
    SPIDATA = v;
    while (SPICNT & 0x80) {}   // busy
    return (uint8_t)SPIDATA;
}

// Touchscreen: command "measure channel N", then two bytes of answer.
static uint32_t touch_read(uint8_t command) {
    spi(DEV_TOUCH, command, 0);
    uint32_t hi = spi(DEV_TOUCH, 0, 0);
    uint32_t lo = spi(DEV_TOUCH, 0, 1);
    return ((hi << 5) | (lo >> 3)) & 0xFFF;
}

static uint8_t firmware_byte(uint32_t addr) {
    spi(DEV_FIRMWARE, 0x03, 0);
    spi(DEV_FIRMWARE, (uint8_t)(addr >> 16), 0);
    spi(DEV_FIRMWARE, (uint8_t)(addr >> 8), 0);
    spi(DEV_FIRMWARE, (uint8_t)addr, 0);
    return spi(DEV_FIRMWARE, 0, 1);
}

int main(void) {
    // Firmware: header 0x20 says where the user settings are (in units of 8 bytes).
    uint32_t settings = (firmware_byte(0x20) | (firmware_byte(0x21) << 8)) * 8;
    TOUCH_RESULTS[3] = firmware_byte(settings + 0x58) | (firmware_byte(settings + 0x59) << 8);  // calibration X1
    spi(DEV_POWER, 0x80 | 0, 0);                         // read power register 0
    TOUCH_RESULTS[4] = spi(DEV_POWER, 0, 1);

    for (uint32_t n = 1;; n++) {
        TOUCH_RESULTS[0] = touch_read(0xD0);   // channel 5: X
        TOUCH_RESULTS[1] = touch_read(0x90);   // channel 1: Y
        TOUCH_RESULTS[2] = EXTKEYIN;           // bit 6 = 0 while the pen is down
        TOUCH_RESULTS[5] = n;
    }
}
