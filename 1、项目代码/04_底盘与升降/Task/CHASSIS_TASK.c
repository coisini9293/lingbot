#include "CHASSIS_TASK.H"
#include <string.h>
#include <math.h>

chassis_move_t chassis_move;

/* ESP32 UART protocol: XXXYYYZZZ
 * XXX/YYY = chassis joystick norm + 100, ZZZ = lift joystick X norm + 100.
 */
#define ESP32_CONTROL_FRAME_LEN 9U
#define ESP32_CHASSIS_FRAME_LEN 6U
uint8_t esp32_rx_buf[ESP32_RX_BUF_LEN];
static uint8_t esp32_rx_frame[ESP32_RX_BUF_LEN];
static uint8_t esp32_rx_line[ESP32_RX_BUF_LEN];
static uint8_t esp32_rx_byte = 0U;
volatile uint8_t esp32_rx_complete = 0;
static volatile uint16_t esp32_rx_index = 0;
static volatile uint8_t esp32_rx_line_index = 0U;

/* external self-test trigger flag */
volatile uint8_t esp32_self_test_trigger = 0;

#define SELF_TEST_SPEED        10.0f
#define SELF_TEST_STEP_TICKS   300U
#define SELF_TEST_TICK_MS      10U
#define SELF_TEST_PAUSE_MS     200U

#define JOY_MAX_SPEED          10.0f
#define JOY_DEAD_ZONE_NORM     8
#define JOY_PACKET_TIMEOUT_MS  300U
#define JOY_Y_SIGN            -1.0f

#define LIFT_CAN1_MOTOR_INDEX  0U
#define LIFT_CAN1_MOTOR_CAN_ID can_3519_m1_id
#define LIFT_CAN1_MASTER_ID    can_3519_m1_mst_id
#define LIFT_CAN1_CONTROL_ID   (0x200U + LIFT_CAN1_MOTOR_CAN_ID)
#define LIFT_MAX_SPEED         3.0f
#define LIFT_DIR               1.0f

static void chassis_self_test_enable_motors(void);
static void chassis_self_test_stop(void);
static void chassis_self_test_drive(float forward, float right);
static void chassis_omni_drive(float forward, float right);
static void chassis_joystick_update(void);
static void chassis_send_speed(uint8_t idx, float speed);
static void lift_can1_enable_motor(void);
static void lift_can1_disable_motor(void);
static void lift_can1_send_speed(float speed);
static void lift_control_update(void);
static void lift_stop(void);
static void esp32_uart_start_rx(void);
static void esp32_rx_push_byte(uint8_t byte);
static void esp32_rx_store_frame(const uint8_t *data, uint16_t len);
static uint8_t esp32_parse_control_packet(uint8_t *data, uint16_t len);

static int16_t esp32_joy_norm_x = 0;
static int16_t esp32_joy_norm_y = 0;
static int16_t esp32_lift_norm_x = 0;
static uint8_t esp32_joy_active = 0U;
static uint8_t esp32_joy_motors_enabled = 0U;
static uint8_t lift_motor_enabled = 0U;
static uint32_t esp32_joy_last_tick = 0U;

void CHASSIS_TASK(void const * argument)
{
	osDelay(1000);
	chassis_int();

	chassis_self_test_enable_motors();
	lift_can1_enable_motor();
	esp32_joy_motors_enabled = 1U;
	lift_motor_enabled = 1U;
	esp32_uart_start_rx();

	for(;;)
	{
		esp32_process_rx_data();

		if (esp32_self_test_trigger)
		{
			esp32_self_test_trigger = 0;
			esp32_joy_active = 0U;
			chassis_self_test();
			chassis_self_test_enable_motors();
			lift_can1_enable_motor();
			esp32_joy_motors_enabled = 1U;
			lift_motor_enabled = 1U;
			osDelay(10);
			continue;
		}

		chassis_joystick_update();
		osDelay(10);
	}
}

static void chassis_send_speed(uint8_t idx, float speed)
{
	uint8_t data[4];
	uint8_t retry;

	if (idx >= 4U)
	{
		return;
	}

	memcpy(data, &speed, sizeof(float));
	for (retry = 0U; retry < 3U; retry++)
	{
		if (fdcanx_send_data(&hfdcan2, chassis_move.speed_motor[idx].CONTROL_ID, data, 4) == 0U)
		{
			return;
		}
		osDelay(1);
	}
}

