#include "e2_queue.h"
#include "spi_bus_lock.h"
#include "BspInterface.h"
#include <stdlib.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) abort(); } while (0)

extern E2Queue Queue0, Queue1;
extern bool Init0(uint32_t (*now)(void), uint32_t timeout);
extern bool Init1(uint32_t (*now)(void), uint32_t timeout);

static uint32_t ticks;
static int ready;
static unsigned calls, completions;
static uint8_t chips[2][512];

static uint32_t now(void) { return ticks++; }
void SpiStartup_Publish(void) { ++ready; }
int SpiStartup_IsReady(void) { return ready; }

int BspE2WriteDataBytes(uint32_t addr, uint8_t *data, uint32_t len, uint8_t chip)
{
    CHECK(ready == 1 && !SpiBusLock_TryAcquire());
    CHECK(chip == 1 || chip == 2);
    CHECK(addr + len <= 512 && addr % 64 + len <= 64);
    ++calls;
    if (calls == 1) {
        CHECK(chip == 1 && len == 2);
        /* Simulate PE1 arriving while PE0 is inside the blocking library. */
        CHECK(E2_Service(&Queue1) == E2_RETRY);
        CHECK(!Init0(now, 100) && !SpiBusLock_TryAcquire());
    }
    memcpy(chips[chip - 1] + addr, data, len);
    ticks += 5000;
    return 0;
}

int BspE2ReadDataBytes(uint32_t addr, uint8_t *data, uint32_t len, uint8_t chip)
{
    CHECK(chip == 2 && !SpiBusLock_TryAcquire());
    CHECK(addr + len <= 512);
    memcpy(data, chips[chip - 1] + addr, len);
    return 0;
}

static void done(void *context, E2Status status, const uint8_t *data, uint32_t length)
{
    CHECK(status == E2_DONE && length > 0);
    CHECK(SpiBusLock_TryAcquire());
    SpiBusLock_Release();
    if (context) {
        *(uint8_t *)context = data[0];
    }
    ++completions;
}

int main(void)
{
    uint8_t payload[] = {1, 2, 3, 4};
    uint8_t other = 9, readback = 0;
    CHECK(!Init1(now, 10));
    CHECK(E2_Service(&Queue1) == E2_INVALID);
    CHECK(E2_Read(&Queue1, 62, 1, done, NULL) == E2_INVALID);
    CHECK(Init0(now, 100) && Init1(now, 100));
    CHECK(E2_Write(&Queue0, 62, payload, 4, done, NULL) == E2_ACCEPTED);
    CHECK(E2_Write(&Queue1, 62, &other, 1, done, NULL) == E2_ACCEPTED);
    CHECK(E2_Service(&Queue0) == E2_PROGRESS);
    CHECK(E2_Service(&Queue1) == E2_DONE);
    CHECK(E2_Service(&Queue0) == E2_DONE);
    CHECK(E2_Read(&Queue1, 62, 1, done, &readback) == E2_ACCEPTED);
    CHECK(E2_Service(&Queue1) == E2_DONE);
    CHECK(calls == 3 && completions == 3 && readback == other);
    CHECK(memcmp(chips[0] + 62, payload, 4) == 0);
    return 0;
}
