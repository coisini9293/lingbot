#include "w25q64.h"
#include <string.h>

#define W25Q64_TIMEOUT_DEFAULT_MS    5000U
#define W25Q64_DUMMY_CYCLES_READ     8U

static W25Q64_Status_t W25Q64_WriteEnable(void);
static W25Q64_Status_t W25Q64_SendSimpleCmd(uint8_t instruction);
static W25Q64_Status_t W25Q64_WriteStatus2(uint8_t value);
static W25Q64_Status_t W25Q64_CheckAddrLen(uint32_t addr, uint32_t len);
static HAL_StatusTypeDef W25Q64_CommandCommon(OSPI_RegularCmdTypeDef *cmd);

static HAL_StatusTypeDef W25Q64_CommandCommon(OSPI_RegularCmdTypeDef *cmd)
{
    return HAL_OSPI_Command(&hospi1, cmd, HAL_OSPI_TIMEOUT_DEFAULT_VALUE);
}

static W25Q64_Status_t W25Q64_CheckAddrLen(uint32_t addr, uint32_t len)
{
    if ((len == 0U) || (addr >= W25Q64_FLASH_SIZE) || ((addr + len) > W25Q64_FLASH_SIZE))
    {
        return W25Q64_PARAM_ERROR;
    }
    return W25Q64_OK;
}

static W25Q64_Status_t W25Q64_SendSimpleCmd(uint8_t instruction)
{
    OSPI_RegularCmdTypeDef cmd = {0};

    cmd.OperationType      = HAL_OSPI_OPTYPE_COMMON_CFG;
    cmd.FlashId            = HAL_OSPI_FLASH_ID_1;
    cmd.Instruction        = instruction;
    cmd.InstructionMode    = HAL_OSPI_INSTRUCTION_1_LINE;
    cmd.InstructionSize    = HAL_OSPI_INSTRUCTION_8_BITS;
    cmd.AddressMode        = HAL_OSPI_ADDRESS_NONE;
    cmd.AlternateBytesMode = HAL_OSPI_ALTERNATE_BYTES_NONE;
    cmd.DataMode           = HAL_OSPI_DATA_NONE;
    cmd.DummyCycles        = 0;
    cmd.DQSMode            = HAL_OSPI_DQS_DISABLE;
    cmd.SIOOMode           = HAL_OSPI_SIOO_INST_EVERY_CMD;

    if (W25Q64_CommandCommon(&cmd) != HAL_OK)
    {
        return W25Q64_ERROR;
    }
    return W25Q64_OK;
}

static W25Q64_Status_t W25Q64_WriteEnable(void)
{
    uint8_t sr1 = 0;

    if (W25Q64_SendSimpleCmd(W25Q64_CMD_WRITE_ENABLE) != W25Q64_OK)
    {
        return W25Q64_ERROR;
    }

    if (W25Q64_ReadStatus(1, &sr1) != W25Q64_OK)
    {
        return W25Q64_ERROR;
    }

    if ((sr1 & W25Q64_SR1_WEL) == 0U)
    {
        return W25Q64_ERROR;
    }

    return W25Q64_OK;
}

W25Q64_Status_t W25Q64_Reset(void)
{
    if (W25Q64_SendSimpleCmd(W25Q64_CMD_ENABLE_RESET) != W25Q64_OK)
    {
        return W25Q64_ERROR;
    }

    if (W25Q64_SendSimpleCmd(W25Q64_CMD_RESET_DEVICE) != W25Q64_OK)
    {
        return W25Q64_ERROR;
    }

    HAL_Delay(1);
    return W25Q64_WaitBusy(100);
}

