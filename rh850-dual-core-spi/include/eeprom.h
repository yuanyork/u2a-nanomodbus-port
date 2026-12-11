#ifndef EEPROM_H
#define EEPROM_H

#include "shared_spi.h"

#ifdef __cplusplus
extern "C" {
#endif

enum { EEPROM_CAPACITY = 32768, EEPROM_PAGE_SIZE = 64 };

typedef enum {
    EEPROM_OK,
    EEPROM_PENDING,     /* An asynchronous write is in progress. */
    EEPROM_RETRY,       /* Read encountered a busy bus or busy device. */
    EEPROM_ACTIVE,      /* An existing write already owns this context. */
    EEPROM_INVALID,
    EEPROM_WRONG_CORE,
    EEPROM_IO_ERROR,
    EEPROM_LOCK_ERROR,
    EEPROM_TIMEOUT,
    EEPROM_WRITE_DISABLED,
    EEPROM_VERIFY_FAILED
} EepromResult;

/* Driver state. Initialize one instance per core and keep it in that core's task. */
typedef struct {
    const uint8_t *source;
    size_t remaining;
    size_t page_bytes;
    uint32_t wait_started_us;
    uint32_t last_poll_us;
    uint16_t address;
    uint8_t owner_core;
    uint8_t phase;
    EepromResult result;
} Eeprom;

/* Keep the source buffer valid and unchanged until Eeprom_Poll is terminal. */
EepromResult Eeprom_Init(Eeprom *eeprom, uint8_t owner_core);
EepromResult Eeprom_BeginWrite(Eeprom *eeprom, uint16_t address,
                             const uint8_t *source, size_t length);
EepromResult Eeprom_Poll(Eeprom *eeprom);

/* One read of 1..64 bytes. Use smaller calls to read a larger range. */
EepromResult Eeprom_Read(Eeprom *eeprom, uint16_t address,
                         uint8_t *destination, size_t length);

#ifdef __cplusplus
}
#endif
#endif
