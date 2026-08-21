#include "u2a_nmbs_port.h"

/* Replace these declarations with the real U2A RS485/BSP header. */
extern int32_t U2A_Rs485_ReadFrame(
    void *driver_handle,
    uint8_t *data,
    uint16_t capacity,
    int32_t timeout_ms);
extern int32_t U2A_Rs485_WriteBlocking(
    void *driver_handle,
    const uint8_t *data,
    uint16_t length,
    int32_t timeout_ms);
extern void U2A_Rs485_FlushRx(void *driver_handle);
extern uint32_t U2A_SystemGetTimeMs(void);
extern void U2A_SystemWaitHook(void);

static U2A_NmbsPort g_modbus_port;
static nmbs_t g_modbus_client;

static int32_t ModbusDriverReadFrame(
    uint8_t *data,
    uint16_t capacity,
    int32_t timeout_ms,
    void *driver_arg)
{
    return U2A_Rs485_ReadFrame(
        driver_arg,
        data,
        capacity,
        timeout_ms);
}

static int32_t ModbusDriverWrite(
    const uint8_t *data,
    uint16_t count,
    int32_t timeout_ms,
    void *driver_arg)
{
    return U2A_Rs485_WriteBlocking(
        driver_arg,
        data,
        count,
        timeout_ms);
}

static void ModbusDriverFlushRx(void *driver_arg)
{
    U2A_Rs485_FlushRx(driver_arg);
}

static uint32_t ModbusGetTimeMs(void *driver_arg)
{
    (void)driver_arg;
    return U2A_SystemGetTimeMs();
}

static void ModbusWaitHook(void *driver_arg)
{
    (void)driver_arg;
    U2A_SystemWaitHook();
}

nmbs_error U2A_ModbusClient_Init(void *rs485_driver_handle)
{
    U2A_NmbsPortConfig port_config;
    nmbs_platform_conf platform_config;
    U2A_NmbsResult port_result;
    nmbs_error error;

    port_config.driver_read_frame = ModbusDriverReadFrame;
    port_config.driver_write = ModbusDriverWrite;
    port_config.driver_flush_rx = ModbusDriverFlushRx;
    port_config.get_time_ms = ModbusGetTimeMs;
    port_config.wait_hook = ModbusWaitHook;
    port_config.driver_arg = rs485_driver_handle;

    port_result = U2A_NmbsPort_Init(&g_modbus_port, &port_config);
    if (port_result != U2A_NMBS_RESULT_OK) {
        return NMBS_ERROR_INVALID_ARGUMENT;
    }

    port_result = U2A_NmbsPort_BuildPlatformConf(
        &g_modbus_port,
        &platform_config);
    if (port_result != U2A_NMBS_RESULT_OK) {
        return NMBS_ERROR_INVALID_ARGUMENT;
    }

    error = nmbs_client_create(&g_modbus_client, &platform_config);
    if (error != NMBS_ERROR_NONE) {
        return error;
    }

    /* First response byte may take up to 1000 ms; later bytes are already queued. */
    nmbs_set_read_timeout(&g_modbus_client, 1000);
    nmbs_set_byte_timeout(&g_modbus_client, 20);
    return NMBS_ERROR_NONE;
}

nmbs_error U2A_ModbusClient_ReadHoldingRegisters(
    uint8_t server_address,
    uint16_t register_address,
    uint16_t register_count,
    uint16_t *registers)
{
    nmbs_set_destination_rtu_address(&g_modbus_client, server_address);
    return nmbs_read_holding_registers(
        &g_modbus_client,
        register_address,
        register_count,
        registers);
}
