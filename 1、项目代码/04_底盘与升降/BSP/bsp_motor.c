#include "bsp_motor.h"
#include "bsp_fdcan.h"
#include <string.h>
#include <stdio.h>
#include <math.h>



void motor_info_updata(motor_info_t *motor_info,uint8_t *rxdata)
{
	motor_info->State = rxdata[0] >> 4;
	motor_info->ID = rxdata[0] & 0x0F;
	motor_info->P_int = ((uint16_t)(rxdata[1]) << 8) | ((uint16_t)(rxdata[2]));
	motor_info->V_int = ((uint16_t)(rxdata[3]) << 4) | ((uint16_t)(rxdata[4]) >> 4);
	motor_info->T_int = ((uint16_t)(rxdata[4] & 0xF) << 8) | ((uint16_t)(rxdata[5]));
	//整形转化为float
	motor_info->Torque =  uint_to_float(motor_info->T_int,-motor_info->T_MAX,motor_info->T_MAX,12);
	motor_info->Position =  uint_to_float(motor_info->P_int,-motor_info->P_MAX,motor_info->P_MAX,16);
	motor_info->Velocity =  uint_to_float(motor_info->V_int,-motor_info->V_MAX,motor_info->V_MAX,12);
	
	motor_info->Temperature_MOS   = (float)(rxdata[6]);    /* MOS管温度 */
  motor_info->Temperature_Rotor = (float)(rxdata[7]);    /* 转子温度 */
	
}


void motor_enable(motor_info_t *motor)
{
	static uint8_t enable_data[8] = {0XFF,0XFF,0XFF,0XFF,0XFF,0XFF,0XFF,0XFC};
	fdcanx_send_data(&hfdcan1, motor->CONTROL_ID, enable_data, 8);
}

void motor_disable(motor_info_t *motor)
{
	static uint8_t disable_data[8] = {0XFF,0XFF,0XFF,0XFF,0XFF,0XFF,0XFF,0XFD};
	fdcanx_send_data(&hfdcan1, motor->CONTROL_ID, disable_data, 8);
}

void motor_speed_set(motor_info_t *motor,float speed)//rad/s
{
	static uint8_t speed_data[8];
	memcpy(speed_data,&speed,sizeof(float));
	fdcanx_send_data(&hfdcan1, motor->CONTROL_ID, speed_data, 8);
}



/* ============================================================================
 * 整型到浮点型转换函数
 * 功能：将CAN报文中的整型数据转换为实际的物理量浮点值
 * 参数：
 *   X_int  - CAN报文中的整型值
 *   X_min  - 物理量的最小值
 *   X_max  - 物理量的最大值
 *   Bits   - 整型值的位数
 * 返回值：转换后的浮点型物理量
 * 公式：浮点值 = (整型值 / (2^Bits - 1)) * 量程 + 最小值
 * 示例：16位角度值(-π ~ π)转换
 * ============================================================================ */
static float uint_to_float(int X_int, float X_min, float X_max, int Bits) {
    float span = X_max - X_min;      /* 物理量范围 */
    float offset = X_min;            /* 最小值偏移 */
    /* 线性映射：整型值 → 浮点值 */
    return ((float)X_int) * span / ((float)((1 << Bits) - 1)) + offset;
}

/**
  * @brief  RPM转换为rad/s（基础版本）
  * @param  rpm: 转速，单位：转/分钟
  * @retval 角速度，单位：rad/s
  */
float rpm_to_rads(float rpm)
{
    // 转换公式：ω = rpm * 2π / 60
    return rpm * 0.10471975512f;  // 2π/60 ≈ 0.10471975512
}

void motor_angle_set(motor_info_t *motor,float angle,float speed)//rad/s
{
	static uint8_t speed_data[4],angle_data[4],all_data[8];
	memcpy(speed_data,&speed,sizeof(float));
	memcpy(angle_data,&angle,sizeof(float));
	all_data[0]=angle_data[0];
	all_data[1]=angle_data[1];
	all_data[2]=angle_data[2];
	all_data[3]=angle_data[3];
	all_data[4]=speed_data[0];
	all_data[5]=speed_data[1];
	all_data[6]=speed_data[2];
	all_data[7]=speed_data[3];

	fdcanx_send_data(&hfdcan2, motor->CONTROL_ID, all_data, 8);
}
void motor_speed_set_hfdcan2(motor_info_t *motor, float speed)
{
    uint8_t speed_data[4];
    memcpy(speed_data, &speed, sizeof(float));
    fdcanx_send_data(&hfdcan2, motor->CONTROL_ID, speed_data, 4);
}
