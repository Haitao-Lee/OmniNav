#pragma once

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif
void ComModel_Reset(void);
void ComModel_Advance(uint32_t ms);
void ComModel_BlockTx(int blocked);
void ComModel_Push(const uint8_t *bytes, size_t size);
size_t ComModel_Read(uint8_t *bytes, size_t capacity);
uint32_t ComModel_Segment(uint32_t index, uint32_t field);
#ifdef __cplusplus
}
#endif
