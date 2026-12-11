#include "eeprom.h"
#include "spi_port.h"

#include <string.h>

enum {
    CMD_WREN = 0x06, CMD_RDSR = 0x05, CMD_WRITE = 0x02, CMD_READ = 0x03,
    STATUS_WIP = 0x01, STATUS_WEL = 0x02,
    WRITE_TIMEOUT_US = 6000, POLL_INTERVAL_US = 100
};

enum { IDLE, CHECK_READY, ENABLE_WRITE, CHECK_WEL, PROGRAM_PAGE,
       WAIT_FOR_WRITE, VERIFY_PAGE };

static bool owns_device(const Eeprom *eeprom)
{
    return (eeprom->owner_core == SPI_CORE0 || eeprom->owner_core == SPI_CORE1) &&
           SpiPort_CoreId() == eeprom->owner_core;
}

static bool valid_range(uint16_t address, size_t length)
{
    return address < EEPROM_CAPACITY && length > 0 &&
           length <= (size_t)EEPROM_CAPACITY - address;
}

static EepromResult finish(Eeprom *eeprom, EepromResult result)
{
    eeprom->source = NULL;
    eeprom->phase = IDLE;
    eeprom->result = result;
    return result;
}

static EepromResult transfer_error(SpiResult result)
{
    switch (result) {
    case SPI_OK:         return EEPROM_OK;
    case SPI_RETRY:      return EEPROM_RETRY;
    case SPI_WRONG_CORE: return EEPROM_WRONG_CORE;
    case SPI_INVALID:    return EEPROM_INVALID;
    case SPI_LOCK_ERROR: return EEPROM_LOCK_ERROR;
    default:             return EEPROM_IO_ERROR;
    }
}

static SpiResult read_status(uint8_t *status)
{
    const uint8_t command = CMD_RDSR;
    const SpiSegment segments[] = {{&command, NULL, 1}, {NULL, status, 1}};
    return SharedSpi_Transfer(segments, 2);
}

static SpiResult memory_frame(uint8_t command, uint16_t address,
                              const uint8_t *tx, uint8_t *rx, size_t length)
{
    const uint8_t header[] = {command, (uint8_t)(address >> 8), (uint8_t)address};
    const SpiSegment segments[] = {{header, NULL, sizeof(header)}, {tx, rx, length}};
    return SharedSpi_Transfer(segments, 2);
}

static void enter_phase(Eeprom *eeprom, uint8_t phase)
{
    const uint32_t now = SpiPort_NowUs();
    eeprom->wait_started_us = now;
    eeprom->last_poll_us = now - (phase == CHECK_READY ? POLL_INTERVAL_US : 0);
    eeprom->phase = phase;
}

static EepromResult poll_wip(Eeprom *eeprom, uint8_t ready_phase)
{
    const uint32_t now = SpiPort_NowUs();
    if ((uint32_t)(now - eeprom->last_poll_us) < POLL_INTERVAL_US) {
        return EEPROM_PENDING;
    }

    uint8_t status = 0;
    const SpiResult spi = read_status(&status);
    if (spi == SPI_OK) {
        eeprom->last_poll_us = SpiPort_NowUs();
        if ((status & STATUS_WIP) == 0) {
            enter_phase(eeprom, ready_phase);
            return EEPROM_PENDING;
        }
    } else if (spi != SPI_RETRY) {
        return finish(eeprom, transfer_error(spi));
    }

    if ((uint32_t)(SpiPort_NowUs() - eeprom->wait_started_us) >= WRITE_TIMEOUT_US) {
        return finish(eeprom, EEPROM_TIMEOUT);
    }
    return EEPROM_PENDING;
}

EepromResult Eeprom_Init(Eeprom *eeprom, uint8_t owner_core)
{
    if (eeprom == NULL || (owner_core != SPI_CORE0 && owner_core != SPI_CORE1)) {
        return EEPROM_INVALID;
    }
    if (SpiPort_CoreId() != owner_core) {
        return EEPROM_WRONG_CORE;
    }
    const Eeprom initial = {.owner_core = owner_core, .result = EEPROM_OK};
    *eeprom = initial;
    return EEPROM_OK;
}

