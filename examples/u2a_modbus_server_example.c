#include "u2a_nmbs_port.h"

#define U2A_MODBUS_SERVER_ADDRESS (1U)
#define U2A_MODBUS_HOLDING_REGISTER_COUNT (128U)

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
static nmbs_t g_modbus_server;
static uint16_t g_holding_registers[U2A_MODBUS_HOLDING_REGISTER_COUNT];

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

static nmbs_error ReadHoldingRegisters(
    uint16_t address,
    uint16_t quantity,
    uint16_t *registers_out,
    uint8_t unit_id,
    void *arg)
{
    uint16_t index;

    (void)unit_id;
    (void)arg;
    if (((uint32_t)address + quantity) >
        U2A_MODBUS_HOLDING_REGISTER_COUNT) {
        return NMBS_EXCEPTION_ILLEGAL_DATA_ADDRESS;
    }

    for (index = 0U; index < quantity; index++) {
        registers_out[index] = g_holding_registers[address + index];
    }
    return NMBS_ERROR_NONE;
}

static nmbs_error WriteMultipleRegisters(
    uint16_t address,
    uint16_t quantity,
    const uint16_t *registers,
    uint8_t unit_id,
    void *arg)
{
    uint16_t index;

    (void)unit_id;
    (void)arg;
    if (((uint32_t)address + quantity) >
        U2A_MODBUS_HOLDING_REGISTER_COUNT) {
        return NMBS_EXCEPTION_ILLEGAL_DATA_ADDRESS;
    }

    for (index = 0U; index < quantity; index++) {
        g_holding_registers[address + index] = registers[index];
    }
    return NMBS_ERROR_NONE;
}

nmbs_error U2A_ModbusServer_Init(void *rs485_driver_handle)
{
    U2A_NmbsPortConfig port_config;
    nmbs_platform_conf platform_config;
    nmbs_callbacks callbacks;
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

    nmbs_callbacks_create(&callbacks);
    callbacks.read_holding_registers = ReadHoldingRegisters;
    callbacks.write_multiple_registers = WriteMultipleRegisters;

    error = nmbs_server_create(
        &g_modbus_server,
        U2A_MODBUS_SERVER_ADDRESS,
        &platform_config,
        &callbacks);
    if (error != NMBS_ERROR_NONE) {
        return error;
    }

    /* A short bounded poll is friendlier to a cooperative U2A main loop. */
    nmbs_set_read_timeout(&g_modbus_server, 10);
    nmbs_set_byte_timeout(&g_modbus_server, 20);
    return NMBS_ERROR_NONE;
}

/* Call repeatedly from the logic-core task/main loop, never from the RX ISR. */
nmbs_error U2A_ModbusServer_Poll(void)
{
    return nmbs_server_poll(&g_modbus_server);
}