W25Q64_Status_t W25Q64_ReadID(W25Q64_ID_t *id)
{
    OSPI_RegularCmdTypeDef cmd = {0};
    uint8_t rx[3] = {0};

    if (id == NULL)
    {
        return W25Q64_PARAM_ERROR;
    }

    cmd.OperationType      = HAL_OSPI_OPTYPE_COMMON_CFG;
    cmd.FlashId            = HAL_OSPI_FLASH_ID_1;
    cmd.Instruction        = W25Q64_CMD_READ_ID;
    cmd.InstructionMode    = HAL_OSPI_INSTRUCTION_1_LINE;
    cmd.InstructionSize    = HAL_OSPI_INSTRUCTION_8_BITS;
    cmd.AddressMode        = HAL_OSPI_ADDRESS_NONE;
    cmd.AlternateBytesMode = HAL_OSPI_ALTERNATE_BYTES_NONE;
    cmd.DataMode           = HAL_OSPI_DATA_1_LINE;
    cmd.NbData             = 3;
    cmd.DummyCycles        = 0;
    cmd.DQSMode            = HAL_OSPI_DQS_DISABLE;
    cmd.SIOOMode           = HAL_OSPI_SIOO_INST_EVERY_CMD;

    if (W25Q64_CommandCommon(&cmd) != HAL_OK)
    {
        return W25Q64_ERROR;
    }

    if (HAL_OSPI_Receive(&hospi1, rx, HAL_OSPI_TIMEOUT_DEFAULT_VALUE) != HAL_OK)
    {
        return W25Q64_ERROR;
    }

    id->manufacturer_id = rx[0];
    id->memory_type     = rx[1];
    id->capacity        = rx[2];

    return W25Q64_OK;
}

W25Q64_Status_t W25Q64_ReadStatus(uint8_t reg_index, uint8_t *value)
{
    OSPI_RegularCmdTypeDef cmd = {0};
    uint8_t instruction = 0;

    if (value == NULL)
    {
        return W25Q64_PARAM_ERROR;
    }

    switch (reg_index)
    {
        case 1: instruction = W25Q64_CMD_READ_STATUS1; break;
        case 2: instruction = W25Q64_CMD_READ_STATUS2; break;
        case 3: instruction = W25Q64_CMD_READ_STATUS3; break;
        default: return W25Q64_PARAM_ERROR;
    }

    cmd.OperationType      = HAL_OSPI_OPTYPE_COMMON_CFG;
    cmd.FlashId            = HAL_OSPI_FLASH_ID_1;
    cmd.Instruction        = instruction;
    cmd.InstructionMode    = HAL_OSPI_INSTRUCTION_1_LINE;
    cmd.InstructionSize    = HAL_OSPI_INSTRUCTION_8_BITS;
    cmd.AddressMode        = HAL_OSPI_ADDRESS_NONE;
    cmd.AlternateBytesMode = HAL_OSPI_ALTERNATE_BYTES_NONE;
    cmd.DataMode           = HAL_OSPI_DATA_1_LINE;
    cmd.NbData             = 1;
    cmd.DummyCycles        = 0;
    cmd.DQSMode            = HAL_OSPI_DQS_DISABLE;
    cmd.SIOOMode           = HAL_OSPI_SIOO_INST_EVERY_CMD;

    if (W25Q64_CommandCommon(&cmd) != HAL_OK)
    {
        return W25Q64_ERROR;
    }

    if (HAL_OSPI_Receive(&hospi1, value, HAL_OSPI_TIMEOUT_DEFAULT_VALUE) != HAL_OK)
    {
        return W25Q64_ERROR;
    }

    return W25Q64_OK;
}

