#include "angle_store.h"
#include <string.h>
#include <math.h>

#define ANGLE_RECORD_SIZE        ((uint32_t)sizeof(AngleStore_Record_t))
#define ANGLE_RECORD_NUM         (ANGLE_STORE_AREA_SIZE / ANGLE_RECORD_SIZE)
#define ANGLE_PI                 3.1415926f
#define ANGLE_TWO_PI             6.2831852f

static uint32_t AngleStore_CalcCRC(const AngleStore_Record_t *rec)
{
    uint32_t crc = 0;
    const uint8_t *p = (const uint8_t *)rec;
    uint32_t i;

    for (i = 0; i < (sizeof(AngleStore_Record_t) - 4U); i++)
    {
        crc += p[i];
        crc ^= (crc << 3);
        crc ^= (crc >> 5);
    }
    return crc;
}

static uint8_t AngleStore_IsValid(const AngleStore_Record_t *rec)
{
    if (rec->magic != ANGLE_STORE_MAGIC)
    {
        return 0;
    }

    if (AngleStore_CalcCRC(rec) != rec->crc)
    {
        return 0;
    }

    if ((rec->total_angle < 0.0f) || (rec->total_angle > ANGLE_STORE_MAX_ANGLE))
    {
        return 0;
    }

    return 1;
}

uint8_t AngleStore_Init(void)
{
    if (W25Q64_Init() != W25Q64_OK)
    {
        return 0;
    }
    return 1;
}

uint8_t AngleStore_ReadLatest(float *total_angle)
{
    AngleStore_Record_t rec;
    AngleStore_Record_t rec_latest;
    uint32_t i;
    uint32_t addr;
    uint8_t found = 0;

    if (total_angle == NULL)
    {
        return 0;
    }

    memset(&rec_latest, 0, sizeof(rec_latest));

    for (i = 0; i < ANGLE_RECORD_NUM; i++)
    {
        addr = ANGLE_STORE_BASE_ADDR + i * ANGLE_RECORD_SIZE;
        if (W25Q64_Read(addr, (uint8_t *)&rec, sizeof(rec)) != W25Q64_OK)
        {
            return 0;
        }

        if (AngleStore_IsValid(&rec))
        {
            if ((found == 0U) || (rec.seq > rec_latest.seq))
            {
                rec_latest = rec;
                found = 1;
            }
        }
    }

    if (found == 0U)
    {
        return 0;
    }

    *total_angle = rec_latest.total_angle;
    return 1;
}

uint8_t AngleStore_Save(float total_angle)
{
    AngleStore_Record_t rec;
    AngleStore_Record_t rec_old;
    uint32_t i;
    uint32_t addr;
    uint32_t next_seq = 1;
    uint32_t free_addr = 0xFFFFFFFFUL;

    if ((total_angle < 0.0f) || (total_angle > ANGLE_STORE_MAX_ANGLE))
    {
        return 0;
    }

    for (i = 0; i < ANGLE_RECORD_NUM; i++)
    {
        addr = ANGLE_STORE_BASE_ADDR + i * ANGLE_RECORD_SIZE;
        if (W25Q64_Read(addr, (uint8_t *)&rec_old, sizeof(rec_old)) != W25Q64_OK)
        {
            return 0;
        }

        if (rec_old.magic == 0xFFFFFFFFUL)
        {
            if (free_addr == 0xFFFFFFFFUL)
            {
                free_addr = addr;
            }
            break;
        }

        if (AngleStore_IsValid(&rec_old))
        {
            if (rec_old.seq >= next_seq)
            {
                next_seq = rec_old.seq + 1U;
            }
        }
    }

    if (free_addr == 0xFFFFFFFFUL)
    {
        if (W25Q64_EraseBlock64K(ANGLE_STORE_BASE_ADDR) != W25Q64_OK)
        {
            return 0;
        }
        free_addr = ANGLE_STORE_BASE_ADDR;
        next_seq = 1;
    }

    rec.magic = ANGLE_STORE_MAGIC;
    rec.seq = next_seq;
    rec.total_angle = total_angle;
    rec.crc = AngleStore_CalcCRC(&rec);

    if (W25Q64_WriteBuffer(free_addr, (uint8_t *)&rec, sizeof(rec)) != W25Q64_OK)
    {
        return 0;
    }

    return 1;
}

float AngleStore_RestoreTotal(float raw_now, float saved_total)
{
    int k;
    float candidate;
    float best_angle = raw_now;
    float best_err = fabsf(raw_now - saved_total);
    float err;

    for (k = -10; k <= 10; k++)
    {
        candidate = raw_now + ((float)k * ANGLE_TWO_PI);
        err = fabsf(candidate - saved_total);
        if (err < best_err)
        {
            best_err = err;
            best_angle = candidate;
        }
    }

    if (best_angle < 0.0f)
    {
        best_angle = 0.0f;
    }
    if (best_angle > ANGLE_STORE_MAX_ANGLE)
    {
        best_angle = ANGLE_STORE_MAX_ANGLE;
    }

    return best_angle;
}
