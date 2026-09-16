#include "CONTROL_TASK.h"
#include "arm_math.h"
#include "USB_TASK.h"
#include "w25q64.h"
#include <string.h>
#include <math.h>

control_move_t control_move;
#define RAMP_STEP  1.f

#define PI_F                     3.1415926f
#define TWO_PI_F                 6.2831852f

/* Flash 存储地址：保存一个 float 总角度 */
#define LIFT_ANGLE_FLASH_ADDR    0x001000
#define LIFT_ZERO_FLASH_ADDR     0x002000

#define LIFT_ZERO_MAGIC          0x5A43414CU
#define LIFT_CALIB_ENTER_MS      3000U
#define LIFT_CALIB_HOLD_MS       1200U
#define LIFT_CALIB_DIR           1.0f
#define LIFT_CALIB_SPEED_MAX     1.0f
#define LIFT_CALIB_DEAD_ZONE     80
#define RC_SWITCH_HIGH_TH        1600
#define RC_SWITCH_LOW_TH         400
#define RC_SWITCH_MID_MIN        900
#define RC_SWITCH_MID_MAX        1100

typedef struct
{
	uint32_t magic;
	float zero_raw;
	uint32_t crc;
} lift_zero_store_t;

/* 保存策略 */
#define LIFT_SAVE_DELTA_RAD      0.2f
#define LIFT_SAVE_PERIOD_MS      500U

/* =========================
 * 角度恢复相关变量
 * ========================= */
static float lift_angle_offset = 0.0f;       // 上电后恢复出来的角度偏移
static float lift_angle_total = 0.0f;        // 当前真实总角度 = Position + offset
static float lift_angle_saved = 0.0f;        // 上次保存到Flash的总角度
static uint32_t lift_angle_save_tick = 0U;   // 上次保存时间
static float lift_zero_raw = 0.0f;           // 机械零点对应的单圈原始角
static uint8_t lift_zero_valid = 0U;
static uint32_t lift_calib_update_tick = 0U;
static uint8_t lift_key8_last_state = 0U;
static uint8_t lift_enter_pending = 0U;
static uint8_t lift_save_pending = 0U;

/* =========================
 * 内部函数声明
 * ========================= */
static uint8_t LiftAngle_Save(float angle);
static uint8_t LiftAngle_Read(float *angle);
static uint8_t LiftZero_Save(float zero_raw);
static uint8_t LiftZero_Read(float *zero_raw);
static uint32_t LiftZero_CalcCRC(const lift_zero_store_t *record);
static float restore_total_angle(float raw_now, float saved_total, float zero_raw);
static uint8_t rc_is_high(uint16_t value);
static uint8_t rc_is_low(uint16_t value);
static uint8_t rc_is_mid(uint16_t value);
static uint8_t rc_key8_state(uint16_t value);
static void lift_angle_init(void);
static void lift_angle_update(void);
static float lift_target_to_raw(float total_target);
static void lift_calibration_process(void);
static void lift_calibration_enter(void);
static void lift_calibration_exit(uint8_t save_zero);

void CONTROL_TASK(void const * argument)
{
	HAL_Delay(50);

	control_int();
	lift_angle_init();

	for(;;)
    {
		rc_control_get();
		sp_rc_to_chassis();
		chassis_speed_set();
		lift_calibration_process();

		/* 更新当前真实总角度，并按条件保存 */
		lift_angle_update();

		osDelay(1);
	}
}

void control_int(void)
{
	memset(&control_move, 0, sizeof(control_move));
	control_move.chassis_rc.L_X = RC_MID;
	control_move.chassis_rc.L_Y = RC_MID;
	control_move.chassis_rc.R_X = RC_MID;
	control_move.chassis_rc.L_Y = RC_MID;

	for(int i = 0; i < 3; i++)
    {
        control_move.motor_speed_out[i] = 0.0f;
    }

	lift_angle_offset = 0.0f;
	lift_angle_total = 0.0f;
	lift_angle_saved = 0.0f;
	lift_angle_save_tick = HAL_GetTick();
	lift_zero_raw = 0.0f;
	lift_zero_valid = 0U;
	lift_calib_update_tick = HAL_GetTick();
	lift_key8_last_state = 2U;
	lift_enter_pending = 0U;
	lift_save_pending = 0U;
	control_move.lift_calib_speed = 0.0f;
	control_move.lift_calib_target_raw = 0.0f;
	control_move.lift_calib_active = 0U;
	control_move.lift_calib_done = 1U;
}

