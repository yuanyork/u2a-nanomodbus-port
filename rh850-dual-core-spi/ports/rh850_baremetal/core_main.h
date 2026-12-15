#ifndef CORE_MAIN_H
#define CORE_MAIN_H

#include "eeprom.h"

extern volatile EepromResult Core0_EepromResult;
extern volatile EepromResult Core1_EepromResult;

/* Call from the corresponding PE startup code after C runtime initialization. */
void Core0_Main(void);
void Core1_Main(void);

#endif