static W25Q64_Status_t W25Q64_WriteStatus2(uint8_t value)
{
    OSPI_RegularCmdTypeDef cmd = {0};

    if (W25Q64_WriteEnable() != W25Q64_OK)
    {
        return W25Q64_ERROR;
    }

    cmd.OperationType      = HAL_OSPI_OPTYPE_COMMON_CFG;
    cmd.FlashId            = HAL_OSPI_FLASH_ID_1;
    cmd.Instruction        = W25Q64_CMD_WRITE_STATUS2;
    cmd.InstructionMode    = HAL_OSPI_INSTRUCTION_1_LINE;
    cmd.InstructionSize    = HAL_OSPI_INSTRUCTION_8_BITS;
    cmd.AddressMode        = HAL_OSPI_ADDRESS_NONE;
    cmd.AlternateBytesMode = HAL_OSPI_ALTERNATE_BYTES_NONE;
    cmd.DataMode           = HAL_OSPI_DATA_1_LINE;
    cmd.NbData             = 1;
    cmd.DummyCycles        = 0;
    cmd.DQSMode            = HAL_OSPI_DQS_DISABLE;
    cmd.SIOOMode           = HAL_OSPI_SIOO_INST_EVERY_CMD;

    if (W25Q64_CommandCommon(&cmd) != HAL_OK)
    {
        return W25Q64_ERROR;
    }

    if (HAL_OSPI_Transmit(&hospi1, &value, HAL_OSPI_TIMEOUT_DEFAULT_VALUE) != HAL_OK)
    {
        return W25Q64_ERROR;
    }

    return W25Q64_WaitBusy(W25Q64_TIMEOUT_DEFAULT_MS);
}

W25Q64_Status_t W25Q64_EnableQuadMode(void)
{
    uint8_t sr2 = 0;

    if (W25Q64_ReadStatus(2, &sr2) != W25Q64_OK)
    {
        return W25Q64_ERROR;
    }

    if ((sr2 & W25Q64_SR2_QE) != 0U)
    {
        return W25Q64_OK;
    }

    sr2 |= W25Q64_SR2_QE;
    return W25Q64_WriteStatus2(sr2);
}

W25Q64_Status_t W25Q64_WaitBusy(uint32_t timeout_ms)
{
    uint8_t sr1 = 0;
    uint32_t tick_start = HAL_GetTick();

    do
    {
        if (W25Q64_ReadStatus(1, &sr1) != W25Q64_OK)
        {
            return W25Q64_ERROR;
        }

        if ((sr1 & W25Q64_SR1_BUSY) == 0U)
        {
            return W25Q64_OK;
        }
    }
    while ((HAL_GetTick() - tick_start) < timeout_ms);

    return W25Q64_TIMEOUT;
}

W25Q64_Status_t W25Q64_Init(void)
{
    W25Q64_ID_t id;

    if (W25Q64_Reset() != W25Q64_OK)
    {
        return W25Q64_ERROR;
    }

    if (W25Q64_ReadID(&id) != W25Q64_OK)
    {
        return W25Q64_ERROR;
    }

    /* W25Q64JV 常见 JEDEC ID: EF 40 17 */
    if ((id.manufacturer_id != 0xEFU) || (id.capacity != 0x17U))
    {
        return W25Q64_NOT_FOUND;
    }

    if (W25Q64_EnableQuadMode() != W25Q64_OK)
    {
        return W25Q64_ERROR;
    }

    return W25Q64_OK;
}

W25Q64_Status_t W25Q64_Read(uint32_t addr, uint8_t *buf, uint32_t len)
{
    OSPI_RegularCmdTypeDef cmd = {0};

    if ((buf == NULL) || (W25Q64_CheckAddrLen(addr, len) != W25Q64_OK))
    {
        return W25Q64_PARAM_ERROR;
    }

    cmd.OperationType      = HAL_OSPI_OPTYPE_COMMON_CFG;
    cmd.FlashId            = HAL_OSPI_FLASH_ID_1;
    cmd.Instruction        = W25Q64_CMD_FAST_READ_QOUT;
    cmd.InstructionMode    = HAL_OSPI_INSTRUCTION_1_LINE;
    cmd.InstructionSize    = HAL_OSPI_INSTRUCTION_8_BITS;
    cmd.Address            = addr;
    cmd.AddressMode        = HAL_OSPI_ADDRESS_1_LINE;
    cmd.AddressSize        = HAL_OSPI_ADDRESS_24_BITS;
    cmd.AlternateBytesMode = HAL_OSPI_ALTERNATE_BYTES_NONE;
    cmd.DataMode           = HAL_OSPI_DATA_4_LINES;
    cmd.NbData             = len;
    cmd.DummyCycles        = W25Q64_DUMMY_CYCLES_READ;
    cmd.DQSMode            = HAL_OSPI_DQS_DISABLE;
    cmd.SIOOMode           = HAL_OSPI_SIOO_INST_EVERY_CMD;

    if (W25Q64_CommandCommon(&cmd) != HAL_OK)
    {
        return W25Q64_ERROR;
    }

    if (HAL_OSPI_Receive(&hospi1, buf, HAL_OSPI_TIMEOUT_DEFAULT_VALUE) != HAL_OK)
    {
        return W25Q64_ERROR;
    }

    return W25Q64_OK;
}

