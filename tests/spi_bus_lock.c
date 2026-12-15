#include "spi_bus_lock.h"

#include <stdatomic.h>

static atomic_flag bus_lock = ATOMIC_FLAG_INIT;

int SpiBusLock_TryAcquire(void)
{
    return !atomic_flag_test_and_set_explicit(&bus_lock, memory_order_acquire);
}

void SpiBusLock_Release(void)
{
    atomic_flag_clear_explicit(&bus_lock, memory_order_release);
}