int rc_dead_zone(int rc,int dead_zone)
{
	if(rc<=RC_MID+dead_zone && rc>=RC_MID-dead_zone)
		rc=RC_MID;
	else
		rc=rc;

	return rc;
}

void rc_control_get(void)
{
	control_move.chassis_rc.L_X = rc_dead_zone(RC_ctrl.L_X,DEAD_ZONE);
	control_move.chassis_rc.L_Y = rc_dead_zone(RC_ctrl.L_Y,DEAD_ZONE);
	control_move.chassis_rc.R_X = rc_dead_zone(RC_ctrl.R_X,DEAD_ZONE);
	control_move.chassis_rc.R_Y = rc_dead_zone(RC_ctrl.R_Y,DEAD_ZONE);
}

void sp_rc_to_chassis(void)
{
	if (control_move.lift_calib_active)
	{
		control_move.chassis_vx = 0.0f;
		control_move.chassis_vy = 0.0f;
		control_move.chassis_vz = 0.0f;
		control_move.chassis_ag = lift_angle_total;
		return;
	}

	if(RC_flag.pc_flag == 1)
	{
		control_move.chassis_vx = -usb_crl.r1*(RC_MAX-RC_MID)/25000.f;
		control_move.chassis_vy = usb_crl.r2*(RC_MAX-RC_MID)/6500.f;
		control_move.chassis_vz = -usb_crl.l1*(RC_MAX-RC_MID)/600000.f;
		control_move.chassis_ag = -usb_crl.p*22.f/1000.f;
	}
	else
	{
		control_move.chassis_vx = -((float)control_move.chassis_rc.R_X-RC_MID) * RC_CHANGE_SP/6.f;
		control_move.chassis_vy = ((float)control_move.chassis_rc.R_Y-RC_MID) * RC_CHANGE_SP*1.f;
		control_move.chassis_vz = -((float)control_move.chassis_rc.L_X-RC_MID) * RC_CHANGE_SP/100.f;
		control_move.chassis_ag = -((float)RC_ctrl.L_Y-RC_MIN)*22.f/((RC_MAX - RC_MID)*2.f);

	}
}

void chassis_speed_set(void)
{
    float target_speed[3];

		if (control_move.lift_calib_active)
		{
				for (int i = 0; i < 3; i++)
				{
						control_move.motor_speed_out[i] = 0.0f;
				}
				control_move.motor_angle_set[0] = lift_target_to_raw(lift_angle_total);
				return;
		}

    target_speed[0] = control_move.chassis_vy * 0
                    - control_move.chassis_vx
                    + ZHONGXINJU * control_move.chassis_vz;

    target_speed[1] = -control_move.chassis_vy * arm_cos_f32(30.0f)
                    - control_move.chassis_vx * arm_cos_f32(60.0f)
                    + ZHONGXINJU * control_move.chassis_vz;

    target_speed[2] =  control_move.chassis_vy * arm_cos_f32(30.0f)
                    - control_move.chassis_vx * arm_cos_f32(60.0f)
                    + ZHONGXINJU * control_move.chassis_vz;

    for(int i = 0; i < 3; i++)
    {
        control_move.motor_speed_out[i] =
            ramp_calc(target_speed[i],
                      control_move.motor_speed_out[i],
                      RAMP_STEP);
    }

    /* 关键：
       目标总角度 -> 底层原始角度坐标
       底层如果用 motor_angle_set[0] 和 Position 做误差，
       必须减去 offset，才能保证误差等于“总角度误差” */
    control_move.motor_angle_set[0] = lift_target_to_raw(control_move.chassis_ag);
}

