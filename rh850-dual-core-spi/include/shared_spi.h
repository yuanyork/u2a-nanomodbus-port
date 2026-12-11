#ifndef SHARED_SPI_H
#define SHARED_SPI_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum { SPI_CORE0 = 0, SPI_CORE1 = 1, SPI_CORE_INVALID = 255 };
enum { SPI_MAX_FRAME_BYTES = 67 };

typedef enum {
    SPI_OK,
    SPI_RETRY,
    SPI_WRONG_CORE,
    SPI_INVALID,
    SPI_IO_ERROR,
    /* Retained for compatibility with the previous port interface. */
    SPI_LOCK_ERROR
} SpiResult;

typedef struct {
    const uint8_t *tx;  /* NULL transmits 0xFF. */
    uint8_t *rx;        /* NULL discards received bytes. */
    size_t length;
} SpiSegment;

/* Call from one core before either core can access the bus. */
void SharedSpi_Init(void);

/* One CS assertion spans all segments. CS is selected by the calling core. */
SpiResult SharedSpi_Transfer(const SpiSegment *segments, size_t count);

#ifdef __cplusplus
}
#endif
#endif
