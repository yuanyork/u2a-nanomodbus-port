#ifndef E2_QUEUE_H
#define E2_QUEUE_H

#include <stdbool.h>
#include <stdint.h>

enum { E2_DEPTH = 4, E2_MAX_BYTES = 256 };

typedef enum {
    E2_ACCEPTED, E2_FULL, E2_INVALID, E2_IDLE, E2_RETRY, E2_PROGRESS,
    E2_DONE, E2_TIMEOUT, E2_FAULT, E2_BUS_UNSAFE
} E2Status;

/* The adapter must distinguish an idle bus from an uncertain hardware state. */
typedef enum { BSP_OK_IDLE, BSP_ERROR_IDLE, BSP_UNSAFE } E2BusResult;
typedef E2BusResult (*E2Transfer)(bool write, uint32_t address, uint8_t *data,
                                  uint32_t length, uint8_t chip);
typedef void (*E2Completion)(void *context, E2Status status,
                             const uint8_t *data, uint32_t completed);

typedef struct {
    uint32_t capacity;
    uint32_t page_size;
    uint32_t max_transfer;
    uint32_t wait_us;
    uint8_t chip;
    E2Transfer transfer;
    uint32_t (*now_us)(void);
} E2Config;

typedef struct {
    uint8_t data[E2_MAX_BYTES];
    uint32_t address, length, offset;
    bool write;
    E2Completion complete;
    void *context;
} E2Job;

typedef struct {
    E2Config config;
    E2Job jobs[E2_DEPTH];
    unsigned head, count;
    uint32_t wait_start;
    bool waiting, servicing, halted;
} E2Queue;

bool E2_Init(E2Queue *queue, const E2Config *config);
E2Status E2_Write(E2Queue *queue, uint32_t address, const uint8_t *data,
                  uint32_t length, E2Completion complete, void *context);
E2Status E2_Read(E2Queue *queue, uint32_t address, uint32_t length,
                 E2Completion complete, void *context);
E2Status E2_Service(E2Queue *queue);
#endif
