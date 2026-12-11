#include "Os.h"
#include "board_mspi.h"
#include "eeprom.h"

/* Choose an application-reserved EEPROM offset before enabling these tasks. */
enum { DEMO_ADDRESS = 62 };

static Eeprom eeprom0;
static Eeprom eeprom1;
static const uint8_t data0[] = {0x10, 0x11, 0x12, 0x13};
static const uint8_t data1[] = {0x20, 0x21, 0x22, 0x23};
volatile EepromResult Core0_EepromResult = EEPROM_RETRY;
volatile EepromResult Core1_EepromResult = EEPROM_RETRY;

bool Rh850Spi_InitBeforeTasks(void)
{
    if (!Rh850Spi_InitHardware()) {
        return false;
    }
    SharedSpi_Init();
    return true;
}

static void run_task(Eeprom *chip, uint8_t core, const uint8_t *data, size_t size,
                     volatile EepromResult *result)
{
    if (*result == EEPROM_RETRY) {
        *result = Eeprom_Init(chip, core);
        if (*result == EEPROM_OK) {
            *result = Eeprom_BeginWrite(chip, DEMO_ADDRESS, data, size);
        }
    } else if (*result == EEPROM_PENDING) {
        *result = Eeprom_Poll(chip);
    }
}

TASK(EepromCore0Task)
{
    run_task(&eeprom0, SPI_CORE0, data0, sizeof(data0), &Core0_EepromResult);
    (void)TerminateTask();
}

TASK(EepromCore1Task)
{
    run_task(&eeprom1, SPI_CORE1, data1, sizeof(data1), &Core1_EepromResult);
    (void)TerminateTask();
}
