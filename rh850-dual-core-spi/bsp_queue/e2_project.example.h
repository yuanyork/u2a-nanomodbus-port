/* Copy to e2_project.h in each firmware project. Check all values against BSP. */
#define E2_PE             0
#define E2_LOCAL_CHIP     0U
#define E2_CAPACITY       32768U
#define E2_PAGE_SIZE      64U
#define E2_CHUNK_LIMIT    64U
#define E2_LOCK_WAIT_US   50000U

/* Example only: zero means success with CS high and idle hardware.
 * Evaluate the BSP call once. Unknown failures quarantine the bus. */
#define E2_MAP_RESULT(call) (((call) == 0U) ? BSP_OK_IDLE : BSP_UNSAFE)
