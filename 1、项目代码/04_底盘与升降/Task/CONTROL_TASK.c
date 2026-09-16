#include "CONTROL_TASK.h"
#include <string.h>

control_move_t control_move;

void CONTROL_TASK(void const * argument)
{
	control_int();

	for (;;)
	{
		osDelay(10);
	}
}

void control_int(void)
{
	memset(&control_move, 0, sizeof(control_move));
	control_move.chassis_rc.L_X = RC_MID;
	control_move.chassis_rc.L_Y = RC_MID;
	control_move.chassis_rc.R_X = RC_MID;
	control_move.chassis_rc.R_Y = RC_MID;
}

int rc_dead_zone(int rc, int dead_zone)
{
	if ((rc <= RC_MID + dead_zone) && (rc >= RC_MID - dead_zone))
	{
		return RC_MID;
	}

	return rc;
}

void rc_control_get(void)
{
	/* Legacy RC control is disabled in this build. */
}

void sp_rc_to_chassis(void)
{
	/* ESP32 UART7 packets own chassis and lift control. */
}

void chassis_speed_set(void)
{
	/* CAN1 lift output has moved to CHASSIS_TASK.c. */
}

float ramp_calc(float target, float current, float step)
{
	if (current < target)
	{
		current += step;
		if (current > target)
		{
			current = target;
		}
	}
	else if (current > target)
	{
		current -= step;
		if (current < target)
		{
			current = target;
		}
	}

	return current;
}

void control_angle_restore_on_boot(void)
{
}

void control_angle_feedback_update(float fb_angle)
{
	control_move.lift_angle_total = fb_angle;
}

void control_angle_save_task(void)
{
}
