# nanoMODBUS U2A complete-frame adapter

This first version connects nanoMODBUS to an RS485 driver that returns one
complete Modbus RTU ADU at a time.

## Data flow

```text
RS485 driver hook
    -> returns one complete RTU frame to driver_read_frame()
    -> adapter keeps the complete frame in its internal staging slot
    -> nanoMODBUS read() consumes that frame in several smaller reads
```

The driver callback must provide the complete wire ADU, including:

```text
[server address][function][payload...][CRC low][CRC high]
```

This staging is required because nanoMODBUS initially asks `read()` for one
byte. Returning the complete frame directly to that one-byte buffer would
overflow it, and a return value greater than the requested count is treated as
a transport error.

## Files to add to the U2A build

```text
third_party/nanomodbus/nanomodbus.c
src/u2a_nmbs_port.c
```

Include paths:

```text
third_party/nanomodbus
include
```

Both nanoMODBUS and this adapter require C99.

## Host-side verification

```sh
cmake -S . -B build
cmake --build build
ctest --test-dir build --output-on-failure
```

## Driver requirements

The application supplies these hooks through `U2A_NmbsPortConfig`:

- `driver_read_frame`: receives one complete ADU and returns its complete
  length, `0` on timeout, or a negative value on error.
- `driver_write`: sends one complete ADU and returns only after the last stop
  bit has left the transmitter (or after timeout/error).
- `driver_flush_rx`: optional; drops stale bytes/frames in the physical driver.
- `get_time_ms` and `wait_hook`: needed by the alternative asynchronous push
  mode described below; optional when `driver_read_frame` handles its timeout.

If the driver is asynchronous instead, leave `driver_read_frame` as `NULL` and
call `U2A_NmbsPort_OnRxFrame()` with each complete ADU. In that push mode the
adapter supports one RX producer and one nanoMODBUS consumer. Do not mix pull
and push modes. The default queue holds two complete ADUs; override
`U2A_NMBS_RX_QUEUE_DEPTH` at compile time if needed.

## Client integration

Use `examples/u2a_modbus_client_example.c` as the initial master/client entry
point. Map `U2A_Rs485_ReadFrame()` to the existing complete-frame hook, then
call `U2A_ModbusClient_ReadHoldingRegisters()` from one task only.

## Server integration

Use `examples/u2a_modbus_server_example.c` as the initial slave/server entry
point. Map `U2A_Rs485_ReadFrame()` to the existing complete-frame hook and call
`U2A_ModbusServer_Poll()` repeatedly outside interrupt context.

## Important integration constraints

- One `nmbs_t` instance must have one owner task; serialize client calls.
- In pull mode the driver must respect the supplied capacity (256 bytes).
- In push mode the RX callback buffer may be reused immediately after return.
- A queue-full return means the new frame was dropped; expose the adapter stats
  during bring-up.
- The driver's frame-boundary detection remains responsible for RTU T3.5.
- `driver_write` owns RS485 DE/RE switching and true transmission-complete wait.
- The first version uses millisecond nanoMODBUS timeouts because the driver has
  already converted the byte stream into complete frames.
