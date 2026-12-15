#include "board_mspi.h"
#include "core_main.h"
#include "spi_port.h"

/* Implemented beside the shared lock in spi_bus_lock.asm. */
extern void SpiStartup_Publish(void);
extern int SpiStartup_IsReady(void);

enum { DEMO_ADDRESS = 62, SERVICE_PERIOD_US = 100, STARTUP_TIMEOUT_US = 100000 };

volatile EepromResult Core0_EepromResult = EEPROM_RETRY;
volatile EepromResult Core1_EepromResult = EEPROM_RETRY;

static void startup_failed(void)
{
    BoardMspi_Fatal();
    for (;;) {
        /* Wait for coordinated reset. */
    }
}

static void run_foreground(uint8_t core, const uint8_t *data, size_t length,
                           volatile EepromResult *result)
{
    Eeprom chip;
    *result = Eeprom_Init(&chip, core);
    if (*result == EEPROM_OK) {
        *result = Eeprom_BeginWrite(&chip, DEMO_ADDRESS, data, length);
    }

    uint32_t last_service = SpiPort_NowUs();
    for (;;) {
        Board_RunForeground(core);
        const uint32_t now = SpiPort_NowUs();
        if (*result == EEPROM_PENDING &&
            (uint32_t)(now - last_service) >= SERVICE_PERIOD_US) {
            last_service = now;
            *result = Eeprom_Poll(&chip);
        }
    }
}

void Core0_Main(void)
{
    static const uint8_t data[] = {0x10, 0x11, 0x12, 0x13};
    if (SpiPort_CoreId() != SPI_CORE0 || !Rh850Spi_InitHardware()) {
        startup_failed();
    }
    SharedSpi_Init();
    SpiStartup_Publish();
    run_foreground(SPI_CORE0, data, sizeof(data), &Core0_EepromResult);
}

void Core1_Main(void)
{
    static const uint8_t data[] = {0x20, 0x21, 0x22, 0x23};
    if (SpiPort_CoreId() != SPI_CORE1) {
        startup_failed();
    }
    const uint32_t start = SpiPort_NowUs();
    while (!SpiStartup_IsReady()) {
        if ((uint32_t)(SpiPort_NowUs() - start) >= STARTUP_TIMEOUT_US) {
            startup_failed();
        }
    }
    run_foreground(SPI_CORE1, data, sizeof(data), &Core1_EepromResult);
}
