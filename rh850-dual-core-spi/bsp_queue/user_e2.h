#ifndef USER_E2_H
#define USER_E2_H
#include "e2_queue.h"

/* One private instance in each independently linked PE image. */
extern E2Queue UserE2;
bool UserE2_Init(uint32_t (*now_us)(void), uint32_t startup_timeout_us);
#endif