static void lift_can1_enable_motor(void)
{
	uint8_t enable_data[8] = {0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFC};

	for (uint8_t retry = 0U; retry < 3U; retry++)
	{
		if (fdcanx_send_data(&hfdcan1, LIFT_CAN1_CONTROL_ID, enable_data, 8) == 0U)
		{
			return;
		}
		osDelay(1);
	}
}

static void lift_can1_disable_motor(void)
{
	uint8_t disable_data[8] = {0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFD};

	for (uint8_t retry = 0U; retry < 3U; retry++)
	{
		if (fdcanx_send_data(&hfdcan1, LIFT_CAN1_CONTROL_ID, disable_data, 8) == 0U)
		{
			return;
		}
		osDelay(1);
	}
}

static void lift_can1_send_speed(float speed)
{
	uint8_t data[4];

	memcpy(data, &speed, sizeof(float));
	for (uint8_t retry = 0U; retry < 3U; retry++)
	{
		if (fdcanx_send_data(&hfdcan1, LIFT_CAN1_CONTROL_ID, data, 4) == 0U)
		{
			return;
		}
		osDelay(1);
	}
}

static void lift_stop(void)
{
	lift_can1_send_speed(0.0f);
}

static void lift_control_update(void)
{
	float lift_speed = 0.0f;

	if (lift_motor_enabled == 0U)
	{
		lift_can1_enable_motor();
		lift_motor_enabled = 1U;
	}

	if ((esp32_lift_norm_x > -JOY_DEAD_ZONE_NORM) && (esp32_lift_norm_x < JOY_DEAD_ZONE_NORM))
	{
		lift_speed = 0.0f;
	}
	else
	{
		if (esp32_lift_norm_x > 100)
		{
			esp32_lift_norm_x = 100;
		}
		else if (esp32_lift_norm_x < -100)
		{
			esp32_lift_norm_x = -100;
		}

		lift_speed = LIFT_DIR * ((float)esp32_lift_norm_x / 100.0f) * LIFT_MAX_SPEED;
	}

	lift_can1_send_speed(lift_speed);
}

/* Self-test sequence after ESP32 command '3':
 * forward 3s -> backward 3s -> left 3s -> right 3s -> stop.
 */
static void chassis_self_test_enable_motors(void)
{
	uint8_t enable_data[8] = {0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFC};

	for (int i = 0; i < 4; i++)
	{
		for (uint8_t retry = 0U; retry < 3U; retry++)
		{
			if (fdcanx_send_data(&hfdcan2, chassis_move.speed_motor[i].CONTROL_ID, enable_data, 8) == 0U)
			{
				break;
			}
			osDelay(1);
		}
		osDelay(10);
	}
}

static void chassis_self_test_stop(void)
{
	for (int i = 0; i < 4; i++)
	{
		chassis_send_speed((uint8_t)i, 0.0f);
	}
}

static float clamp_speed(float value)
{
	if (value > JOY_MAX_SPEED)
	{
		return JOY_MAX_SPEED;
	}
	if (value < -JOY_MAX_SPEED)
	{
		return -JOY_MAX_SPEED;
	}
	return value;
}

static float norm_to_speed(int16_t norm)
{
	if ((norm > -JOY_DEAD_ZONE_NORM) && (norm < JOY_DEAD_ZONE_NORM))
	{
		return 0.0f;
	}

	if (norm > 100)
	{
		norm = 100;
	}
	else if (norm < -100)
	{
		norm = -100;
	}

	return ((float)norm / 100.0f) * JOY_MAX_SPEED;
}

static void chassis_omni_drive(float forward, float right)
{
	float id1;
	float id2;
	float id3;
	float id4;
	float left;
	float max_out;
	float scale;

	forward = clamp_speed(forward);
	right = clamp_speed(right);
	left = -right;

	if ((fabsf(forward) <= 0.0f) && (fabsf(left) <= 0.0f))
	{
		chassis_self_test_stop();
		return;
	}

	/* Forward/backward keeps the verified ID1/ID2 direction.
	 * Left/right now also drives ID1/ID2 so no wheel pair is held at zero
	 * while the chassis is trying to move sideways.
	 */
	id1 = forward + left;
	id2 = -forward + left;
	id3 = left;
	id4 = -left;

	max_out = fabsf(id1);
	if (fabsf(id2) > max_out)
	{
		max_out = fabsf(id2);
	}
	if (fabsf(id3) > max_out)
	{
		max_out = fabsf(id3);
	}
	if (fabsf(id4) > max_out)
	{
		max_out = fabsf(id4);
	}

	if (max_out > JOY_MAX_SPEED)
	{
		scale = JOY_MAX_SPEED / max_out;
		id1 *= scale;
		id2 *= scale;
		id3 *= scale;
		id4 *= scale;
	}

	chassis_send_speed(0, id1);  /* CAN ID 1: left corner */
	chassis_send_speed(1, id2);  /* CAN ID 2: right corner */
	chassis_send_speed(2, id3);  /* CAN ID 3: front corner */
	chassis_send_speed(3, id4);  /* CAN ID 4: rear corner */
}

