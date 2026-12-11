#include "Os.h"
#include "board_mspi.h"
#include "spi_port.h"

/* Example budgets for 4 MHz SPI and a 67-byte maximum frame. */
enum { FRAME_TIMEOUT_US = 500, ABORT_TIMEOUT_US = 500, CS_GUARD_US = 1 };

static void fatal_bus(void)
{
    BoardMspi_Fatal();
    for (;;) {
        /* The shared controller may only be recovered by coordinated restart. */
    }
}

bool Rh850Spi_InitBeforeTasks(void)
{
    if (!BoardMspi_Init()) {
        return false;
    }
    BoardMspi_SetCs(SPI_CORE0, false);
    BoardMspi_SetCs(SPI_CORE1, false);
    BoardMspi_DelayUs(CS_GUARD_US);
    return true;
}

uint8_t SpiPort_CoreId(void)
{
    const CoreIdType core = GetCoreID();
    if (core == OS_CORE_ID_0) {
        return SPI_CORE0;
    }
    if (core == OS_CORE_ID_1) {
        return SPI_CORE1;
    }
    return SPI_CORE_INVALID;
}

uint32_t SpiPort_NowUs(void)
{
    return BoardMspi_NowUs();
}

SpiResult SpiPort_TryLock(void)
{
    TryToGetSpinlockType acquired;
    const StatusType status = TryToGetSpinlock(SpiBusSpinlock, &acquired);
    if (status != E_OK) {
        return SPI_LOCK_ERROR;
    }
    return acquired == TRYTOGETSPINLOCK_SUCCESS ? SPI_OK : SPI_RETRY;
}

void SpiPort_Unlock(void)
{
    if (ReleaseSpinlock(SpiBusSpinlock) != E_OK) {
        fatal_bus();
    }
}

void SpiPort_SetCs(uint8_t device, bool active)
{
    if (!active) {
        BoardMspi_DelayUs(CS_GUARD_US);
    }
    BoardMspi_SetCs(device, active);
    BoardMspi_DelayUs(CS_GUARD_US);
}

static bool wait_until(bool (*ready)(void), uint32_t start_us)
{
    do {
        if (BoardMspi_HasError() ||
            (uint32_t)(BoardMspi_NowUs() - start_us) >= FRAME_TIMEOUT_US) {
            return false;
        }
    } while (!ready());
    return true;
}

bool SpiPort_Exchange(const SpiSegment *segments, size_t count)
{
    const uint32_t start_us = BoardMspi_NowUs();
    for (size_t s = 0; s < count; ++s) {
        const SpiSegment *segment = &segments[s];
        for (size_t b = 0; b < segment->length; ++b) {
            if (!wait_until(BoardMspi_TxReady, start_us)) {
                return false;
            }
            BoardMspi_Write(segment->tx != NULL ? segment->tx[b] : UINT8_C(0xff));
            if (!wait_until(BoardMspi_RxReady, start_us)) {
                return false;
            }
            const uint8_t received = BoardMspi_Read();
            if (segment->rx != NULL) {
                segment->rx[b] = received;
            }
        }
    }
    return wait_until(BoardMspi_IsIdle, start_us);
}

void SpiPort_AbortAndIdle(void)
{
    if (!BoardMspi_AbortAndIdle(ABORT_TIMEOUT_US)) {
        fatal_bus();
    }
}
