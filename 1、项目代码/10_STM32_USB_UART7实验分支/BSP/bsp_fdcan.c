#include "bsp_fdcan.h"
#include "bsp_motor.h"
#include "CHASSIS_TASK.H"

static uint32_t fdcan_len_to_dlc(uint32_t len);
static uint8_t fdcan_dlc_to_len(uint32_t dlc);

static uint32_t fdcan_len_to_dlc(uint32_t len)
{
	switch (len)
	{
		case 0: return FDCAN_DLC_BYTES_0;
		case 1: return FDCAN_DLC_BYTES_1;
		case 2: return FDCAN_DLC_BYTES_2;
		case 3: return FDCAN_DLC_BYTES_3;
		case 4: return FDCAN_DLC_BYTES_4;
		case 5: return FDCAN_DLC_BYTES_5;
		case 6: return FDCAN_DLC_BYTES_6;
		case 7: return FDCAN_DLC_BYTES_7;
		case 8: return FDCAN_DLC_BYTES_8;
		default: return 0xFFFFFFFFU;
	}
}

static uint8_t fdcan_dlc_to_len(uint32_t dlc)
{
	switch (dlc)
	{
		case FDCAN_DLC_BYTES_0: return 0;
		case FDCAN_DLC_BYTES_1: return 1;
		case FDCAN_DLC_BYTES_2: return 2;
		case FDCAN_DLC_BYTES_3: return 3;
		case FDCAN_DLC_BYTES_4: return 4;
		case FDCAN_DLC_BYTES_5: return 5;
		case FDCAN_DLC_BYTES_6: return 6;
		case FDCAN_DLC_BYTES_7: return 7;
		case FDCAN_DLC_BYTES_8: return 8;
		default: return 0;
	}
}
/**
************************************************************************
* @brief:      	bsp_can_init(void)
* @param:       void
* @retval:     	void
* @details:    	CAN 使能
************************************************************************
**/
void bsp_can_init(void)
{
	can_filter_init();
	HAL_FDCAN_Start(&hfdcan1);                               //开启FDCAN
	HAL_FDCAN_Start(&hfdcan2);
//	HAL_FDCAN_Start(&hfdcan3);
	HAL_FDCAN_ActivateNotification(&hfdcan1, FDCAN_IT_RX_FIFO0_NEW_MESSAGE, 0);
	HAL_FDCAN_ActivateNotification(&hfdcan2, FDCAN_IT_RX_FIFO0_NEW_MESSAGE, 0);
//	HAL_FDCAN_ActivateNotification(&hfdcan3, FDCAN_IT_RX_FIFO0_NEW_MESSAGE, 0);
}
/**
************************************************************************
* @brief:      	can_filter_init(void)
* @param:       void
* @retval:     	void
* @details:    	CAN滤波器初始化
************************************************************************
**/
void can_filter_init(void)
{
	FDCAN_FilterTypeDef fdcan_filter = {0};
	
	fdcan_filter.IdType = FDCAN_STANDARD_ID;                       //标准ID
	fdcan_filter.FilterIndex = 0;                                  //滤波器索引                   
	fdcan_filter.FilterType = FDCAN_FILTER_RANGE;
	fdcan_filter.FilterConfig = FDCAN_FILTER_TO_RXFIFO0;           //过滤器0关联到FIFO0  
	fdcan_filter.FilterID1 = ARM_MOTOR_MASTER_ID_BASE;
	fdcan_filter.FilterID2 = ARM_MOTOR_MASTER_ID_BASE + ARM_PER_CAN_MOTOR_NUM - 1U;

	HAL_FDCAN_ConfigFilter(&hfdcan1, &fdcan_filter);
	//拒绝接收匹配不成功的标准ID和扩展ID,不接受远程帧
	HAL_FDCAN_ConfigGlobalFilter(&hfdcan1, FDCAN_REJECT, FDCAN_REJECT, FDCAN_REJECT_REMOTE, FDCAN_REJECT_REMOTE);
	HAL_FDCAN_ConfigFifoWatermark(&hfdcan1, FDCAN_CFG_RX_FIFO0, 1);
	HAL_FDCAN_ConfigFilter(&hfdcan2, &fdcan_filter);
	HAL_FDCAN_ConfigGlobalFilter(&hfdcan2, FDCAN_REJECT, FDCAN_REJECT, FDCAN_REJECT_REMOTE, FDCAN_REJECT_REMOTE);
	HAL_FDCAN_ConfigFifoWatermark(&hfdcan2, FDCAN_CFG_RX_FIFO0, 1);
//	HAL_FDCAN_ConfigFifoWatermark(&hfdcan1, FDCAN_CFG_RX_FIFO1, 1);
//	HAL_FDCAN_ActivateNotification(&hfdcan1, FDCAN_IT_TX_COMPLETE, FDCAN_TX_BUFFER0);
}
/**
************************************************************************
* @brief:      	fdcanx_send_data(FDCAN_HandleTypeDef *hfdcan, uint16_t id, uint8_t *data, uint32_t len)
* @param:       hfdcan：FDCAN句柄
* @param:       id：CAN设备ID
* @param:       data：发送的数据
* @param:       len：发送的数据长度
* @retval:     	void
* @details:    	发送数据
************************************************************************
**/
uint8_t fdcanx_send_data(hcan_t *hfdcan, uint16_t id, uint8_t *data, uint32_t len)
{
    FDCAN_TxHeaderTypeDef pTxHeader = {0};
    uint32_t dlc;

    if ((hfdcan == 0) || ((data == 0) && (len > 0U)))
        return 1;

    dlc = fdcan_len_to_dlc(len);
    if (dlc == 0xFFFFFFFFU)
        return 1;

    pTxHeader.Identifier = id;
    pTxHeader.IdType = FDCAN_STANDARD_ID;
    pTxHeader.TxFrameType = FDCAN_DATA_FRAME;
    pTxHeader.DataLength = dlc;
    pTxHeader.ErrorStateIndicator = FDCAN_ESI_ACTIVE;
    pTxHeader.BitRateSwitch = FDCAN_BRS_OFF;
    pTxHeader.FDFormat = FDCAN_CLASSIC_CAN;
    pTxHeader.TxEventFifoControl = FDCAN_NO_TX_EVENTS;
    pTxHeader.MessageMarker = 0;

    if (HAL_FDCAN_AddMessageToTxFifoQ(hfdcan, &pTxHeader, data) != HAL_OK)
        return 1;
    return 0;
}
/**
************************************************************************
* @brief:      	fdcanx_receive(FDCAN_HandleTypeDef *hfdcan, uint8_t *buf)
* @param:       hfdcan：FDCAN句柄
* @param:       buf：接收数据缓存
* @retval:     	接收的数据长度
* @details:    	接收数据
************************************************************************
**/
uint8_t fdcanx_receive(hcan_t *hfdcan, uint16_t *rec_id, uint8_t *buf)
{	
	FDCAN_RxHeaderTypeDef pRxHeader;
	uint8_t len;
	
	if(HAL_FDCAN_GetRxMessage(hfdcan,FDCAN_RX_FIFO0, &pRxHeader, buf)==HAL_OK)
	{
		*rec_id = pRxHeader.Identifier;
		len = fdcan_dlc_to_len(pRxHeader.DataLength);
		return len;//接收数据
	}
	return 0;	
}



