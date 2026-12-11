#ifndef SPI_PORT_H
#define SPI_PORT_H

#include <stdbool.h>
#include "shared_spi.h"

#ifdef __cplusplus
extern "C" {
#endif

uint8_t SpiPort_CoreId(void);
uint32_t SpiPort_NowUs(void); /* Free-running counter, modulo 2^32. */
SpiResult SpiPort_TryLock(void); /* SPI_OK, SPI_RETRY, or SPI_LOCK_ERROR. */
void SpiPort_Unlock(void);
void SpiPort_SetCs(uint8_t device, bool active);

/*
 * Bounded, synchronous I/O for the entire frame under one software CS.
 * Success requires the last bit on the wire and the controller idle.
 */
bool SpiPort_Exchange(const SpiSegment *segments, size_t count);

/* Stop SCK, flush RX and leave hardware idle before returning after an error. */
void SpiPort_AbortAndIdle(void);

#ifdef __cplusplus
}
#endif
#endif