static void chassis_joystick_update(void)
{
	uint32_t now = HAL_GetTick();
	float forward;
	float right;

	if (esp32_joy_active == 0U)
	{
		chassis_self_test_stop();
		lift_stop();
		return;
	}

	if ((now - esp32_joy_last_tick) > JOY_PACKET_TIMEOUT_MS)
	{
		chassis_self_test_stop();
		lift_stop();
		esp32_joy_active = 0U;
		return;
	}

	if (esp32_joy_motors_enabled == 0U)
	{
		chassis_self_test_enable_motors();
		esp32_joy_motors_enabled = 1U;
	}

	forward = norm_to_speed(esp32_joy_norm_x);
	right = JOY_Y_SIGN * norm_to_speed(esp32_joy_norm_y);

	chassis_omni_drive(forward, right);
	lift_control_update();
}

static void chassis_self_test_drive(float forward, float right)
{
	for (uint32_t tick = 0; tick < SELF_TEST_STEP_TICKS; tick++)
	{
		chassis_omni_drive(forward, right);
		osDelay(SELF_TEST_TICK_MS);
	}

	chassis_self_test_stop();
	osDelay(SELF_TEST_PAUSE_MS);
}

void chassis_self_test(void)
{
	const float sp = SELF_TEST_SPEED;

	chassis_self_test_enable_motors();
	osDelay(100);

	chassis_self_test_drive( sp, 0.0f);  /* forward */
	chassis_self_test_drive(-sp, 0.0f);  /* backward */
	chassis_self_test_drive(0.0f, -sp);  /* left */
	chassis_self_test_drive(0.0f,  sp);  /* right */

	chassis_self_test_stop();
}

void chassis_int(void)
{
	bsp_can_init();
	motor_id_int();
	motor_max_int();

}

void motor_id_int(void)
{
	chassis_move.angle_motor[LIFT_CAN1_MOTOR_INDEX].CONTROL_ID = LIFT_CAN1_CONTROL_ID;
	chassis_move.angle_motor[LIFT_CAN1_MOTOR_INDEX].MASTER_ID  = LIFT_CAN1_MASTER_ID;

	chassis_move.angle_motor[1].CONTROL_ID = 0x200 + can_3519_m2_id;
	chassis_move.angle_motor[1].MASTER_ID  = can_3519_m2_mst_id;

	chassis_move.angle_motor[2].CONTROL_ID = 0x200 + can_3519_m3_id;
	chassis_move.angle_motor[2].MASTER_ID  = can_3519_m3_mst_id;

	chassis_move.angle_motor[3].CONTROL_ID = 0x200 + can_3519_m4_id;
	chassis_move.angle_motor[3].MASTER_ID  = can_3519_m4_mst_id;



	chassis_move.speed_motor[0].CONTROL_ID = 0x200 + can_4310_m1_id;//0x100  can_4310_m1_id
	chassis_move.speed_motor[0].MASTER_ID  = can_4310_m1_mst_id;

	chassis_move.speed_motor[1].CONTROL_ID = 0x200 + can_4310_m2_id;
	chassis_move.speed_motor[1].MASTER_ID  = can_4310_m2_mst_id;

	chassis_move.speed_motor[2].CONTROL_ID = 0x200 + can_4310_m3_id;
	chassis_move.speed_motor[2].MASTER_ID  = can_4310_m3_mst_id;

	chassis_move.speed_motor[3].CONTROL_ID = 0x200 + can_4310_m4_id;
	chassis_move.speed_motor[3].MASTER_ID  = can_4310_m4_mst_id;
}

void motor_max_int(void)
{
	for(int i=0;i<=3;i++)
	{
		chassis_move.speed_motor[i].P_MAX = SPPED_MOTOR_P_MAX ;
		chassis_move.speed_motor[i].V_MAX = SPPED_MOTOR_V_MAX ;
		chassis_move.speed_motor[i].T_MAX = SPPED_MOTOR_T_MAX ;

		chassis_move.angle_motor[i].P_MAX = ANGLE_MOTOR_P_MAX ;
		chassis_move.angle_motor[i].V_MAX = ANGLE_MOTOR_V_MAX ;
		chassis_move.angle_motor[i].T_MAX = ANGLE_MOTOR_T_MAX ;
	}
}

