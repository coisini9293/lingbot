#ifndef __ANGLE_STORE_H__
#define __ANGLE_STORE_H__

#include "w25q64.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ANGLE_STORE_MAGIC         0xA55A3CC3UL
#define ANGLE_STORE_MAX_ANGLE     22.0f
#define ANGLE_STORE_BASE_ADDR     W25Q64_USER_PARAM_BASE
#define ANGLE_STORE_AREA_SIZE     W25Q64_USER_PARAM_SIZE

typedef struct
{
    uint32_t magic;
    uint32_t seq;
    float    total_angle;
    uint32_t crc;
} AngleStore_Record_t;

uint8_t AngleStore_Init(void);
uint8_t AngleStore_Save(float total_angle);
uint8_t AngleStore_ReadLatest(float *total_angle);
float   AngleStore_RestoreTotal(float raw_now, float saved_total);

#ifdef __cplusplus
}
#endif

#endif
