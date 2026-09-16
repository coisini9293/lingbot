#ifndef CONTROL_TASK_H
#define CONTROL_TASK_H

#include "main.h"
#include "RC_TASK.h"
#include "CHASSIS_TASK.H"

#define DEAD_ZONE 	50
#define RC_CHANGE_SP 	2*ANGLE_MOTOR_V_MAX/(RC_MAX - RC_MIN)
#define RC_CHASSIS_SPEED_MAX 	20
#define ZHONGXINJU 	20

#define PI_F                    3.1415926f
#define TWO_PI_F                6.2831852f
#define CONTROL_TASK_PERIOD_MS  10U
/* 升降机构角度范围
 * 你现在说明反馈范围是 -22 ~ 22
 */
#define ANGLE_MAX_RAD           22.0f
#define ANGLE_MIN_RAD          -22.0f
/* Flash 保存策略 */
#define ANGLE_SAVE_DELTA_RAD    0.2f
#define ANGLE_SAVE_PERIOD_MS    2000U
#define ANGLE_STOP_SAVE_MS      500U

typedef struct
{
	RC_ctrl_t chassis_rc;
	
	float chassis_vx;
	float chassis_vy;
	float chassis_vz;
	float chassis_ag;
	float motor_speed_set[3];
	float motor_speed_out[3];
	float motor_angle_set[3];
	float lift_calib_speed;
	float lift_calib_target_raw;
	float lift_angle_raw;       // 上电瞬间读取到的单圈角（-pi ~ pi）或调试用
  float lift_angle_total;     // 当前总角度（正常运行时直接来自电机反馈）
  float lift_angle_restore;   // 上电恢复得到的总角度
	uint8_t lift_calib_active;
	uint8_t lift_calib_done;
}control_move_t;

extern control_move_t control_move;
void control_int(void);
int rc_dead_zone(int rc,int dead_zone);
void rc_control_get(void);
void sp_rc_to_chassis(void);
void chassis_speed_set(void);
float ramp_calc(float target, float current, float step);

/* 上电恢复 */
void control_angle_restore_on_boot(void);

/* 正常运行角度更新：直接使用电机反馈总角度 */
void control_angle_feedback_update(float fb_angle);

/* 掉电保存任务 */
void control_angle_save_task(void);
#endif