float ramp_calc(float target, float current, float step)
{
    if(current < target)
    {
        current += step;
        if(current > target)
            current = target;
    }
    else if(current > target)
    {
        current -= step;
        if(current < target)
            current = target;
    }
    return current;
}

static uint8_t rc_is_high(uint16_t value)
{
	return (value >= RC_SWITCH_HIGH_TH) ? 1U : 0U;
}

static uint8_t rc_is_low(uint16_t value)
{
	return (value <= RC_SWITCH_LOW_TH) ? 1U : 0U;
}

static uint8_t rc_is_mid(uint16_t value)
{
	return ((value >= RC_SWITCH_MID_MIN) && (value <= RC_SWITCH_MID_MAX)) ? 1U : 0U;
}

static uint8_t rc_key8_state(uint16_t value)
{
	if (rc_is_high(value))
	{
		return 3U;
	}
	if (rc_is_low(value))
	{
		return 1U;
	}
	if (rc_is_mid(value))
	{
		return 2U;
	}
	return 0U;
}

/* =========================================================
 * 上电初始化
 *
 * 1. 当前 Position 在重启后是单圈角 raw_now (-pi ~ pi)
 * 2. Flash 里保存的是上次断电前总角度 saved_total
 * 3. restore_total = raw_now + k*2pi，取最接近 saved_total 的那个
 * 4. offset = restore_total - raw_now
 * 5. 以后本次上电期间：
 *    真实总角度 = Position + offset
 * ========================================================= */
static void lift_angle_init(void)
{
	float raw_now = chassis_move.speed_motor[0].Position;
	float saved_total = 0.0f;
	float restore_total = 0.0f;

	lift_zero_valid = LiftZero_Read(&lift_zero_raw);
	if (lift_zero_valid == 0U)
	{
		lift_zero_raw = raw_now;
	}

	if (LiftAngle_Read(&saved_total))
	{
		restore_total = restore_total_angle(raw_now, saved_total, lift_zero_raw);
		lift_angle_offset = restore_total - raw_now;
		lift_angle_total = raw_now + lift_angle_offset;
		lift_angle_saved = lift_angle_total;
	}
	else
	{
		lift_angle_total = raw_now - lift_zero_raw;
		lift_angle_offset = lift_angle_total - raw_now;
		lift_angle_saved = lift_angle_total;
	}

	control_move.lift_angle_raw = raw_now;
	control_move.lift_angle_total = lift_angle_total;
	control_move.lift_angle_restore = lift_angle_total;
	lift_angle_save_tick = HAL_GetTick();
}

/* =========================================================
 * 运行时更新
 *
 * 本次上电周期内，始终认为：
 * 真实总角度 = Position + offset
 *
 * 并按条件把“真实总角度”保存到 Flash
 * ========================================================= */
static void lift_angle_update(void)
{
	float pos_now = chassis_move.speed_motor[0].Position;
	uint32_t now_tick = HAL_GetTick();

	lift_angle_total = pos_now + lift_angle_offset;
	control_move.lift_angle_total = lift_angle_total;

	if ((control_move.lift_calib_active == 0U) &&
		(fabsf(lift_angle_total - lift_angle_saved) >= LIFT_SAVE_DELTA_RAD) &&
		((now_tick - lift_angle_save_tick) >= LIFT_SAVE_PERIOD_MS))
	{
		if (LiftAngle_Save(lift_angle_total))
		{
			lift_angle_saved = lift_angle_total;
			lift_angle_save_tick = now_tick;
		}
	}
}

/* =========================================================
 * 目标总角度 -> 底层原始角度目标
 *
 * 底层误差：
 *    motor_angle_set[0] - Position
 *
 * 希望它等于：
 *    目标总角度 - 真实总角度
 *
 * 又因为：
 *    真实总角度 = Position + offset
 *
 * 所以：
 *    motor_angle_set[0] = 目标总角度 - offset
 * ========================================================= */
