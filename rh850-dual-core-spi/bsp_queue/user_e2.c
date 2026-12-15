#include "user_e2.h"
#include "spi_bus_lock.h"
#include "BspInterface.h"
#include <e2_project.h>

#if E2_PE != 0 && E2_PE != 1
#error "Select PE0 or PE1"
#endif
#ifndef E2_PE
#error "Define E2_PE for this image"
#endif

extern void SpiStartup_Publish(void);
extern int SpiStartup_IsReady(void);
E2Queue UserE2;

static E2BusResult transfer(bool write, uint32_t address, uint8_t *data,
                            uint32_t length, uint8_t chip)
{
    /* Adapt these two calls to the actual vendor prototypes. */
    if (write) {
        return E2_MAP_RESULT(BspE2WriteDataBytes(address, data, length, chip));
    }
    return E2_MAP_RESULT(BspE2ReadDataBytes(address, data, length, chip));
}

bool UserE2_Init(uint32_t (*now_us)(void), uint32_t startup_timeout_us)
{
    const E2Config cfg = {
        E2_CAPACITY, E2_PAGE_SIZE, E2_CHUNK_LIMIT, E2_LOCK_WAIT_US,
        E2_LOCAL_CHIP, transfer, now_us
    };
    /* A second PE0 initialization could release a lock held by PE1. */
    if (UserE2.config.transfer || !now_us || !startup_timeout_us) {
        return false;
    }
#if E2_PE == 1
    const uint32_t start = now_us();
    while (!SpiStartup_IsReady()) {
        if ((uint32_t)(now_us() - start) >= startup_timeout_us) {
            return false;
        }
    }
#endif
    if (!E2_Init(&UserE2, &cfg)) {
        return false;
    }
#if E2_PE == 0
    /* Called once after exclusive BSP initialization and boot reads. */
    SpiBusLock_Release();
    SpiStartup_Publish();
#endif
    return true;
}
