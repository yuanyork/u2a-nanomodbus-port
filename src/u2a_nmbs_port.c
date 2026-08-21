#include "u2a_nmbs_port.h"

#include <string.h>

#define U2A_NMBS_PORT_INITIALIZED (0xA5U)
#define U2A_NMBS_RTU_MIN_ADU_LENGTH (4U)
#define U2A_NMBS_RX_SLOT_COUNT (U2A_NMBS_RX_QUEUE_DEPTH + 1U)

static uint8_t U2A_NmbsPort_NextIndex(uint8_t index)
{
    return (uint8_t)((index + 1U) % U2A_NMBS_RX_SLOT_COUNT);
}

static uint8_t U2A_NmbsPort_HasFrame(const U2A_NmbsPort *port)
{
    return (uint8_t)(port->rx_head != port->rx_tail);
}

static uint8_t U2A_NmbsPort_TimeoutExpired(
    U2A_NmbsPort *port,
    uint32_t start_ms,
    int32_t timeout_ms)
{
    uint32_t elapsed_ms;

    if (timeout_ms < 0) {
        return 0U;
    }

    elapsed_ms = port->config.get_time_ms(port->config.driver_arg) - start_ms;
    return (uint8_t)(elapsed_ms >= (uint32_t)timeout_ms);
}

static void U2A_NmbsPort_NanoFlush(nmbs_t *nmbs, void *arg)
{
    (void)nmbs;
    U2A_NmbsPort_Flush((U2A_NmbsPort *)arg);
}

static int32_t U2A_NmbsPort_LoadDriverFrame(
    U2A_NmbsPort *port,
    int32_t timeout_ms)
{
    U2A_NmbsRxFrame *frame;
    uint8_t head;
    uint8_t next_head;
    int32_t length;

    head = port->rx_head;
    next_head = U2A_NmbsPort_NextIndex(head);
    if (next_head == port->rx_tail) {
        port->stats.rx_frames_dropped_full++;
        return -1;
    }

    frame = &port->rx_frames[head];
    length = port->config.driver_read_frame(
        frame->data,
        U2A_NMBS_RTU_MAX_ADU_LENGTH,
        timeout_ms,
        port->config.driver_arg);

    if (length <= 0) {
        return length;
    }

    if ((length < (int32_t)U2A_NMBS_RTU_MIN_ADU_LENGTH) ||
        (length > (int32_t)U2A_NMBS_RTU_MAX_ADU_LENGTH)) {
        port->stats.rx_frames_invalid_length++;
        return -1;
    }

    frame->length = (uint16_t)length;
    port->rx_head = next_head;
    port->stats.rx_frames_accepted++;
    return length;
}

U2A_NmbsResult U2A_NmbsPort_Init(
    U2A_NmbsPort *port,
    const U2A_NmbsPortConfig *config)
{
    if ((port == NULL) || (config == NULL) ||
        (config->driver_write == NULL) ||
        ((config->driver_read_frame == NULL) &&
         (config->get_time_ms == NULL))) {
        return U2A_NMBS_RESULT_INVALID_PARAM;
    }

    (void)memset(port, 0, sizeof(*port));
    port->config = *config;
    port->initialized = U2A_NMBS_PORT_INITIALIZED;
    return U2A_NMBS_RESULT_OK;
}

U2A_NmbsResult U2A_NmbsPort_OnRxFrame(
    U2A_NmbsPort *port,
    const uint8_t *data,
    uint16_t length)
{
    uint8_t head;
    uint8_t next_head;

    if ((port == NULL) || (port->initialized != U2A_NMBS_PORT_INITIALIZED)) {
        return U2A_NMBS_RESULT_NOT_INITIALIZED;
    }

    if (port->config.driver_read_frame != NULL) {
        return U2A_NMBS_RESULT_RX_MODE_MISMATCH;
    }

    if ((data == NULL) || (length < U2A_NMBS_RTU_MIN_ADU_LENGTH) ||
        (length > U2A_NMBS_RTU_MAX_ADU_LENGTH)) {
        port->stats.rx_frames_invalid_length++;
        return U2A_NMBS_RESULT_INVALID_PARAM;
    }

    head = port->rx_head;
    next_head = U2A_NmbsPort_NextIndex(head);
    if (next_head == port->rx_tail) {
        port->stats.rx_frames_dropped_full++;
        return U2A_NMBS_RESULT_RX_QUEUE_FULL;
    }

    /* Publish rx_head only after the complete ADU has been copied. */
    port->rx_frames[head].length = length;
    (void)memcpy(port->rx_frames[head].data, data, length);
    port->rx_head = next_head;
    port->stats.rx_frames_accepted++;
    return U2A_NMBS_RESULT_OK;
}