EepromResult Eeprom_BeginWrite(Eeprom *eeprom, uint16_t address,
                             const uint8_t *source, size_t length)
{
    if (eeprom == NULL || source == NULL || !valid_range(address, length)) {
        return EEPROM_INVALID;
    }
    if (!owns_device(eeprom)) {
        return EEPROM_WRONG_CORE;
    }
    if (eeprom->phase != IDLE) {
        return EEPROM_ACTIVE;
    }

    eeprom->address = address;
    eeprom->source = source;
    eeprom->remaining = length;
    eeprom->result = EEPROM_PENDING;
    enter_phase(eeprom, CHECK_READY);
    return EEPROM_PENDING;
}

EepromResult Eeprom_Poll(Eeprom *eeprom)
{
    if (eeprom == NULL) {
        return EEPROM_INVALID;
    }
    if (!owns_device(eeprom)) {
        return EEPROM_WRONG_CORE;
    }

    SpiResult spi;
    uint8_t data[EEPROM_PAGE_SIZE];
    const uint8_t enable = CMD_WREN;
    const SpiSegment wren = {&enable, NULL, 1};
    switch (eeprom->phase) {
    case IDLE:
        return eeprom->result;
    case CHECK_READY:
        return poll_wip(eeprom, ENABLE_WRITE);
    case ENABLE_WRITE:
        spi = SharedSpi_Transfer(&wren, 1);
        if (spi == SPI_OK) {
            enter_phase(eeprom, CHECK_WEL);
        }
        break;
    case CHECK_WEL:
        spi = read_status(data);
        if (spi == SPI_OK) {
            if ((data[0] & STATUS_WEL) == 0) {
                return finish(eeprom, EEPROM_WRITE_DISABLED);
            }
            enter_phase(eeprom, PROGRAM_PAGE);
        }
        break;
    case PROGRAM_PAGE:
        eeprom->page_bytes = EEPROM_PAGE_SIZE - eeprom->address % EEPROM_PAGE_SIZE;
        if (eeprom->page_bytes > eeprom->remaining) {
            eeprom->page_bytes = eeprom->remaining;
        }
        spi = memory_frame(CMD_WRITE, eeprom->address, eeprom->source, NULL,
                           eeprom->page_bytes);
        if (spi == SPI_OK) {
            enter_phase(eeprom, WAIT_FOR_WRITE);
        }
        break;
    case WAIT_FOR_WRITE:
        return poll_wip(eeprom, VERIFY_PAGE);
    case VERIFY_PAGE:
        spi = memory_frame(CMD_READ, eeprom->address, NULL, data, eeprom->page_bytes);
        if (spi == SPI_OK) {
            if (memcmp(data, eeprom->source, eeprom->page_bytes) != 0) {
                return finish(eeprom, EEPROM_VERIFY_FAILED);
            }
            eeprom->remaining -= eeprom->page_bytes;
            if (eeprom->remaining == 0) {
                return finish(eeprom, EEPROM_OK);
            }
            eeprom->address += (uint16_t)eeprom->page_bytes;
            eeprom->source += eeprom->page_bytes;
            enter_phase(eeprom, ENABLE_WRITE);
        }
        break;
    default:
        return finish(eeprom, EEPROM_INVALID);
    }

    if (spi == SPI_OK) {
        return EEPROM_PENDING;
    }
    if (spi == SPI_RETRY) {
        if ((uint32_t)(SpiPort_NowUs() - eeprom->wait_started_us) >= WRITE_TIMEOUT_US) {
            return finish(eeprom, EEPROM_TIMEOUT);
        }
        return EEPROM_PENDING;
    }
    return finish(eeprom, transfer_error(spi));
}

EepromResult Eeprom_Read(Eeprom *eeprom, uint16_t address,
                         uint8_t *destination, size_t length)
{
    if (eeprom == NULL || destination == NULL || length > EEPROM_PAGE_SIZE ||
        !valid_range(address, length)) {
        return EEPROM_INVALID;
    }
    if (!owns_device(eeprom)) {
        return EEPROM_WRONG_CORE;
    }
    if (eeprom->phase != IDLE) {
        return EEPROM_ACTIVE;
    }
    uint8_t status;
    const SpiResult spi = read_status(&status);
    if (spi != SPI_OK) {
        return transfer_error(spi);
    }
    if (status & STATUS_WIP) {
        return EEPROM_RETRY;
    }
    return transfer_error(memory_frame(CMD_READ, address, NULL, destination, length));
}
