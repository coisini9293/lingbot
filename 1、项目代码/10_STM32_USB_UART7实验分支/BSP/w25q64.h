#ifndef __W25Q64_H__
#define __W25Q64_H__

#include "main.h"
#include "octospi.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---------------- W25Q64JV 基本参数 ---------------- */
#define W25Q64_PAGE_SIZE             256U
#define W25Q64_SECTOR_SIZE           4096U
#define W25Q64_BLOCK_SIZE_64K        65536U
#define W25Q64_FLASH_SIZE            (8U * 1024U * 1024U)   /* 8 MBytes */

/* 建议预留一小段地址做参数区/角度记录区 */
#define W25Q64_USER_PARAM_BASE       0x007F0000U
#define W25Q64_USER_PARAM_SIZE       0x00010000U            /* 64KB */

/* ---------------- 命令定义 ---------------- */
#define W25Q64_CMD_WRITE_ENABLE      0x06U
#define W25Q64_CMD_WRITE_DISABLE     0x04U
#define W25Q64_CMD_READ_STATUS1      0x05U
#define W25Q64_CMD_READ_STATUS2      0x35U
#define W25Q64_CMD_READ_STATUS3      0x15U
#define W25Q64_CMD_WRITE_STATUS1     0x01U
#define W25Q64_CMD_WRITE_STATUS2     0x31U
#define W25Q64_CMD_WRITE_STATUS3     0x11U
#define W25Q64_CMD_READ_ID           0x9FU
#define W25Q64_CMD_ENABLE_RESET      0x66U
#define W25Q64_CMD_RESET_DEVICE      0x99U
#define W25Q64_CMD_SECTOR_ERASE_4K   0x20U
#define W25Q64_CMD_BLOCK_ERASE_64K   0xD8U
#define W25Q64_CMD_CHIP_ERASE        0xC7U
#define W25Q64_CMD_PAGE_PROGRAM_Q    0x32U
#define W25Q64_CMD_FAST_READ_QOUT    0x6BU

/* Status Register 位 */
#define W25Q64_SR1_BUSY              0x01U
#define W25Q64_SR1_WEL               0x02U
#define W25Q64_SR2_QE                0x02U

typedef enum
{
    W25Q64_OK = 0,
    W25Q64_ERROR,
    W25Q64_TIMEOUT,
    W25Q64_PARAM_ERROR,
    W25Q64_NOT_FOUND
} W25Q64_Status_t;

typedef struct
{
    uint8_t manufacturer_id;
    uint8_t memory_type;
    uint8_t capacity;
} W25Q64_ID_t;

extern OSPI_HandleTypeDef hospi1;

W25Q64_Status_t W25Q64_Init(void);
W25Q64_Status_t W25Q64_Reset(void);
W25Q64_Status_t W25Q64_ReadID(W25Q64_ID_t *id);
W25Q64_Status_t W25Q64_EnableQuadMode(void);
W25Q64_Status_t W25Q64_ReadStatus(uint8_t reg_index, uint8_t *value);
W25Q64_Status_t W25Q64_WaitBusy(uint32_t timeout_ms);

W25Q64_Status_t W25Q64_Read(uint32_t addr, uint8_t *buf, uint32_t len);
W25Q64_Status_t W25Q64_WritePage(uint32_t addr, const uint8_t *buf, uint32_t len);
W25Q64_Status_t W25Q64_WriteBuffer(uint32_t addr, const uint8_t *buf, uint32_t len);
W25Q64_Status_t W25Q64_EraseSector4K(uint32_t addr);
W25Q64_Status_t W25Q64_EraseBlock64K(uint32_t addr);
W25Q64_Status_t W25Q64_ChipErase(void);

#ifdef __cplusplus
}
#endif

#endif
