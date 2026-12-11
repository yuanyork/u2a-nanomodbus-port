#include "spi_port.h"
#include "spi_bus_lock.h"

void SharedSpi_Init(void)
{
    SpiBusLock_Release();
}

SpiResult SharedSpi_Transfer(const SpiSegment *segments, size_t count)
{
    const uint8_t core = SpiPort_CoreId();
    if (core != SPI_CORE0 && core != SPI_CORE1) {
        return SPI_WRONG_CORE;
    }
    if (segments == NULL || count == 0 || count > SPI_MAX_FRAME_BYTES) {
        return SPI_INVALID;
    }

    size_t frame_bytes = 0;
    for (size_t i = 0; i < count; ++i) {
        if (segments[i].length == 0 ||
            segments[i].length > SPI_MAX_FRAME_BYTES - frame_bytes) {
            return SPI_INVALID;
        }
        frame_bytes += segments[i].length;
    }

    if (!SpiBusLock_TryAcquire()) {
        return SPI_RETRY;
    }

    SpiPort_SetCs(core, true);
    const bool completed = SpiPort_Exchange(segments, count);
    if (!completed) {
        SpiPort_AbortAndIdle();
    }
    SpiPort_SetCs(core, false);
    SpiBusLock_Release();
    return completed ? SPI_OK : SPI_IO_ERROR;
}
