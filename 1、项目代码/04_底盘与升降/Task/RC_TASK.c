#include "RC_TASK.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>  // 添加这一行
#include "usart.h"
#include "CHASSIS_TASK.H"
#include "USB_TASK.h"
RC_ctrl_t RC_ctrl;
RC_ctrl_t RC_ctrl_last;
flag_t RC_flag;
//用于接收和处理完成的数组
#define SBUS_Buf_LEN  27
uint8_t UART5_ReceBuf[SBUS_Buf_LEN];
uint16_t sbus_channel[16];
uint8_t uart5_deal_with_data[27]={0};


void RC_TASK(void const * argument)
{
	(void)argument;
	for(;;)
  {
		osDelay(1000);
	}
}


void USAR_UART_IDLECallback(UART_HandleTypeDef *huart)
{
	(void)huart;
}


void USER_UART_IRQHandler(UART_HandleTypeDef *huart)
{
	(void)huart;
}
void get_sbus_data(uint8_t sbus_data[27], uint16_t sbus_channel[16])
{
		RC_ctrl_last = RC_ctrl;
		RC_ctrl.R_X  = ((sbus_data[1]|sbus_data[2]<<8) & 0x07FF);
		RC_ctrl.R_Y  = ((sbus_data[2]>>3 |sbus_data[3]<<5) & 0x07FF);
		RC_ctrl.L_Y  = ((sbus_data[3]>>6 |sbus_data[4]<<2 |sbus_data[5]<<10) & 0x07FF);
		RC_ctrl.L_X  = ((sbus_data[5]>>1 |sbus_data[6]<<7) & 0x07FF);
		RC_ctrl.KEY5 = ((sbus_data[6]>>4 |sbus_data[7]<<4) & 0x07FF);
		RC_ctrl.KEY6 = ((sbus_data[7]>>7 |sbus_data[8]<<1 |sbus_data[9]<<9) & 0x07FF);
		RC_ctrl.KEY7 = ((sbus_data[9]>>2 |sbus_data[10]<<6) & 0x07FF);
		RC_ctrl.KEY8 = ((sbus_data[10]>>5|sbus_data[11]<<3) & 0x07FF);
	
//		sbus_channel[8]  = ((sbus_data[12]   |sbus_data[13]<<8) & 0x07FF);
//		sbus_channel[9]  = ((sbus_data[13]>>3|sbus_data[14]<<5) & 0x07FF);
//		sbus_channel[10] = ((sbus_data[14]>>6|sbus_data[15]<<2|sbus_data[16]<<10) & 0x07FF);
//		sbus_channel[11] = ((sbus_data[16]>>1|sbus_data[17]<<7) & 0x07FF);
//		sbus_channel[12] = ((sbus_data[17]>>4|sbus_data[18]<<4) & 0x07FF);
//		sbus_channel[13] = ((sbus_data[18]>>7|sbus_data[19]<<1|sbus_data[20]<<9)& 0x07FF);
//		sbus_channel[14] = ((sbus_data[20]>>2|sbus_data[21]<<6) & 0x07FF);
//		sbus_channel[15] = ((sbus_data[21]>>5|sbus_data[22]<<3) & 0x07FF);

}
void flag_set(void)
{
	if((RC_ctrl.KEY5==RC_MAX) &&( RC_ctrl_last.KEY5 == RC_MID))
	{
		RC_flag.enable_flag = 1;
	}
	
	if((RC_ctrl.KEY5==RC_MIN) &&( RC_ctrl_last.KEY5 == RC_MID))
	{
		RC_flag.disable_flag = 1;
	}
	
	if(RC_ctrl.KEY6==RC_MIN)
	{
		RC_flag.angel_flag =1;
	}else
	{
		RC_flag.angel_flag =0;
	}
	
	if(RC_ctrl.KEY7 == RC_MIN)
	{
		RC_flag.pc_flag =1;
	}else
	{
		RC_flag.pc_flag =0;
	}
	
	if((last_usb_crl.s==0) &&( usb_crl.s == 1))
	{
		RC_flag.enable_flag = 1;
	}
	
	if((last_usb_crl.s==1) &&( usb_crl.s == 0))
	{
		RC_flag.disable_flag = 1;
	}
	
	
	
}


