#ifndef CHASSIS_TASK_H
#define CHASSIS_TASK_H
#include "main.h"
#include "bsp_fdcan.h"
#include "bsp_motor.h"
#include "usart.h"

#define SPPED_MOTOR_P_MAX 22.f 	/* λ�÷�Χ������ ���� */
#define SPPED_MOTOR_V_MAX 10.f				/* �ٶȷ�Χ����45 ����/�� */
#define SPPED_MOTOR_T_MAX 28.f			 	/* ת�ط�Χ����10 N��m */

#define ANGLE_MOTOR_P_MAX 3.14159f 	/* λ�÷�Χ������ ���� */
#define ANGLE_MOTOR_V_MAX 180.f				/* �ٶȷ�Χ����45 ����/�� */
#define ANGLE_MOTOR_T_MAX 10.f			 	/* ת�ط�Χ����10 N��m */

typedef enum
{
	CHASSIS_OPEN,
	CHASSIS_STATE,
	CHASSIS_NO_MOVE
}chassis_mode_e;



typedef struct
{
	motor_info_t speed_motor[4];
  motor_info_t angle_motor[4];
	
	chassis_mode_e chassis_mode;
} chassis_move_t;

extern chassis_move_t chassis_move;

void chassis_int(void);
void motor_id_int(void);
void motor_max_int(void);
void angle_motor_all_enable(void);
void angle_motor_all_disable(void);
void speed_motor_all_enable(void);
void speed_motor_all_disable(void);
void chssis_flag_to_tx(void);
void chassis_self_test(void);

/* ESP32 UART communication: XXXYYYZZZ, UART7 115200 8N1 */
#define ESP32_RX_BUF_LEN  16U
extern uint8_t esp32_rx_buf[ESP32_RX_BUF_LEN];
extern volatile uint8_t esp32_rx_complete;
extern volatile uint8_t esp32_self_test_trigger;
void UART7_ESP32_IRQHandler(UART_HandleTypeDef *huart);
void UART7_ESP32_IDLECallback(UART_HandleTypeDef *huart);
void esp32_cmd_parse(uint8_t *data, uint16_t len);
void esp32_process_rx_data(void);

#endif
