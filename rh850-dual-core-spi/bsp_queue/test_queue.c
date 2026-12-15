#include "e2_queue.h"
#include "spi_bus_lock.h"
#include <stdlib.h>
#include <string.h>

#define CHECK(condition) do { if (!(condition)) abort(); } while (0)

static uint32_t clock_us, calls, completions, confirmed;
static uint8_t memory[2][512];
static E2Status last;
static E2BusResult response = BSP_OK_IDLE;

static uint32_t now(void) { return clock_us; }

static E2BusResult mock(bool write, uint32_t addr, uint8_t *data,
                        uint32_t length, uint8_t chip)
{
    CHECK(!SpiBusLock_TryAcquire());
    ++calls;
    CHECK(chip < 2 && addr + length <= 512 && length <= 64);
    if (response != BSP_OK_IDLE) {
        return response;
    }
    if (write) {
        CHECK(addr % 64 + length <= 64);
        memcpy(memory[chip] + addr, data, length);
    } else {
        memcpy(data, memory[chip] + addr, length);
    }
    return response;
}

static void done(void *context, E2Status status, const uint8_t *data, uint32_t length)
{
    ++completions;
    last = status;
    confirmed = length;
    if (context && status == E2_DONE) {
        memcpy(context, data, length);
    }
}

int main(void)
{
    E2Queue a, b;
    E2Config cfg = {512, 64, 64, 100, 0, mock, now};
    CHECK(E2_Init(&a, &cfg));
    cfg.chip = 1;
    CHECK(E2_Init(&b, &cfg));
    uint8_t buffer[204], readback[204];
    memset(buffer, 42, sizeof buffer);
    CHECK(E2_Write(&a, 62, buffer, 204, done, NULL) == E2_ACCEPTED);
    memset(buffer, 7, sizeof buffer);
    CHECK(E2_Write(&b, 62, buffer, 1, done, NULL) == E2_ACCEPTED);
    CHECK(E2_Read(&a, 62, 204, done, readback) == E2_ACCEPTED);
    CHECK(SpiBusLock_TryAcquire());
    CHECK(E2_Service(&a) == E2_RETRY && calls == 0);
    SpiBusLock_Release();
    CHECK(E2_Service(&a) == E2_PROGRESS);
    CHECK(E2_Service(&b) == E2_DONE && memory[1][62] == 7);
    for (unsigned i = 0; i < 3; ++i) {
        CHECK(E2_Service(&a) == E2_PROGRESS);
    }
    CHECK(E2_Service(&a) == E2_DONE && calls == 6);
    for (unsigned i = 0; i < 4; ++i) {
        CHECK(E2_Service(&a) == (i == 3 ? E2_DONE : E2_PROGRESS));
    }
    CHECK(completions == 3 && confirmed == 204);
    for (unsigned i = 0; i < 204; ++i) {
        CHECK(readback[i] == 42);
    }
    CHECK(E2_Read(&a, 511, 2, done, NULL) == E2_INVALID);
    for (unsigned i = 0; i < E2_DEPTH; ++i) {
        CHECK(E2_Read(&a, i, 1, done, NULL) == E2_ACCEPTED);
    }
    CHECK(E2_Read(&a, 0, 1, done, NULL) == E2_FULL);
    clock_us = UINT32_MAX - 20U;
    CHECK(SpiBusLock_TryAcquire());
    CHECK(E2_Service(&a) == E2_RETRY);
    clock_us += 100;
    CHECK(E2_Service(&a) == E2_TIMEOUT && last == E2_TIMEOUT);
    CHECK(!SpiBusLock_TryAcquire());
    SpiBusLock_Release();
    response = BSP_ERROR_IDLE;
    CHECK(E2_Service(&a) == E2_FAULT);
    response = BSP_OK_IDLE;
    CHECK(E2_Write(&b, 62, buffer, 204, done, NULL) == E2_ACCEPTED);
    CHECK(E2_Service(&b) == E2_PROGRESS);
    response = BSP_ERROR_IDLE;
    CHECK(E2_Service(&b) == E2_FAULT && confirmed == 2);
    response = BSP_UNSAFE;
    CHECK(E2_Service(&a) == E2_BUS_UNSAFE && completions == 8);
    CHECK(!SpiBusLock_TryAcquire() && E2_Service(&a) == E2_BUS_UNSAFE);
    return 0;
}