W25Q64_Status_t W25Q64_WritePage(uint32_t addr, const uint8_t *buf, uint32_t len)
{
    OSPI_RegularCmdTypeDef cmd = {0};
    uint32_t page_remain;

    if ((buf == NULL) || (len == 0U) || (W25Q64_CheckAddrLen(addr, len) != W25Q64_OK))
    {
        return W25Q64_PARAM_ERROR;
    }

    page_remain = W25Q64_PAGE_SIZE - (addr % W25Q64_PAGE_SIZE);
    if (len > page_remain)
    {
        return W25Q64_PARAM_ERROR;
    }

    if (W25Q64_WriteEnable() != W25Q64_OK)
    {
        return W25Q64_ERROR;
    }

    cmd.OperationType      = HAL_OSPI_OPTYPE_COMMON_CFG;
    cmd.FlashId            = HAL_OSPI_FLASH_ID_1;
    cmd.Instruction        = W25Q64_CMD_PAGE_PROGRAM_Q;
    cmd.InstructionMode    = HAL_OSPI_INSTRUCTION_1_LINE;
    cmd.InstructionSize    = HAL_OSPI_INSTRUCTION_8_BITS;
    cmd.Address            = addr;
    cmd.AddressMode        = HAL_OSPI_ADDRESS_1_LINE;
    cmd.AddressSize        = HAL_OSPI_ADDRESS_24_BITS;
    cmd.AlternateBytesMode = HAL_OSPI_ALTERNATE_BYTES_NONE;
    cmd.DataMode           = HAL_OSPI_DATA_4_LINES;
    cmd.NbData             = len;
    cmd.DummyCycles        = 0;
    cmd.DQSMode            = HAL_OSPI_DQS_DISABLE;
    cmd.SIOOMode           = HAL_OSPI_SIOO_INST_EVERY_CMD;

    if (W25Q64_CommandCommon(&cmd) != HAL_OK)
    {
        return W25Q64_ERROR;
    }

    if (HAL_OSPI_Transmit(&hospi1, (uint8_t *)buf, HAL_OSPI_TIMEOUT_DEFAULT_VALUE) != HAL_OK)
    {
        return W25Q64_ERROR;
    }

    return W25Q64_WaitBusy(W25Q64_TIMEOUT_DEFAULT_MS);
}

W25Q64_Status_t W25Q64_WriteBuffer(uint32_t addr, const uint8_t *buf, uint32_t len)
{
    uint32_t cur_addr = addr;
    uint32_t remain = len;
    uint32_t chunk;

    if ((buf == NULL) || (len == 0U) || (W25Q64_CheckAddrLen(addr, len) != W25Q64_OK))
    {
        return W25Q64_PARAM_ERROR;
    }

    while (remain > 0U)
    {
        chunk = W25Q64_PAGE_SIZE - (cur_addr % W25Q64_PAGE_SIZE);
        if (chunk > remain)
        {
            chunk = remain;
        }

        if (W25Q64_WritePage(cur_addr, buf, chunk) != W25Q64_OK)
        {
            return W25Q64_ERROR;
        }

        cur_addr += chunk;
        buf      += chunk;
        remain   -= chunk;
    }

    return W25Q64_OK;
}

