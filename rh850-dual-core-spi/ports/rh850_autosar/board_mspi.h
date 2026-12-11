#ifndef BOARD_MSPI_H
#define BOARD_MSPI_H

#include <stdbool.h>
#include <stdint.h>

/* Implement these bindings with the schematic and the Renesas BSP/MCAL. */
bool BoardMspi_Init(void);  /* One MSPI channel, master, mode 0, 8 bits. */
void BoardMspi_SetCs(uint8_t device, bool active); /* GPIO, active low; flush MMIO. */
uint32_t BoardMspi_NowUs(void);
void BoardMspi_DelayUs(uint32_t minimum_us);
bool BoardMspi_TxReady(void);
bool BoardMspi_RxReady(void);
bool BoardMspi_HasError(void);
bool BoardMspi_IsIdle(void); /* Shift register idle and final SCK edge complete. */
void BoardMspi_Write(uint8_t value);
uint8_t BoardMspi_Read(void);
bool BoardMspi_AbortAndIdle(uint32_t timeout_us); /* Stop clocks, flush and restore. */
void BoardMspi_Fatal(void); /* Request coordinated shutdown/reset. */

bool Rh850Spi_InitHardware(void);

/* Application startup entry point. Run once before either task is enabled. */
bool Rh850Spi_InitBeforeTasks(void);

#endif