void angle_motor_work_all_set(float motor1,float motor2,float motor3,float motor4)
{
	(void)motor2;
	(void)motor3;
	(void)motor4;
	lift_can1_send_speed(motor1);
}

void speed_motor_work_all_set(float motor1,float motor2,float motor3,float motor4)
{
	motor_speed_set_hfdcan2(&chassis_move.speed_motor[0],motor1);
	motor_speed_set_hfdcan2(&chassis_move.speed_motor[1],motor2);
	motor_speed_set_hfdcan2(&chassis_move.speed_motor[2],motor3);
	motor_speed_set_hfdcan2(&chassis_move.speed_motor[3],motor4);
}

void angle_motor_all_enable(void)
{
	lift_can1_enable_motor();
	lift_motor_enabled = 1U;
}

void angle_motor_all_disable(void)
{
	lift_stop();
	lift_can1_disable_motor();
	lift_motor_enabled = 0U;
}

void speed_motor_all_enable(void)
{
	chassis_self_test_enable_motors();
	esp32_joy_motors_enabled = 1U;
}

void speed_motor_all_disable(void)
{
	uint8_t disable_data[8] = {0XFF,0XFF,0XFF,0XFF,0XFF,0XFF,0XFF,0XFD};

	chassis_self_test_stop();
	for (uint8_t i = 0U; i < 4U; i++)
	{
		fdcanx_send_data(&hfdcan2, chassis_move.speed_motor[i].CONTROL_ID, disable_data, 8);
		osDelay(1);
	}
	esp32_joy_motors_enabled = 0U;
}

void chssis_flag_to_tx(void)
{
	/* Legacy RC/SBUS control is disabled. ESP32 UART7 control owns chassis output. */
}

/* ============================================================
 * ESP32 UART Communication Functions
 * ============================================================ */

static void esp32_uart_start_rx(void)
{
	esp32_rx_line_index = 0U;
	esp32_rx_complete = 0U;
	memset(esp32_rx_buf, 0, ESP32_RX_BUF_LEN);
	memset(esp32_rx_frame, 0, ESP32_RX_BUF_LEN);
	memset(esp32_rx_line, 0, ESP32_RX_BUF_LEN);
	HAL_UART_Receive_IT(&huart7, &esp32_rx_byte, 1);
}

static void esp32_rx_store_frame(const uint8_t *data, uint16_t len)
{
	if ((data == NULL) || (len == 0U) || (len > ESP32_RX_BUF_LEN))
	{
		return;
	}

	if (esp32_rx_complete == 0U)
	{
		memcpy(esp32_rx_frame, data, len);
		esp32_rx_index = len;
		esp32_rx_complete = 1U;
	}
}

static void esp32_rx_push_byte(uint8_t byte)
{
	if ((byte == '\r') || (byte == ' ') || (byte == '\t'))
	{
		return;
	}

	if (byte == '\n')
	{
		if (esp32_rx_line_index > 0U)
		{
			esp32_rx_store_frame(esp32_rx_line, esp32_rx_line_index);
		}
		esp32_rx_line_index = 0U;
		return;
	}

	if (byte == 'C')
	{
		esp32_rx_line_index = 0U;
		esp32_rx_line[esp32_rx_line_index++] = byte;
		return;
	}

	if ((byte == '3') && (esp32_rx_line_index == 0U))
	{
		esp32_rx_line[0] = byte;
		esp32_rx_store_frame(esp32_rx_line, 1U);
		return;
	}

	if ((byte < '0') || (byte > '9'))
	{
		esp32_rx_line_index = 0U;
		return;
	}

	if (esp32_rx_line_index >= ESP32_RX_BUF_LEN)
	{
		esp32_rx_line_index = 0U;
	}

	esp32_rx_line[esp32_rx_line_index++] = byte;
	if (esp32_rx_line_index >= ESP32_CONTROL_FRAME_LEN)
	{
		esp32_rx_store_frame(esp32_rx_line, ESP32_CONTROL_FRAME_LEN);
		esp32_rx_line_index = 0U;
	}
}

void HAL_UART_RxCpltCallback(UART_HandleTypeDef *huart)
{
	if (huart->Instance == UART7)
	{
		esp32_rx_push_byte(esp32_rx_byte);
		HAL_UART_Receive_IT(&huart7, &esp32_rx_byte, 1);
	}
}