uint8_t rx_data1[8] = {0};
uint16_t rec_id1;
void fdcan1_rx_callback(void)
{
	fdcanx_receive(&hfdcan1, &rec_id1, rx_data1);
}
uint8_t rx_data2[8] = {0};
uint16_t rec_id2;
void fdcan2_rx_callback(void)
{
	fdcanx_receive(&hfdcan2, &rec_id2, rx_data2);
}

static void fdcan_update_arm_feedback(FDCAN_HandleTypeDef *hfdcan, uint16_t identifier, uint8_t *data)
{
	uint8_t local_idx;
	uint8_t arm_idx;

	if ((data == NULL) ||
		(identifier < ARM_MOTOR_MASTER_ID_BASE) ||
		(identifier >= (ARM_MOTOR_MASTER_ID_BASE + ARM_PER_CAN_MOTOR_NUM)))
	{
		return;
	}

	local_idx = (uint8_t)(identifier - ARM_MOTOR_MASTER_ID_BASE);
	if ((data[0] & 0x0FU) != (uint8_t)(ARM_MOTOR_CAN_ID_BASE + local_idx))
	{
		return;
	}
	if (hfdcan == &hfdcan1)
	{
		arm_idx = (uint8_t)(ARM_CAN1_BASE_INDEX + local_idx);
	}
	else if (hfdcan == &hfdcan2)
	{
		arm_idx = (uint8_t)(ARM_CAN2_BASE_INDEX + local_idx);
	}
	else
	{
		return;
	}

	motor_info_updata(&chassis_move.arm_motor[arm_idx], data);
	arm_motor_feedback_tick[arm_idx] = HAL_GetTick();
	arm_motor_feedback_ready[arm_idx] = 1U;
}

void HAL_FDCAN_RxFifo0Callback(FDCAN_HandleTypeDef *hfdcan, uint32_t RxFifo0ITs)
{
	FDCAN_RxHeaderTypeDef RxHeader;
	uint8_t RxData[8];

	(void)RxFifo0ITs;
	if ((hfdcan != &hfdcan1) && (hfdcan != &hfdcan2))
	{
		return;
	}

	while (HAL_FDCAN_GetRxFifoFillLevel(hfdcan, FDCAN_RX_FIFO0) > 0U)
	{
		if (HAL_FDCAN_GetRxMessage(hfdcan, FDCAN_RX_FIFO0, &RxHeader, RxData) != HAL_OK)
		{
			break;
		}
		if ((RxHeader.IdType == FDCAN_STANDARD_ID) &&
			(RxHeader.RxFrameType == FDCAN_DATA_FRAME) &&
			(RxHeader.DataLength == FDCAN_DLC_BYTES_8))
		{
			fdcan_update_arm_feedback(hfdcan,
				(uint16_t)RxHeader.Identifier, RxData);
		}
	}
}


