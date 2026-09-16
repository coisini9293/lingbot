#ifndef BSP_MOTOR_H
#define BSP_MOTOR_H
#include "main.h"


typedef struct
 {
	  int16_t  State;          /* 电机状态/错误码
                              * 高4位：状态标志位
                              * 可能包含：错误、警告、运行模式等信息
                              * 正值通常表示正常，负值表示错误 */
	  int16_t  ID;
    
    uint16_t  P_int;         /* 位置原始整型值（16位）
                              * 直接从CAN报文解析，尚未转换为物理量
                              * 范围：0-65535 */
    
    uint16_t  V_int;         /* 速度原始整型值（12位）
                              * 直接从CAN报文解析，尚未转换为物理量
                              * 范围：0-4095 */
    
    uint16_t  T_int;         /* 转矩原始整型值（12位）
                              * 直接从CAN报文解析，尚未转换为物理量
                              * 范围：0-4095 */
    
    float  Position;         /* 当前位置（单位：弧度，rad）
                              * 由P_int通过uint_to_float转换得到
                              * 范围：根据不同电机类型而定
                              * DM_6220: ±π rad（±180°）
                              * DM_6215: ±12.5 rad */
    
    float  Velocity;         /* 当前速度（单位：弧度/秒，rad/s）
                              * 由V_int通过uint_to_float转换得到
                              * 范围：±45 rad/s（两种电机相同） */
    
    float  Torque;           /* 当前转矩（单位：牛·米，N·m）
                              * 由T_int通过uint_to_float转换得到
                              * 范围：±10 N·m（两种电机相同） */
    
    float  Temperature_MOS;  /* MOS管温度（单位：摄氏度，°C）
                              * 直接从CAN报文字节6获取
                              * 范围：0-255°C，需注意温度保护 */
    
    float  Temperature_Rotor; /* 转子温度（单位：摄氏度，°C）
                              * 直接从CAN报文字节7获取
                              * 范围：0-255°C，需注意温度保护 */
    
    float  Angle;            /* 角度（单位：弧度，rad）
                              * 注意：此字段似乎与Position重复
                              * 可能用途：
                              * 1. 经过零位偏移的角度
                              * 2. 多圈累计角度
                              * 3. 归一化后的角度（0-2π） */
															
	  float P_MAX;							/* 位置范围：±π 弧度 */
		                          
		float V_MAX;              /* 速度范围：±45 弧度/秒 */
		
		float T_MAX;							/* 转矩范围：±10 N·m */
		
		int32_t  CONTROL_ID;
		int32_t  MASTER_ID;
	 
 }motor_info_t;



typedef enum
{
	can_3519_m1_id = 0x01,
	can_3519_m1_mst_id = 0x011,
	
	can_3519_m2_id = 0x02,
	can_3519_m2_mst_id = 0x012,
	
	can_3519_m3_id = 0x03,
	can_3519_m3_mst_id = 0x013,
	
	can_3519_m4_id = 0x04,
	can_3519_m4_mst_id = 0x014,
	
	can_3519_m5_id = 0x05,
	can_3519_m5_mst_id = 0x015,
	
	can_3519_m6_id = 0x06,
	can_3519_m6_mst_id = 0x016,
	
	can_3519_m7_id = 0x07,
	can_3519_m7_mst_id = 0x017,
	
	can_3519_m8_id = 0x08,
	can_3519_m8_mst_id = 0x018,
	
	can_4310_m1_id = 0x01,
	can_4310_m1_mst_id = 0x011,
	
		can_4310_m2_id = 0x02,
	can_4310_m2_mst_id = 0x012,
	
		can_4310_m3_id = 0x03,
	can_4310_m3_mst_id = 0x013,
	
		can_4310_m4_id = 0x04,
	can_4310_m4_mst_id = 0x014,
} motor_id_t;


void motor_info_updata(motor_info_t *motor_info,uint8_t *rxdata);
static float uint_to_float(int X_int, float X_min, float X_max, int Bits);
void motor_enable(motor_info_t *motor);
void motor_disable(motor_info_t *motor);
void motor_speed_set(motor_info_t *motor,float speed);
void motor_angle_set(motor_info_t *motor,float angle,float speed);
// Send a speed command for one motor through FDCAN2.
void motor_speed_set_hfdcan2(motor_info_t *motor, float speed);
void motor_enable_can1(motor_info_t *motor);
void motor_disable_can1(motor_info_t *motor);
uint8_t motor_mit_control_can1(motor_info_t *motor,
                               float position,
                               float velocity,
                               float kp,
                               float kd,
                               float torque);
void motor_enable_can2(motor_info_t *motor);
void motor_disable_can2(motor_info_t *motor);
uint8_t motor_mit_control_can2(motor_info_t *motor,
                               float position,
                               float velocity,
                               float kp,
                               float kd,
                               float torque);
#endif