static float lift_target_to_raw(float total_target)
{
	return total_target - lift_angle_offset;
}

/* =========================================================
 * 从单圈角恢复到总角
 *
 * 例如：
 * raw_now = 1.283
 * saved_total = -5.000
 * 则取：
 * 1.283 - 2pi = -5.000
 * ========================================================= */
static float restore_total_angle(float raw_now, float saved_total, float zero_raw)
{
	int k;
	float candidate;
	float best_angle;
	float err;
	float min_err;
	float relative_now;

	relative_now = raw_now - zero_raw;
	best_angle = relative_now;
	min_err = fabsf(relative_now - saved_total);

	for (k = -10; k <= 10; k++)
	{
		candidate = relative_now + (float)k * TWO_PI_F;
		err = fabsf(candidate - saved_total);

		if (err < min_err)
		{
			min_err = err;
			best_angle = candidate;
		}
	}

	return best_angle;
}

static uint32_t LiftZero_CalcCRC(const lift_zero_store_t *record)
{
	const uint8_t *p = (const uint8_t *)record;
	uint32_t crc = 0U;
	uint32_t i;

	for (i = 0U; i < (uint32_t)(sizeof(lift_zero_store_t) - sizeof(uint32_t)); i++)
	{
		crc = (crc << 5) - crc + p[i];
	}

	return crc;
}

static uint8_t LiftZero_Save(float zero_raw)
{
	lift_zero_store_t record;
	uint32_t sector_addr;
	W25Q64_Status_t ret;

	record.magic = LIFT_ZERO_MAGIC;
	record.zero_raw = zero_raw;
	record.crc = LiftZero_CalcCRC(&record);

	sector_addr = LIFT_ZERO_FLASH_ADDR & (~0xFFFU);

	ret = W25Q64_EraseSector4K(sector_addr);
	if (ret != W25Q64_OK)
	{
		return 0U;
	}

	ret = W25Q64_WriteBuffer(LIFT_ZERO_FLASH_ADDR, (uint8_t *)&record, sizeof(record));
	if (ret != W25Q64_OK)
	{
		return 0U;
	}

	return 1U;
}

static uint8_t LiftZero_Read(float *zero_raw)
{
	lift_zero_store_t record;
	W25Q64_Status_t ret;

	if (zero_raw == 0)
	{
		return 0U;
	}

	ret = W25Q64_Read(LIFT_ZERO_FLASH_ADDR, (uint8_t *)&record, sizeof(record));
	if (ret != W25Q64_OK)
	{
		*zero_raw = 0.0f;
		return 0U;
	}

	if ((record.magic != LIFT_ZERO_MAGIC) ||
		(record.crc != LiftZero_CalcCRC(&record)))
	{
		*zero_raw = 0.0f;
		return 0U;
	}

	*zero_raw = record.zero_raw;
	return 1U;
}

static void lift_calibration_enter(void)
{
	control_move.lift_calib_active = 1U;
	control_move.lift_calib_done = 1U;
	control_move.lift_calib_speed = 0.0f;
	control_move.lift_calib_target_raw = chassis_move.speed_motor[0].Position;
	lift_calib_update_tick = HAL_GetTick();
	lift_enter_pending = 0U;
	lift_save_pending = 0U;
}

static void lift_calibration_exit(uint8_t save_zero)
{
	float raw_now = chassis_move.speed_motor[0].Position;

	if (save_zero != 0U)
	{
		lift_zero_raw = raw_now;
		lift_zero_valid = LiftZero_Save(lift_zero_raw);
		lift_angle_offset = -raw_now;
		lift_angle_total = 0.0f;
		lift_angle_saved = 0.0f;
		LiftAngle_Save(0.0f);
		control_move.lift_angle_restore = 0.0f;
	}
	else
	{
		lift_angle_total = raw_now + lift_angle_offset;
	}

	control_move.lift_angle_raw = raw_now;
	control_move.lift_angle_total = lift_angle_total;
	control_move.lift_calib_speed = 0.0f;
	control_move.lift_calib_target_raw = raw_now;
	control_move.lift_calib_active = 0U;
	lift_angle_save_tick = HAL_GetTick();
	lift_enter_pending = 0U;
	lift_save_pending = 0U;
}

