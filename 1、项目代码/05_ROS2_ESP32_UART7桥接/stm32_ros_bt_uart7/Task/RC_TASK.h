#ifndef RC_TASK_H
#define RC_TASK_H

#include "main.h"
#include "cmsis_compiler.h"
#define RC_MID	992.f
#define RC_MAX	1792.f
#define RC_MIN	192.f
typedef struct
{
	uint16_t R_X; //MID:992  MAX:192~1792
	uint16_t R_Y; //MID:992  MAX:192~1792
	uint16_t L_Y; //MID:992  MAX:192~1792
	uint16_t L_X; //MID:992  MAX:192~1792
	uint16_t KEY5;//MID:992  MAX:192~1792
	uint16_t KEY6;//UP:192 DOWN:1792
	uint16_t KEY7;//UP:192 DOWN:1792
	uint16_t KEY8;//MID:992  MAX:192~1792	
}__attribute__((packed)) RC_ctrl_t;


typedef struct
{
	uint8_t enable_flag;
	uint8_t disable_flag;
	uint8_t angel_flag;
	uint8_t pc_flag;
}flag_t;

extern flag_t RC_flag;
extern RC_ctrl_t RC_ctrl;
void get_sbus_data(uint8_t sbus_data[27], uint16_t sbus_channel[16]);
void USER_UART_IRQHandler(UART_HandleTypeDef *huart);
void flag_set(void);
#endif
