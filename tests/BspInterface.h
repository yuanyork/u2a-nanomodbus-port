#include <stdint.h>
int BspE2WriteDataBytes(uint32_t address, uint8_t *data, uint32_t length, uint8_t chip);
int BspE2ReadDataBytes(uint32_t address, uint8_t *data, uint32_t length, uint8_t chip);
