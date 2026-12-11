#ifndef SPI_BUS_LOCK_H
#define SPI_BUS_LOCK_H

#ifdef __cplusplus
extern "C" {
#endif

/* One attempt. Returns 1 on acquisition, 0 when busy or the reservation is lost. */
int SpiBusLock_TryAcquire(void);

/* Only the owner may release, except during single-core startup initialization. */
void SpiBusLock_Release(void);

#ifdef __cplusplus
}
#endif
#endif