void HAL_UART_ErrorCallback(UART_HandleTypeDef *huart)
{
	if (huart->Instance == UART7)
	{
		HAL_UART_Receive_IT(&huart7, &esp32_rx_byte, 1);
	}
}

/**
  * @brief  UART7 IDLE line callback (DMA receive complete frame)
  * @param  huart: UART handle pointer
  * @retval None
  */
void UART7_ESP32_IDLECallback(UART_HandleTypeDef *huart)
{
	(void)huart;
}

/**
  * @brief  UART7 interrupt handler for ESP32 UART.
  * @param  huart: UART handle pointer
  * @retval None
  */
void UART7_ESP32_IRQHandler(UART_HandleTypeDef *huart)
{
	(void)huart;
}

/**
  * @brief  Parse ESP32 command.
  *         XXXYYYZZZ controls chassis and lift.
  *         A single byte '3' is kept as a manual chassis self-test trigger.
  * @param  data: received data buffer
  * @param  len:  received data length
  * @retval None
  */
void esp32_cmd_parse(uint8_t *data, uint16_t len)
{
	if ((data == NULL) || (len == 0U))
	{
		return;
	}

	if (esp32_parse_control_packet(data, len) != 0U)
	{
		return;
	}

	if ((len == 1U) && (data[0] == '3'))
	{
		esp32_self_test_trigger = 1U;
	}
}

static uint8_t esp32_parse_control_packet(uint8_t *data, uint16_t len)
{
	uint16_t i;
	int packed_x;
	int packed_y;
	int packed_lift_x;

	if ((data == NULL) || (len < ESP32_CHASSIS_FRAME_LEN))
	{
		return 0U;
	}

	for (i = 0U; (i + (ESP32_CHASSIS_FRAME_LEN - 1U)) < len; i++)
	{
		if ((data[i + 0U] < '0') || (data[i + 0U] > '9') ||
			(data[i + 1U] < '0') || (data[i + 1U] > '9') ||
			(data[i + 2U] < '0') || (data[i + 2U] > '9') ||
			(data[i + 3U] < '0') || (data[i + 3U] > '9') ||
			(data[i + 4U] < '0') || (data[i + 4U] > '9') ||
			(data[i + 5U] < '0') || (data[i + 5U] > '9'))
		{
			continue;
		}

		packed_x = ((int)(data[i + 0U] - '0') * 100) +
		           ((int)(data[i + 1U] - '0') * 10) +
		           ((int)(data[i + 2U] - '0'));
		packed_y = ((int)(data[i + 3U] - '0') * 100) +
		           ((int)(data[i + 4U] - '0') * 10) +
		           ((int)(data[i + 5U] - '0'));

		if ((packed_x > 200) || (packed_y > 200))
		{
			return 0U;
		}

		packed_lift_x = 100;
		if ((i + (ESP32_CONTROL_FRAME_LEN - 1U)) < len)
		{
			if ((data[i + 6U] >= '0') && (data[i + 6U] <= '9') &&
				(data[i + 7U] >= '0') && (data[i + 7U] <= '9') &&
				(data[i + 8U] >= '0') && (data[i + 8U] <= '9'))
			{
				packed_lift_x = ((int)(data[i + 6U] - '0') * 100) +
				                ((int)(data[i + 7U] - '0') * 10) +
				                ((int)(data[i + 8U] - '0'));
			}
		}

		if (packed_lift_x > 200)
		{
			return 0U;
		}

		esp32_joy_norm_x = (int16_t)(packed_x - 100);
		esp32_joy_norm_y = (int16_t)(packed_y - 100);
		esp32_lift_norm_x = (int16_t)(packed_lift_x - 100);
		esp32_joy_last_tick = HAL_GetTick();
		esp32_joy_active = 1U;
		return 1U;
	}

	return 0U;
}

/**
  * @brief  Process ESP32 received data (called in CHASSIS_TASK loop).
  * @retval None
  */
void esp32_process_rx_data(void)
{
	if (esp32_rx_complete)
	{
		uint8_t frame[ESP32_RX_BUF_LEN];
		uint16_t len;

		__disable_irq();
		len = esp32_rx_index;
		if (len > ESP32_RX_BUF_LEN)
		{
			len = ESP32_RX_BUF_LEN;
		}
		memcpy(frame, esp32_rx_frame, len);
		esp32_rx_complete = 0U;
		__enable_irq();

		esp32_cmd_parse(frame, len);
	}
}