static void lift_calibration_process(void)
{
	uint32_t now_tick = HAL_GetTick();
	int ry_err;
	float dt_s;
	float calib_cmd;
	uint8_t key8_state;

	key8_state = rc_key8_state(RC_ctrl.KEY8);

	if (control_move.lift_calib_active == 0U)
	{
		if ((lift_key8_last_state == 2U) && (key8_state == 3U))
		{
			lift_enter_pending = 1U;
		}
		else if ((lift_enter_pending == 1U) && (key8_state == 2U))
		{
			lift_calibration_enter();
		}
		else if (key8_state == 1U)
		{
			lift_enter_pending = 0U;
		}
		lift_key8_last_state = key8_state;
		return;
	}

	dt_s = (float)(now_tick - lift_calib_update_tick) / 1000.0f;
	lift_calib_update_tick = now_tick;
	if (dt_s < 0.0f)
	{
		dt_s = 0.0f;
	}
	if (dt_s > 0.05f)
	{
		dt_s = 0.05f;
	}

	ry_err = (int)control_move.chassis_rc.R_Y - (int)RC_MID;
	if ((ry_err <= LIFT_CALIB_DEAD_ZONE) && (ry_err >= -LIFT_CALIB_DEAD_ZONE))
	{
		control_move.lift_calib_speed = 0.0f;
	}
	else
	{
		control_move.lift_calib_speed =
			LIFT_CALIB_DIR * ((float)ry_err / (float)(RC_MAX - RC_MID)) * LIFT_CALIB_SPEED_MAX;
	}

	calib_cmd = control_move.lift_calib_speed;
	control_move.lift_calib_target_raw += calib_cmd * dt_s;
	control_move.motor_angle_set[0] = control_move.lift_calib_target_raw;

	if ((lift_key8_last_state == 2U) && (key8_state == 1U))
	{
		lift_save_pending = 1U;
	}
	else if ((lift_save_pending == 1U) && (key8_state == 2U))
	{
		lift_calibration_exit(1U);
	}
	else if (key8_state == 3U)
	{
		lift_save_pending = 0U;
	}
	lift_key8_last_state = key8_state;
}

/* =========================================================
 * 保存总角度到 Flash
 *
 * 说明：
 * - 这里只存一个 float
 * - 为了简单可靠，先擦除所在 4K sector，再写
 * ========================================================= */
static uint8_t LiftAngle_Save(float angle)
{
	uint32_t sector_addr;
	W25Q64_Status_t ret;

	sector_addr = LIFT_ANGLE_FLASH_ADDR & (~0xFFFU);

	ret = W25Q64_EraseSector4K(sector_addr);
	if (ret != W25Q64_OK)
	{
		return 0;
	}

	ret = W25Q64_WriteBuffer(LIFT_ANGLE_FLASH_ADDR, (uint8_t *)&angle, sizeof(angle));
	if (ret != W25Q64_OK)
	{
		return 0;
	}

	return 1;
}

/* =========================================================
 * 从 Flash 读取总角度
 * ========================================================= */
static uint8_t LiftAngle_Read(float *angle)
{
	W25Q64_Status_t ret;
	uint32_t raw = 0U;

	if (angle == 0)
	{
		return 0;
	}

	ret = W25Q64_Read(LIFT_ANGLE_FLASH_ADDR, (uint8_t *)angle, sizeof(*angle));
	if (ret != W25Q64_OK)
	{
		*angle = 0.0f;
		return 0;
	}

	memcpy(&raw, angle, sizeof(raw));
	if (raw == 0xFFFFFFFFU)
	{
		*angle = 0.0f;
		return 0;
	}

	return 1;
}

