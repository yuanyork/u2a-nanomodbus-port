#define E2_LOCAL_CHIP (E2_PE + 1)
#define E2_CAPACITY 512U
#define E2_PAGE_SIZE 64U
#define E2_CHUNK_LIMIT 64U
#define E2_LOCK_WAIT_US 50000U
#define E2_MAP_RESULT(call) (((call) == 0) ? BSP_OK_IDLE : BSP_UNSAFE)
