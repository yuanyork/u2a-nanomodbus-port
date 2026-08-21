#ifndef U2A_NMBS_PORT_H
#define U2A_NMBS_PORT_H

#include <stdint.h>

#include "nanomodbus.h"

#ifdef __cplusplus
extern "C" {
#endif

#ifndef U2A_NMBS_RTU_MAX_ADU_LENGTH
#define U2A_NMBS_RTU_MAX_ADU_LENGTH (256U)
#endif

/* Usable complete-frame queue depth. One additional slot is kept internally. */
#ifndef U2A_NMBS_RX_QUEUE_DEPTH
#define U2A_NMBS_RX_QUEUE_DEPTH (2U)
#endif

#if U2A_NMBS_RX_QUEUE_DEPTH < 1U
#error "U2A_NMBS_RX_QUEUE_DEPTH must be at least 1"
#endif

typedef enum
{
    U2A_NMBS_RESULT_OK = 0,
    U2A_NMBS_RESULT_INVALID_PARAM,
    U2A_NMBS_RESULT_NOT_INITIALIZED,
    U2A_NMBS_RESULT_RX_QUEUE_FULL,
    U2A_NMBS_RESULT_RX_MODE_MISMATCH
} U2A_NmbsResult;

/*
 * Reads exactly one complete RTU ADU into data and returns its complete length.
 * Returns 0 on timeout and a negative value on driver error. The adapter always
 * passes U2A_NMBS_RTU_MAX_ADU_LENGTH as capacity.
 */
typedef int32_t (*U2A_NmbsDriverReadFrame)(
    uint8_t *data,
    uint16_t capacity,
    int32_t timeout_ms,
    void *driver_arg);

/*
 * Must not return until all bytes have left the UART/RS485 transmitter, or
 * until timeout/error. Returning count means the complete RTU ADU was sent.
 */
typedef int32_t (*U2A_NmbsDriverWrite)(
    const uint8_t *data,
    uint16_t count,
    int32_t timeout_ms,
    void *driver_arg);

/* Flushes bytes/frames still pending in the physical RS485 receive path. */
typedef void (*U2A_NmbsDriverFlushRx)(void *driver_arg);

/* Monotonic millisecond counter. Unsigned wraparound is supported. */
typedef uint32_t (*U2A_NmbsGetTimeMs)(void *driver_arg);

/*
 * Optional wait/yield hook called while nanoMODBUS waits for a complete frame.
 * Bare-metal code may service a watchdog here; an RTOS port may yield/delay.
 */
typedef void (*U2A_NmbsWaitHook)(void *driver_arg);

typedef struct
{
    /* Optional pull mode: the driver hook returns one complete RTU ADU. */
    U2A_NmbsDriverReadFrame driver_read_frame;
    U2A_NmbsDriverWrite driver_write;
    U2A_NmbsDriverFlushRx driver_flush_rx;
    /* Required only for push mode, where driver_read_frame is NULL. */
    U2A_NmbsGetTimeMs get_time_ms;
    U2A_NmbsWaitHook wait_hook;
    void *driver_arg;
} U2A_NmbsPortConfig;

typedef struct
{
    uint32_t rx_frames_accepted;
    uint32_t rx_frames_delivered;
    uint32_t rx_frames_dropped_full;
    uint32_t rx_frames_invalid_length;
    uint32_t rx_short_frame_reads;
    uint32_t rx_flushes;
    uint32_t tx_frames;
    uint32_t tx_errors;
} U2A_NmbsPortStats;

typedef struct
{
    uint16_t length;
    uint8_t data[U2A_NMBS_RTU_MAX_ADU_LENGTH];
} U2A_NmbsRxFrame;

/*
 * One driver callback producer and one nanoMODBUS consumer are supported.
 * Keep this object alive for the lifetime of the nmbs_t using it.
 */
typedef struct
{
    U2A_NmbsPortConfig config;
    volatile uint8_t initialized;
    volatile uint8_t rx_head;
    volatile uint8_t rx_tail;
    uint16_t rx_offset;
    U2A_NmbsRxFrame rx_frames[U2A_NMBS_RX_QUEUE_DEPTH + 1U];
    U2A_NmbsPortStats stats;
} U2A_NmbsPort;

U2A_NmbsResult U2A_NmbsPort_Init(
    U2A_NmbsPort *port,
    const U2A_NmbsPortConfig *config);

/*
 * Push-mode API: call from the existing RS485 "complete frame received"
 * callback when driver_read_frame is NULL.
 * data must contain the entire RTU ADU, including address, function and CRC.
 * The bytes are copied, so the driver may reuse its buffer after return.
 * Do not mix this push API with the driver_read_frame pull mode.
 */
U2A_NmbsResult U2A_NmbsPort_OnRxFrame(
    U2A_NmbsPort *port,
    const uint8_t *data,
    uint16_t length);

/* Builds the nanoMODBUS RTU platform configuration around this port. */
U2A_NmbsResult U2A_NmbsPort_BuildPlatformConf(
    U2A_NmbsPort *port,
    nmbs_platform_conf *platform_conf);

void U2A_NmbsPort_Flush(U2A_NmbsPort *port);

void U2A_NmbsPort_GetStats(
    const U2A_NmbsPort *port,
    U2A_NmbsPortStats *stats);

/* Exported mainly for direct unit testing; normally installed by BuildPlatformConf. */
int32_t U2A_NmbsPort_Read(
    uint8_t *data,
    uint16_t count,
    int32_t timeout_ms,
    void *arg);

int32_t U2A_NmbsPort_Write(
    const uint8_t *data,
    uint16_t count,
    int32_t timeout_ms,
    void *arg);

#ifdef __cplusplus
}
#endif

#endif /* U2A_NMBS_PORT_H */