U2A_NmbsResult U2A_NmbsPort_BuildPlatformConf(
    U2A_NmbsPort *port,
    nmbs_platform_conf *platform_conf)
{
    if ((port == NULL) || (platform_conf == NULL)) {
        return U2A_NMBS_RESULT_INVALID_PARAM;
    }

    if (port->initialized != U2A_NMBS_PORT_INITIALIZED) {
        return U2A_NMBS_RESULT_NOT_INITIALIZED;
    }

    nmbs_platform_conf_create(platform_conf);
    platform_conf->transport = NMBS_TRANSPORT_RTU;
    platform_conf->read = U2A_NmbsPort_Read;
    platform_conf->write = U2A_NmbsPort_Write;
    platform_conf->flush = U2A_NmbsPort_NanoFlush;
    platform_conf->arg = port;
    return U2A_NMBS_RESULT_OK;
}

void U2A_NmbsPort_Flush(U2A_NmbsPort *port)
{
    if ((port == NULL) || (port->initialized != U2A_NMBS_PORT_INITIALIZED)) {
        return;
    }

    /* Discard the active frame and every frame published before this point. */
    port->rx_tail = port->rx_head;
    port->rx_offset = 0U;
    port->stats.rx_flushes++;

    if (port->config.driver_flush_rx != NULL) {
        port->config.driver_flush_rx(port->config.driver_arg);
    }
}

void U2A_NmbsPort_GetStats(
    const U2A_NmbsPort *port,
    U2A_NmbsPortStats *stats)
{
    if ((port == NULL) || (stats == NULL)) {
        return;
    }

    *stats = port->stats;
}

int32_t U2A_NmbsPort_Read(
    uint8_t *data,
    uint16_t count,
    int32_t timeout_ms,
    void *arg)
{
    U2A_NmbsPort *port = (U2A_NmbsPort *)arg;
    U2A_NmbsRxFrame *frame;
    uint16_t remaining;
    uint16_t copy_length;
    uint32_t start_ms;
    uint8_t short_frame;

    if ((port == NULL) || (port->initialized != U2A_NMBS_PORT_INITIALIZED) ||
        ((data == NULL) && (count != 0U))) {
        return -1;
    }

    if (count == 0U) {
        return 0;
    }

    if ((U2A_NmbsPort_HasFrame(port) == 0U) &&
        (port->config.driver_read_frame != NULL)) {
        int32_t load_result = U2A_NmbsPort_LoadDriverFrame(port, timeout_ms);
        if (load_result <= 0) {
            return load_result;
        }
    }

    start_ms = 0U;
    if (port->config.get_time_ms != NULL) {
        start_ms = port->config.get_time_ms(port->config.driver_arg);
    }
    while (U2A_NmbsPort_HasFrame(port) == 0U) {
        if (timeout_ms == 0) {
            return 0;
        }

        if ((port->config.get_time_ms == NULL) ||
            (U2A_NmbsPort_TimeoutExpired(port, start_ms, timeout_ms) != 0U)) {
            return 0;
        }

        if (port->config.wait_hook != NULL) {
            port->config.wait_hook(port->config.driver_arg);
        }
    }

    frame = &port->rx_frames[port->rx_tail];
    if (port->rx_offset >= frame->length) {
        port->rx_tail = U2A_NmbsPort_NextIndex(port->rx_tail);
        port->rx_offset = 0U;
        return -1;
    }

    remaining = (uint16_t)(frame->length - port->rx_offset);
    copy_length = (count <= remaining) ? count : remaining;
    short_frame = (uint8_t)(copy_length < count);
    (void)memcpy(data, &frame->data[port->rx_offset], copy_length);
    port->rx_offset = (uint16_t)(port->rx_offset + copy_length);

    if (port->rx_offset == frame->length) {
        port->rx_tail = U2A_NmbsPort_NextIndex(port->rx_tail);
        port->rx_offset = 0U;
        if (short_frame != 0U) {
            port->stats.rx_short_frame_reads++;
        } else {
            port->stats.rx_frames_delivered++;
        }
    }

    return (int32_t)copy_length;
}

int32_t U2A_NmbsPort_Write(
    const uint8_t *data,
    uint16_t count,
    int32_t timeout_ms,
    void *arg)
{
    U2A_NmbsPort *port = (U2A_NmbsPort *)arg;
    int32_t result;

    if ((port == NULL) || (port->initialized != U2A_NMBS_PORT_INITIALIZED) ||
        (data == NULL) || (count == 0U) ||
        (count > U2A_NMBS_RTU_MAX_ADU_LENGTH)) {
        return -1;
    }

    result = port->config.driver_write(
        data,
        count,
        timeout_ms,
        port->config.driver_arg);

    if (result == (int32_t)count) {
        port->stats.tx_frames++;
    } else {
        port->stats.tx_errors++;
    }

    return result;
}
