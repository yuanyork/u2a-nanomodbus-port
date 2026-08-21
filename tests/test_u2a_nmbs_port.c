#include "u2a_nmbs_port.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

typedef enum
{
    HARNESS_CLIENT = 0,
    HARNESS_SERVER
} HarnessMode;

typedef struct
{
    U2A_NmbsPort port;
    uint32_t time_ms;
    HarnessMode mode;
    uint8_t last_tx[U2A_NMBS_RTU_MAX_ADU_LENGTH];
    uint16_t last_tx_length;
    uint8_t pending_rx[U2A_NMBS_RTU_MAX_ADU_LENGTH];
    uint16_t pending_rx_length;
} TestHarness;

static uint16_t AppendCrc(uint8_t *adu, uint16_t length)
{
    uint16_t crc = nmbs_crc_calc(adu, length, NULL);

    /* nmbs_crc_calc returns the value in the order expected by put_2(). */
    adu[length++] = (uint8_t)(crc >> 8);
    adu[length++] = (uint8_t)(crc & 0xFFU);
    return length;
}

static int32_t DriverWrite(
    const uint8_t *data,
    uint16_t count,
    int32_t timeout_ms,
    void *driver_arg)
{
    TestHarness *harness = (TestHarness *)driver_arg;

    (void)timeout_ms;
    assert(count <= sizeof(harness->last_tx));
    (void)memcpy(harness->last_tx, data, count);
    harness->last_tx_length = count;

    if (harness->mode == HARNESS_CLIENT) {
        uint8_t response[9];
        uint16_t response_length = 0U;

        assert(count == 8U);
        assert(data[0] == 1U);
        assert(data[1] == 3U);

        response[response_length++] = 1U;
        response[response_length++] = 3U;
        response[response_length++] = 4U;
        response[response_length++] = 0x12U;
        response[response_length++] = 0x34U;
        response[response_length++] = 0xABU;
        response[response_length++] = 0xCDU;
        response_length = AppendCrc(response, response_length);

        (void)memcpy(harness->pending_rx, response, response_length);
        harness->pending_rx_length = response_length;
    }

    return count;
}

static int32_t DriverReadFrame(
    uint8_t *data,
    uint16_t capacity,
    int32_t timeout_ms,
    void *driver_arg)
{
    TestHarness *harness = (TestHarness *)driver_arg;
    uint16_t length = harness->pending_rx_length;

    (void)timeout_ms;
    if (length == 0U) {
        return 0;
    }
    assert(length <= capacity);
    (void)memcpy(data, harness->pending_rx, length);
    harness->pending_rx_length = 0U;
    return length;
}

static void DriverFlushRx(void *driver_arg)
{
    (void)driver_arg;
}

static uint32_t GetTimeMs(void *driver_arg)
{
    TestHarness *harness = (TestHarness *)driver_arg;
    return harness->time_ms;
}

static void WaitHook(void *driver_arg)
{
    TestHarness *harness = (TestHarness *)driver_arg;
    harness->time_ms++;
}

static void HarnessInit(TestHarness *harness, HarnessMode mode)
{
    U2A_NmbsPortConfig config;

    (void)memset(harness, 0, sizeof(*harness));
    harness->mode = mode;

    config.driver_read_frame =
        (mode == HARNESS_CLIENT) ? DriverReadFrame : NULL;
    config.driver_write = DriverWrite;
    config.driver_flush_rx = DriverFlushRx;
    config.get_time_ms = GetTimeMs;
    config.wait_hook = WaitHook;
    config.driver_arg = harness;
    assert(U2A_NmbsPort_Init(&harness->port, &config) ==
           U2A_NMBS_RESULT_OK);
}

