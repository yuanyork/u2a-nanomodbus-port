#include "e2_queue.h"
#include "spi_bus_lock.h"
#include <string.h>

bool E2_Init(E2Queue *q, const E2Config *cfg)
{
    if (!q || !cfg || !cfg->capacity || !cfg->page_size || !cfg->max_transfer ||
        !cfg->wait_us || !cfg->transfer || !cfg->now_us) {
        return false;
    }
    *q = (E2Queue){ .config = *cfg };
    return true;
}

static E2Status submit(E2Queue *q, uint32_t address, const uint8_t *source,
                       uint32_t length, E2Completion complete, void *context)
{
    if (!q || !complete || !length || length > E2_MAX_BYTES ||
        address >= q->config.capacity || length > q->config.capacity - address) {
        return E2_INVALID;
    }
    if (q->halted) {
        return E2_BUS_UNSAFE;
    }
    if (q->count == E2_DEPTH) {
        return E2_FULL;
    }
    E2Job *job = &q->jobs[(q->head + q->count) % E2_DEPTH];
    job->address = address;
    job->length = length;
    job->offset = 0;
    job->write = source != NULL;
    job->complete = complete;
    job->context = context;
    if (source) {
        memcpy(job->data, source, length);
    }
    ++q->count;
    return E2_ACCEPTED;
}

E2Status E2_Write(E2Queue *q, uint32_t address, const uint8_t *data,
                  uint32_t length, E2Completion complete, void *context)
{
    return data ? submit(q, address, data, length, complete, context) : E2_INVALID;
}

E2Status E2_Read(E2Queue *q, uint32_t address, uint32_t length,
                 E2Completion complete, void *context)
{
    return submit(q, address, NULL, length, complete, context);
}

static E2Status finish(E2Queue *q, E2Job *job, E2Status status)
{
    /* Keep this slot reserved while the callback reads its data. */
    q->servicing = true;
    job->complete(job->context, status, job->data, job->offset);
    q->servicing = false;
    q->head = (q->head + 1U) % E2_DEPTH;
    --q->count;
    q->waiting = false;
    return status;
}

E2Status E2_Service(E2Queue *q)
{
    if (!q || !q->config.transfer || q->servicing) {
        return E2_INVALID;
    }
    if (q->halted) {
        return E2_BUS_UNSAFE;
    }
    if (!q->count) {
        return E2_IDLE;
    }
    E2Job *job = &q->jobs[q->head];
    const E2Config *cfg = &q->config;
    const uint32_t address = job->address + job->offset;
    uint32_t chunk = job->length - job->offset;
    if (chunk > cfg->max_transfer) {
        chunk = cfg->max_transfer;
    }
    if (job->write) {
        const uint32_t room = cfg->page_size - address % cfg->page_size;
        if (chunk > room) {
            chunk = room;
        }
    }

    const uint32_t now = cfg->now_us();
    if (q->waiting && (uint32_t)(now - q->wait_start) >= cfg->wait_us) {
        return finish(q, job, E2_TIMEOUT);
    }
    if (!SpiBusLock_TryAcquire()) {
        if (!q->waiting) {
            q->waiting = true;
            q->wait_start = now;
        }
        return E2_RETRY;
    }

    q->waiting = false;
    q->servicing = true;
    const E2BusResult result = cfg->transfer(job->write, address,
                                             job->data + job->offset, chunk, cfg->chip);
    q->servicing = false;
    if (result != BSP_OK_IDLE && result != BSP_ERROR_IDLE) {
        /* Quarantine the controller until both PEs are stopped and reset. */
        q->halted = true;
        while (q->count) {
            finish(q, &q->jobs[q->head], E2_BUS_UNSAFE);
        }
        return E2_BUS_UNSAFE;
    }
    SpiBusLock_Release();
    if (result == BSP_ERROR_IDLE) {
        return finish(q, job, E2_FAULT);
    }
    job->offset += chunk;
    if (job->offset == job->length) {
        return finish(q, job, E2_DONE);
    }
    return E2_PROGRESS;
}