W25Q64_Status_t W25Q64_EraseSector4K(uint32_t addr)
{
    OSPI_RegularCmdTypeDef cmd = {0};

    if (addr >= W25Q64_FLASH_SIZE)
    {
        return W25Q64_PARAM_ERROR;
    }

    if (W25Q64_WriteEnable() != W25Q64_OK)
    {
        return W25Q64_ERROR;
    }

    cmd.OperationType      = HAL_OSPI_OPTYPE_COMMON_CFG;
    cmd.FlashId            = HAL_OSPI_FLASH_ID_1;
    cmd.Instruction        = W25Q64_CMD_SECTOR_ERASE_4K;
    cmd.InstructionMode    = HAL_OSPI_INSTRUCTION_1_LINE;
    cmd.InstructionSize    = HAL_OSPI_INSTRUCTION_8_BITS;
    cmd.Address            = addr;
    cmd.AddressMode        = HAL_OSPI_ADDRESS_1_LINE;
    cmd.AddressSize        = HAL_OSPI_ADDRESS_24_BITS;
    cmd.AlternateBytesMode = HAL_OSPI_ALTERNATE_BYTES_NONE;
    cmd.DataMode           = HAL_OSPI_DATA_NONE;
    cmd.DummyCycles        = 0;
    cmd.DQSMode            = HAL_OSPI_DQS_DISABLE;
    cmd.SIOOMode           = HAL_OSPI_SIOO_INST_EVERY_CMD;

    if (W25Q64_CommandCommon(&cmd) != HAL_OK)
    {
        return W25Q64_ERROR;
    }

    return W25Q64_WaitBusy(W25Q64_TIMEOUT_DEFAULT_MS);
}

W25Q64_Status_t W25Q64_EraseBlock64K(uint32_t addr)
{
    OSPI_RegularCmdTypeDef cmd = {0};

    if (addr >= W25Q64_FLASH_SIZE)
    {
        return W25Q64_PARAM_ERROR;
    }

    if (W25Q64_WriteEnable() != W25Q64_OK)
    {
        return W25Q64_ERROR;
    }

    cmd.OperationType      = HAL_OSPI_OPTYPE_COMMON_CFG;
    cmd.FlashId            = HAL_OSPI_FLASH_ID_1;
    cmd.Instruction        = W25Q64_CMD_BLOCK_ERASE_64K;
    cmd.InstructionMode    = HAL_OSPI_INSTRUCTION_1_LINE;
    cmd.InstructionSize    = HAL_OSPI_INSTRUCTION_8_BITS;
    cmd.Address            = addr;
    cmd.AddressMode        = HAL_OSPI_ADDRESS_1_LINE;
    cmd.AddressSize        = HAL_OSPI_ADDRESS_24_BITS;
    cmd.AlternateBytesMode = HAL_OSPI_ALTERNATE_BYTES_NONE;
    cmd.DataMode           = HAL_OSPI_DATA_NONE;
    cmd.DummyCycles        = 0;
    cmd.DQSMode            = HAL_OSPI_DQS_DISABLE;
    cmd.SIOOMode           = HAL_OSPI_SIOO_INST_EVERY_CMD;

    if (W25Q64_CommandCommon(&cmd) != HAL_OK)
    {
        return W25Q64_ERROR;
    }

    return W25Q64_WaitBusy(10000U);
}

W25Q64_Status_t W25Q64_ChipErase(void)
{
    if (W25Q64_WriteEnable() != W25Q64_OK)
    {
        return W25Q64_ERROR;
    }

    if (W25Q64_SendSimpleCmd(W25Q64_CMD_CHIP_ERASE) != W25Q64_OK)
    {
        return W25Q64_ERROR;
    }

    return W25Q64_WaitBusy(120000U);
}