static void TestClientCompleteFrameRead(void)
{
    TestHarness harness;
    nmbs_platform_conf platform_config;
    nmbs_t client;
    uint16_t registers[2] = {0U, 0U};
    U2A_NmbsPortStats stats;

    HarnessInit(&harness, HARNESS_CLIENT);
    assert(U2A_NmbsPort_BuildPlatformConf(
               &harness.port,
               &platform_config) == U2A_NMBS_RESULT_OK);
    assert(nmbs_client_create(&client, &platform_config) ==
           NMBS_ERROR_NONE);

    nmbs_set_destination_rtu_address(&client, 1U);
    nmbs_set_read_timeout(&client, 100U);
    nmbs_set_byte_timeout(&client, 10U);
    assert(nmbs_read_holding_registers(&client, 0U, 2U, registers) ==
           NMBS_ERROR_NONE);
    assert(registers[0] == 0x1234U);
    assert(registers[1] == 0xABCDU);

    U2A_NmbsPort_GetStats(&harness.port, &stats);
    assert(stats.tx_frames == 1U);
    assert(stats.rx_frames_accepted == 1U);
    assert(stats.rx_frames_delivered == 1U);
    assert(stats.rx_short_frame_reads == 0U);
}

static nmbs_error ServerReadHoldingRegisters(
    uint16_t address,
    uint16_t quantity,
    uint16_t *registers_out,
    uint8_t unit_id,
    void *arg)
{
    (void)unit_id;
    (void)arg;
    assert(address == 0U);
    assert(quantity == 2U);
    registers_out[0] = 0x4567U;
    registers_out[1] = 0x89ABU;
    return NMBS_ERROR_NONE;
}

static void TestServerCompleteFrameRead(void)
{
    TestHarness harness;
    nmbs_platform_conf platform_config;
    nmbs_callbacks callbacks;
    nmbs_t server;
    uint8_t request[8];
    uint16_t request_length = 0U;

    HarnessInit(&harness, HARNESS_SERVER);
    assert(U2A_NmbsPort_BuildPlatformConf(
               &harness.port,
               &platform_config) == U2A_NMBS_RESULT_OK);

    nmbs_callbacks_create(&callbacks);
    callbacks.read_holding_registers = ServerReadHoldingRegisters;
    assert(nmbs_server_create(&server, 1U, &platform_config, &callbacks) ==
           NMBS_ERROR_NONE);
    nmbs_set_read_timeout(&server, 0);
    nmbs_set_byte_timeout(&server, 10);

    request[request_length++] = 1U;
    request[request_length++] = 3U;
    request[request_length++] = 0U;
    request[request_length++] = 0U;
    request[request_length++] = 0U;
    request[request_length++] = 2U;
    request_length = AppendCrc(request, request_length);

    assert(U2A_NmbsPort_OnRxFrame(
               &harness.port,
               request,
               request_length) == U2A_NMBS_RESULT_OK);
    assert(nmbs_server_poll(&server) == NMBS_ERROR_NONE);
    assert(harness.last_tx_length == 9U);
    assert(harness.last_tx[0] == 1U);
    assert(harness.last_tx[1] == 3U);
    assert(harness.last_tx[2] == 4U);
    assert(harness.last_tx[3] == 0x45U);
    assert(harness.last_tx[4] == 0x67U);
    assert(harness.last_tx[5] == 0x89U);
    assert(harness.last_tx[6] == 0xABU);
}

static void TestQueueFullDoesNotOverwrite(void)
{
    TestHarness harness;
    uint8_t frame[4] = {1U, 3U, 0U, 0U};
    uint8_t index;

    HarnessInit(&harness, HARNESS_SERVER);
    for (index = 0U; index < U2A_NMBS_RX_QUEUE_DEPTH; index++) {
        assert(U2A_NmbsPort_OnRxFrame(
                   &harness.port,
                   frame,
                   sizeof(frame)) == U2A_NMBS_RESULT_OK);
    }
    assert(U2A_NmbsPort_OnRxFrame(
               &harness.port,
               frame,
               sizeof(frame)) == U2A_NMBS_RESULT_RX_QUEUE_FULL);
}

int main(void)
{
    TestClientCompleteFrameRead();
    TestServerCompleteFrameRead();
    TestQueueFullDoesNotOverwrite();
    (void)printf("u2a_nmbs_port tests passed\n");
    return 0;
}
