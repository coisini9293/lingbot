#include "CHASSIS_TASK.h"
#include "usart.h"
#include "FreeRTOS.h"
#include "task.h"
#include <string.h>

chassis_move_t chassis_move;
volatile uint8_t arm_motor_feedback_ready[ARM_MOTOR_NUM];
volatile uint32_t arm_motor_feedback_tick[ARM_MOTOR_NUM];

volatile uint16_t arm_feedback_ready_mask = 0U;
volatile uint16_t arm_enabled_mask = 0U;
volatile uint16_t arm_fault_mask = 0U;
volatile uint8_t arm_pot_calibrated = 0U;
volatile uint8_t arm_teleop_link_active = 0U;
volatile uint16_t arm_pot_valid_mask = 0U;
volatile uint16_t arm_pot_runtime_fault_mask = 0U;
volatile uint32_t arm_uart_valid_frame_count = 0U;
volatile uint32_t arm_uart_crc_error_count = 0U;
volatile uint32_t arm_uart_overflow_count = 0U;
volatile uint32_t arm_can_tx_error_count[ARM_CAN_NUM] = {0U, 0U};
volatile uint32_t arm_motor_rehome_count[ARM_MOTOR_NUM];
volatile float arm_position_error_rad[ARM_MOTOR_NUM];
volatile float arm_hold_torque_ff_nm[ARM_MOTOR_NUM];
volatile uint16_t arm_position_reached_mask = 0U;
volatile uint16_t arm_hold_integrator_active_mask = 0U;

static float arm_home_position[ARM_MOTOR_NUM];
static float arm_pot_anchor_position[ARM_MOTOR_NUM];
static float arm_requested_position[ARM_MOTOR_NUM];
static float arm_applied_position[ARM_MOTOR_NUM];
static uint8_t arm_home_valid[ARM_MOTOR_NUM];
static uint8_t arm_pot_anchor_valid[ARM_MOTOR_NUM];
static uint8_t arm_motor_was_enabled[ARM_MOTOR_NUM];
static uint32_t arm_last_enable_tick[ARM_MOTOR_NUM];

static int32_t arm_pot_relative_delta[ARM_MOTOR_NUM];
static uint16_t arm_pot_center_adc[ARM_MOTOR_NUM];
static uint16_t arm_pot_center_reference_adc[ARM_MOTOR_NUM];
static int16_t arm_pot_startup_delta_samples
	[ARM_MOTOR_NUM][ARM_POT_CENTER_SAMPLE_COUNT];
static uint16_t arm_pot_last_accepted_adc[ARM_MOTOR_NUM];
static uint16_t arm_pot_median_history[ARM_MOTOR_NUM][ARM_POT_MEDIAN_SAMPLE_COUNT];
static uint8_t arm_pot_median_count[ARM_MOTOR_NUM];
static uint8_t arm_pot_median_write_index[ARM_MOTOR_NUM];
static uint16_t arm_pot_center_samples = 0U;
static uint32_t arm_pot_last_tick = 0U;

/* Change an entry to -1.0f if that physical joint needs reversed motion. */
static const float arm_joint_direction[ARM_MOTOR_NUM] =
{
	/* P0..P6: CAN1 left arm; P3, P5 and P6 are reversed. */
	1.0f, 1.0f, 1.0f, -1.0f, 1.0f, -1.0f, -1.0f,
	/* P7..P13: CAN2 right arm; P13 is reversed. */
	1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, -1.0f
};

/* Per-joint output slew remains available for later mechanical tuning. */
static const float arm_joint_max_speed_rad_s[ARM_MOTOR_NUM] =
{
	ARM_DEFAULT_MAX_SPEED_RAD_S, ARM_DEFAULT_MAX_SPEED_RAD_S,
	ARM_DEFAULT_MAX_SPEED_RAD_S, ARM_DEFAULT_MAX_SPEED_RAD_S,
	ARM_DEFAULT_MAX_SPEED_RAD_S, ARM_DEFAULT_MAX_SPEED_RAD_S,
	ARM_DEFAULT_MAX_SPEED_RAD_S,
	ARM_DEFAULT_MAX_SPEED_RAD_S, ARM_DEFAULT_MAX_SPEED_RAD_S,
	ARM_DEFAULT_MAX_SPEED_RAD_S, ARM_DEFAULT_MAX_SPEED_RAD_S,
	ARM_DEFAULT_MAX_SPEED_RAD_S, ARM_DEFAULT_MAX_SPEED_RAD_S,
	ARM_DEFAULT_MAX_SPEED_RAD_S
};

/*
 * MIT gains are transmitted in every command frame; they are not persistent
 * motor-register settings. Keep them per joint so commissioning one loaded
 * joint does not unexpectedly change the other thirteen joints.
 */
static const float arm_joint_kp[ARM_MOTOR_NUM] =
{
	ARM_TELEOP_KP, ARM_TELEOP_KP, ARM_TELEOP_KP, ARM_TELEOP_KP,
	ARM_TELEOP_KP, ARM_TELEOP_KP, ARM_TELEOP_KP,
	ARM_TELEOP_KP, ARM_TELEOP_KP, ARM_TELEOP_KP, ARM_TELEOP_KP,
	ARM_TELEOP_KP, ARM_TELEOP_KP, ARM_TELEOP_KP
};

static const float arm_joint_kd[ARM_MOTOR_NUM] =
{
	ARM_TELEOP_KD, ARM_TELEOP_KD, ARM_TELEOP_KD, ARM_TELEOP_KD,
	ARM_TELEOP_KD, ARM_TELEOP_KD, ARM_TELEOP_KD,
	ARM_TELEOP_KD, ARM_TELEOP_KD, ARM_TELEOP_KD, ARM_TELEOP_KD,
	ARM_TELEOP_KD, ARM_TELEOP_KD, ARM_TELEOP_KD
};

/*
 * Units: N*m/(rad*s) and N*m. Joint2 on each arm has more compensation
 * authority because it is the historically identified load-bearing joint.
 * Raise these values only after checking measured torque and temperature.
 */
static const float arm_joint_hold_ki[ARM_MOTOR_NUM] =
{
	1.0f, 3.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f,
	1.0f, 3.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f
};

static const float arm_joint_hold_torque_limit_nm[ARM_MOTOR_NUM] =
{
	2.0f, 5.0f, 2.0f, 2.0f, 2.0f, 2.0f, 2.0f,
	2.0f, 5.0f, 2.0f, 2.0f, 2.0f, 2.0f, 2.0f
};

static uint8_t esp32_uart_rx_ring[ESP32_UART_RX_RING_SIZE];
static volatile uint16_t esp32_uart_rx_head = 0U;
static volatile uint16_t esp32_uart_rx_tail = 0U;
static uint8_t esp32_uart_rx_byte = 0U;
static uint8_t esp32_line[ESP32_UART_LINE_SIZE];
static uint16_t esp32_line_length = 0U;

typedef struct
{
	uint8_t ready;
	int16_t state;
	float position;
	float velocity;
	float torque;
} arm_feedback_snapshot_t;

static void arm_enable_all_once(void);
static void arm_enable_index(uint8_t index);
static void arm_retry_enable(uint8_t index, uint32_t now);
static void arm_capture_home_positions(void);
static void arm_apply_control(void);
static void arm_hold_last_targets(void);
static void arm_reset_pot_calibration(void);
static void arm_check_teleop_timeout(void);
static uint8_t arm_filter_pot_samples(const uint16_t *input, uint16_t *output);
static int32_t arm_sort_and_get_startup_median(uint8_t index);
static void arm_update_target_from_adc(uint8_t index, uint16_t adc);
static uint8_t arm_pot_sample_is_valid(uint8_t index, uint16_t adc);
static int32_t arm_adc_circular_delta(uint16_t adc, uint16_t reference);
static uint16_t arm_adc_wrap_value(int32_t value);
static float arm_delta_to_offset(uint8_t index, int32_t delta);
static float arm_apply_joint_limits(uint8_t index, float target);
static float arm_slew(float current, float target, float max_step);
static float arm_abs_float(float value);
static float arm_clamp_float(float value, float minimum, float maximum);
static void arm_reset_hold_compensation(uint8_t index);
static float arm_update_hold_compensation(uint8_t index,
	                                      arm_feedback_snapshot_t feedback,
	                                      uint16_t *active_mask);
static uint8_t arm_index_is_can1(uint8_t index);
static uint8_t arm_motor_state_is_usable(int16_t state);
static arm_feedback_snapshot_t arm_get_feedback_snapshot(uint8_t index);
static uint8_t arm_send_position(uint8_t index, float position, float torque_ff);

static void esp32_uart_start_rx(void);
static void esp32_uart_ensure_rx(void);
static void esp32_uart_push_from_isr(uint8_t byte);
static uint8_t esp32_uart_read_byte(uint8_t *byte);
static void esp32_process_rx(void);
static void esp32_push_parser_byte(uint8_t byte);
static void esp32_process_line(const uint8_t *data, uint16_t length);
static uint8_t esp32_parse_pot_frame(const uint8_t *data, uint16_t length);
static uint8_t esp32_line_equal(const uint8_t *data, uint16_t length,
	                            const char *text);
static uint8_t esp32_hex_nibble(uint8_t value, uint8_t *nibble);
static uint16_t esp32_crc16_ccitt(const uint8_t *data, uint16_t length);

void CHASSIS_TASK(void const *argument)
{
	TickType_t last_wake_time;

	(void)argument;
	osDelay(1000U);
	chassis_int();
	esp32_uart_start_rx();
	arm_enable_all_once();
	last_wake_time = xTaskGetTickCount();

	for (;;)
	{
		esp32_uart_ensure_rx();
		esp32_process_rx();
		arm_capture_home_positions();
		arm_check_teleop_timeout();
		arm_apply_control();
		vTaskDelayUntil(&last_wake_time, pdMS_TO_TICKS(ARM_CONTROL_PERIOD_MS));
	}
}

void chassis_int(void)
{
	motor_max_int();
	motor_id_int();
	bsp_can_init();
}

void motor_id_int(void)
{
	uint8_t local_index;

	for (local_index = 0U; local_index < ARM_PER_CAN_MOTOR_NUM; local_index++)
	{
		chassis_move.arm_motor[ARM_LEFT_BASE_INDEX + local_index].CONTROL_ID =
			(int32_t)(ARM_MOTOR_CAN_ID_BASE + local_index);
		chassis_move.arm_motor[ARM_LEFT_BASE_INDEX + local_index].MASTER_ID =
			(int32_t)(ARM_MOTOR_MASTER_ID_BASE + local_index);

		chassis_move.arm_motor[ARM_RIGHT_BASE_INDEX + local_index].CONTROL_ID =
			(int32_t)(ARM_MOTOR_CAN_ID_BASE + local_index);
		chassis_move.arm_motor[ARM_RIGHT_BASE_INDEX + local_index].MASTER_ID =
			(int32_t)(ARM_MOTOR_MASTER_ID_BASE + local_index);
	}
}

void motor_max_int(void)
{
	uint8_t index;

	memset(&chassis_move, 0, sizeof(chassis_move));
	memset(arm_home_position, 0, sizeof(arm_home_position));
	memset(arm_pot_anchor_position, 0, sizeof(arm_pot_anchor_position));
	memset(arm_requested_position, 0, sizeof(arm_requested_position));
	memset(arm_applied_position, 0, sizeof(arm_applied_position));
	memset(arm_home_valid, 0, sizeof(arm_home_valid));
	memset(arm_pot_anchor_valid, 0, sizeof(arm_pot_anchor_valid));
	memset(arm_motor_was_enabled, 0, sizeof(arm_motor_was_enabled));
	memset((void *)arm_motor_rehome_count, 0, sizeof(arm_motor_rehome_count));
	memset(arm_last_enable_tick, 0, sizeof(arm_last_enable_tick));
	memset(arm_pot_relative_delta, 0, sizeof(arm_pot_relative_delta));
	memset(arm_pot_center_adc, 0, sizeof(arm_pot_center_adc));
	memset(arm_pot_center_reference_adc, 0,
	       sizeof(arm_pot_center_reference_adc));
	memset(arm_pot_startup_delta_samples, 0,
	       sizeof(arm_pot_startup_delta_samples));
	memset(arm_pot_last_accepted_adc, 0,
	       sizeof(arm_pot_last_accepted_adc));
	memset(arm_pot_median_history, 0, sizeof(arm_pot_median_history));
	memset(arm_pot_median_count, 0, sizeof(arm_pot_median_count));
	memset(arm_pot_median_write_index, 0, sizeof(arm_pot_median_write_index));
	memset((void *)arm_position_error_rad, 0, sizeof(arm_position_error_rad));
	memset((void *)arm_hold_torque_ff_nm, 0, sizeof(arm_hold_torque_ff_nm));

	for (index = 0U; index < ARM_MOTOR_NUM; index++)
	{
		chassis_move.arm_motor[index].P_MAX = ARM_MOTOR_P_MAX;
		chassis_move.arm_motor[index].V_MAX = ARM_MOTOR_V_MAX;
		chassis_move.arm_motor[index].T_MAX = ARM_MOTOR_T_MAX;
		arm_motor_feedback_ready[index] = 0U;
		arm_motor_feedback_tick[index] = 0U;
	}

	arm_feedback_ready_mask = 0U;
	arm_enabled_mask = 0U;
	arm_fault_mask = 0U;
	arm_pot_calibrated = 0U;
	arm_teleop_link_active = 0U;
	arm_pot_valid_mask = 0U;
	arm_pot_runtime_fault_mask = 0U;
	arm_pot_center_samples = 0U;
	arm_pot_last_tick = 0U;
	arm_position_reached_mask = 0U;
	arm_hold_integrator_active_mask = 0U;
}

static uint8_t arm_index_is_can1(uint8_t index)
{
	return (index < ARM_RIGHT_BASE_INDEX) ? 1U : 0U;
}

static void arm_enable_index(uint8_t index)
{
	if (index >= ARM_MOTOR_NUM)
	{
		return;
	}

	if (arm_index_is_can1(index) != 0U)
	{
		motor_enable_can1(&chassis_move.arm_motor[index]);
	}
	else
	{
		motor_enable_can2(&chassis_move.arm_motor[index]);
	}
	arm_last_enable_tick[index] = HAL_GetTick();
}

static void arm_enable_all_once(void)
{
	uint8_t local_index;

	/* Alternate buses so neither TX FIFO receives a burst larger than seven frames. */
	for (local_index = 0U; local_index < ARM_PER_CAN_MOTOR_NUM; local_index++)
	{
		arm_enable_index((uint8_t)(ARM_LEFT_BASE_INDEX + local_index));
		arm_enable_index((uint8_t)(ARM_RIGHT_BASE_INDEX + local_index));
		osDelay(3U);
	}
}

static void arm_retry_enable(uint8_t index, uint32_t now)
{
	if ((now - arm_last_enable_tick[index]) >= ARM_MOTOR_ENABLE_RETRY_MS)
	{
		arm_enable_index(index);
	}
}

static uint8_t arm_motor_state_is_usable(int16_t state)
{
	return ((state == ARM_MOTOR_STATE_DISABLED) ||
			(state == ARM_MOTOR_STATE_ENABLED)) ? 1U : 0U;
}

static arm_feedback_snapshot_t arm_get_feedback_snapshot(uint8_t index)
{
	arm_feedback_snapshot_t snapshot;
	volatile motor_info_t *motor;
	uint32_t feedback_tick;

	memset(&snapshot, 0, sizeof(snapshot));
	if (index >= ARM_MOTOR_NUM)
	{
		return snapshot;
	}

	motor = (volatile motor_info_t *)&chassis_move.arm_motor[index];
	taskENTER_CRITICAL();
	snapshot.ready = arm_motor_feedback_ready[index];
	feedback_tick = arm_motor_feedback_tick[index];
	snapshot.state = motor->State;
	snapshot.position = motor->Position;
	snapshot.velocity = motor->Velocity;
	snapshot.torque = motor->Torque;
	taskEXIT_CRITICAL();

	if ((snapshot.ready != 0U) &&
		((HAL_GetTick() - feedback_tick) > ARM_FEEDBACK_TIMEOUT_MS))
	{
		snapshot.ready = 0U;
	}
	return snapshot;
}

static void arm_capture_home_positions(void)
{
	uint8_t index;

	for (index = 0U; index < ARM_MOTOR_NUM; index++)
	{
		arm_feedback_snapshot_t feedback = arm_get_feedback_snapshot(index);

		if ((arm_home_valid[index] == 0U) &&
			(feedback.ready != 0U) &&
			(arm_motor_state_is_usable(feedback.state) != 0U))
		{
			/* The first valid feedback position is this power cycle's relative zero. */
			arm_home_position[index] = feedback.position;
			arm_requested_position[index] = feedback.position;
			arm_applied_position[index] = feedback.position;
			arm_reset_hold_compensation(index);
			arm_home_valid[index] = 1U;
		}
		if ((arm_pot_calibrated != 0U) &&
			(arm_pot_anchor_valid[index] == 0U) &&
			(feedback.ready != 0U) &&
			(arm_motor_state_is_usable(feedback.state) != 0U))
		{
			int32_t delta = arm_adc_circular_delta(
				arm_pot_last_accepted_adc[index], arm_pot_center_adc[index]);
			float current_offset = arm_delta_to_offset(index, delta);

			/* Rejoin without a jump while retaining the original potentiometer zero. */
			arm_pot_anchor_position[index] = feedback.position - current_offset;
			arm_requested_position[index] = feedback.position;
			arm_applied_position[index] = feedback.position;
			arm_reset_hold_compensation(index);
			arm_pot_anchor_valid[index] = 1U;
		}
	}
}

static void arm_hold_last_targets(void)
{
	uint8_t index;

	for (index = 0U; index < ARM_MOTOR_NUM; index++)
	{
		if (arm_home_valid[index] != 0U)
		{
			arm_requested_position[index] = arm_applied_position[index];
		}
	}
}

static void arm_reset_pot_calibration(void)
{
	memset(arm_pot_relative_delta, 0, sizeof(arm_pot_relative_delta));
	memset(arm_pot_center_adc, 0, sizeof(arm_pot_center_adc));
	memset(arm_pot_center_reference_adc, 0,
	       sizeof(arm_pot_center_reference_adc));
	memset(arm_pot_startup_delta_samples, 0,
	       sizeof(arm_pot_startup_delta_samples));
	memset(arm_pot_last_accepted_adc, 0,
	       sizeof(arm_pot_last_accepted_adc));
	memset(arm_pot_anchor_valid, 0, sizeof(arm_pot_anchor_valid));
	memset(arm_pot_median_history, 0, sizeof(arm_pot_median_history));
	memset(arm_pot_median_count, 0, sizeof(arm_pot_median_count));
	memset(arm_pot_median_write_index, 0, sizeof(arm_pot_median_write_index));
	arm_pot_center_samples = 0U;
	arm_pot_calibrated = 0U;
	arm_pot_valid_mask = 0U;
	arm_pot_runtime_fault_mask = 0U;
}

static uint8_t arm_filter_pot_samples(const uint16_t *input, uint16_t *output)
{
	uint8_t index;
	uint8_t all_ready = 1U;

	if ((input == NULL) || (output == NULL))
	{
		return 0U;
	}

	for (index = 0U; index < ARM_MOTOR_NUM; index++)
	{
		uint8_t write_index = arm_pot_median_write_index[index];
		uint16_t sorted[ARM_POT_MEDIAN_SAMPLE_COUNT];
		uint8_t sample;

		arm_pot_median_history[index][write_index] = input[index];
		arm_pot_median_write_index[index] =
			(uint8_t)((write_index + 1U) % ARM_POT_MEDIAN_SAMPLE_COUNT);
		if (arm_pot_median_count[index] < ARM_POT_MEDIAN_SAMPLE_COUNT)
		{
			arm_pot_median_count[index]++;
		}
		if (arm_pot_median_count[index] < ARM_POT_MEDIAN_SAMPLE_COUNT)
		{
			output[index] = input[index];
			all_ready = 0U;
			continue;
		}

		for (sample = 0U; sample < ARM_POT_MEDIAN_SAMPLE_COUNT; sample++)
		{
			sorted[sample] = arm_pot_median_history[index][sample];
		}
		for (sample = 1U; sample < ARM_POT_MEDIAN_SAMPLE_COUNT; sample++)
		{
			uint16_t value = sorted[sample];
			uint8_t insert = sample;

			while ((insert > 0U) && (sorted[insert - 1U] > value))
			{
				sorted[insert] = sorted[insert - 1U];
				insert--;
			}
			sorted[insert] = value;
		}
		output[index] = sorted[ARM_POT_MEDIAN_SAMPLE_COUNT / 2U];
	}
	return all_ready;
}

static int32_t arm_sort_and_get_startup_median(uint8_t index)
{
	uint16_t sample;
	uint16_t lower = (ARM_POT_CENTER_SAMPLE_COUNT - 1U) / 2U;
	uint16_t upper = ARM_POT_CENTER_SAMPLE_COUNT / 2U;

	for (sample = 1U; sample < ARM_POT_CENTER_SAMPLE_COUNT; sample++)
	{
		int16_t value = arm_pot_startup_delta_samples[index][sample];
		uint16_t insert = sample;

		while ((insert > 0U) &&
			(arm_pot_startup_delta_samples[index][insert - 1U] > value))
		{
			arm_pot_startup_delta_samples[index][insert] =
				arm_pot_startup_delta_samples[index][insert - 1U];
			insert--;
		}
		arm_pot_startup_delta_samples[index][insert] = value;
	}

	return ((int32_t)arm_pot_startup_delta_samples[index][lower] +
		(int32_t)arm_pot_startup_delta_samples[index][upper]) / 2;
}

static void arm_check_teleop_timeout(void)
{
	if ((HAL_GetTick() - arm_pot_last_tick) <= ARM_POT_TIMEOUT_MS)
	{
		return;
	}

	if ((arm_pot_calibrated == 0U) && (arm_pot_center_samples > 0U))
	{
		/* Startup zero requires one uninterrupted 3 s sample window. */
		arm_reset_pot_calibration();
		return;
	}

	if (arm_teleop_link_active != 0U)
	{
		arm_teleop_link_active = 0U;
		arm_hold_last_targets();
	}
}

static uint8_t arm_send_position(uint8_t index, float position, float torque_ff)
{
	if (arm_index_is_can1(index) != 0U)
	{
		return motor_mit_control_can1(&chassis_move.arm_motor[index],
		                              position, 0.0f,
		                              arm_joint_kp[index], arm_joint_kd[index],
		                              torque_ff);
	}

	return motor_mit_control_can2(&chassis_move.arm_motor[index],
	                              position, 0.0f,
	                              arm_joint_kp[index], arm_joint_kd[index],
	                              torque_ff);
}

static void arm_apply_control(void)
{
	uint8_t index;
	uint16_t ready_mask = 0U;
	uint16_t enabled_mask = 0U;
	uint16_t fault_mask = 0U;
	uint16_t reached_mask = 0U;
	uint16_t integrator_active_mask = 0U;
	uint32_t now = HAL_GetTick();

	for (index = 0U; index < ARM_MOTOR_NUM; index++)
	{
		arm_feedback_snapshot_t feedback = arm_get_feedback_snapshot(index);
		uint16_t bit = (uint16_t)(1U << index);

		if ((feedback.ready != 0U) &&
			(arm_motor_state_is_usable(feedback.state) != 0U))
		{
			ready_mask |= bit;
		}
		if ((feedback.ready != 0U) &&
			(feedback.state == ARM_MOTOR_STATE_ENABLED))
		{
			enabled_mask |= bit;
		}
		if (((feedback.ready != 0U) &&
			 (arm_motor_state_is_usable(feedback.state) == 0U)) ||
			((arm_home_valid[index] != 0U) && (feedback.ready == 0U)))
		{
			fault_mask |= bit;
		}

		if ((arm_home_valid[index] != 0U) &&
			(arm_motor_was_enabled[index] != 0U) &&
			((feedback.ready == 0U) ||
			 ((feedback.ready != 0U) &&
			  (feedback.state == ARM_MOTOR_STATE_DISABLED))))
		{
			/* Rehome only this motor; the power-on potentiometer zero stays fixed. */
			arm_hold_last_targets();
			arm_reset_hold_compensation(index);
			arm_home_valid[index] = 0U;
			arm_pot_anchor_valid[index] = 0U;
			arm_motor_was_enabled[index] = 0U;
			arm_motor_rehome_count[index]++;
			continue;
		}
		if ((feedback.ready != 0U) &&
			(feedback.state == ARM_MOTOR_STATE_ENABLED))
		{
			arm_motor_was_enabled[index] = 1U;
		}

		if (arm_home_valid[index] == 0U)
		{
			arm_reset_hold_compensation(index);
			if ((feedback.ready == 0U) ||
				(feedback.state == ARM_MOTOR_STATE_DISABLED))
			{
				arm_retry_enable(index, now);
			}
			continue;
		}

		if ((feedback.ready == 0U) ||
			(arm_motor_state_is_usable(feedback.state) == 0U))
		{
			arm_requested_position[index] = arm_applied_position[index];
			arm_reset_hold_compensation(index);
			continue;
		}

		if (feedback.state == ARM_MOTOR_STATE_DISABLED)
		{
			arm_reset_hold_compensation(index);
			arm_retry_enable(index, now);
			continue;
		}

		arm_applied_position[index] = arm_slew(
			arm_applied_position[index],
			arm_requested_position[index],
			arm_joint_max_speed_rad_s[index] *
				((float)ARM_CONTROL_PERIOD_MS / 1000.0f));

		arm_position_error_rad[index] =
			arm_applied_position[index] - feedback.position;
		if ((arm_abs_float(arm_position_error_rad[index]) <=
			 ARM_POSITION_REACHED_ERROR_RAD) &&
			(arm_abs_float(feedback.velocity) <=
			 ARM_POSITION_REACHED_SPEED_RAD_S))
		{
			reached_mask |= bit;
		}

		(void)arm_update_hold_compensation(index, feedback,
		                                  &integrator_active_mask);

		if (arm_send_position(index, arm_applied_position[index],
			                  arm_hold_torque_ff_nm[index]) != 0U)
		{
			if (arm_index_is_can1(index) != 0U)
			{
				arm_can_tx_error_count[0]++;
			}
			else
			{
				arm_can_tx_error_count[1]++;
			}
		}
	}

	arm_feedback_ready_mask = ready_mask;
	arm_enabled_mask = enabled_mask;
	arm_fault_mask = fault_mask;
	arm_position_reached_mask = reached_mask;
	arm_hold_integrator_active_mask = integrator_active_mask;
}

static float arm_abs_float(float value)
{
	return (value < 0.0f) ? -value : value;
}

static float arm_clamp_float(float value, float minimum, float maximum)
{
	if (value < minimum)
	{
		return minimum;
	}
	if (value > maximum)
	{
		return maximum;
	}
	return value;
}

static void arm_reset_hold_compensation(uint8_t index)
{
	if (index >= ARM_MOTOR_NUM)
	{
		return;
	}
	arm_position_error_rad[index] = 0.0f;
	arm_hold_torque_ff_nm[index] = ARM_TORQUE_FF;
}

static float arm_update_hold_compensation(uint8_t index,
	                                      arm_feedback_snapshot_t feedback,
	                                      uint16_t *active_mask)
{
	float error;
	float torque_ff;
	float pd_torque;
	float minimum_ff;
	float maximum_ff;
	uint16_t bit;

	if ((index >= ARM_MOTOR_NUM) || (active_mask == NULL))
	{
		return 0.0f;
	}

	error = arm_applied_position[index] - feedback.position;
	torque_ff = arm_hold_torque_ff_nm[index];
	bit = (uint16_t)(1U << index);

	/* A large error can indicate a jam, wrong zero, or disconnected linkage. */
	if (arm_abs_float(error) > ARM_HOLD_MAX_ERROR_RAD)
	{
		arm_reset_hold_compensation(index);
		return arm_hold_torque_ff_nm[index];
	}

	if ((arm_abs_float(arm_requested_position[index] -
	                   arm_applied_position[index]) <=
		 ARM_HOLD_TARGET_SETTLED_RAD) &&
		(arm_abs_float(feedback.velocity) <= ARM_HOLD_MAX_VELOCITY_RAD_S) &&
		(arm_abs_float(error) > ARM_HOLD_ERROR_DEADBAND_RAD))
	{
		torque_ff += arm_joint_hold_ki[index] * error *
			((float)ARM_CONTROL_PERIOD_MS / 1000.0f);
		*active_mask |= bit;
	}

	torque_ff = arm_clamp_float(torque_ff,
		-arm_joint_hold_torque_limit_nm[index],
		 arm_joint_hold_torque_limit_nm[index]);

	/* Reserve enough MIT torque range for the instantaneous PD contribution. */
	pd_torque = arm_joint_kp[index] * error -
		arm_joint_kd[index] * feedback.velocity;
	minimum_ff = -ARM_MOTOR_T_MAX - pd_torque;
	maximum_ff = ARM_MOTOR_T_MAX - pd_torque;
	torque_ff = arm_clamp_float(torque_ff, minimum_ff, maximum_ff);
	arm_hold_torque_ff_nm[index] = torque_ff;
	return torque_ff;
}

static float arm_apply_joint_limits(uint8_t index, float target)
{
	(void)index;
	/* No per-joint software angle limit, including P4. */
	return target;
}

static float arm_slew(float current, float target, float max_step)
{
	float delta = target - current;

	if (delta > max_step)
	{
		return current + max_step;
	}
	if (delta < -max_step)
	{
		return current - max_step;
	}
	return target;
}

static int32_t arm_adc_circular_delta(uint16_t adc, uint16_t reference)
{
	int32_t delta = (int32_t)adc - (int32_t)reference;

	if (delta > ((int32_t)ARM_POT_ADC_COUNTS / 2))
	{
		delta -= (int32_t)ARM_POT_ADC_COUNTS;
	}
	else if (delta < -((int32_t)ARM_POT_ADC_COUNTS / 2))
	{
		delta += (int32_t)ARM_POT_ADC_COUNTS;
	}
	return delta;
}

static uint16_t arm_adc_wrap_value(int32_t value)
{
	value %= (int32_t)ARM_POT_ADC_COUNTS;
	if (value < 0)
	{
		value += (int32_t)ARM_POT_ADC_COUNTS;
	}
	return (uint16_t)value;
}

static float arm_delta_to_offset(uint8_t index, int32_t delta)
{
	float offset;

	if (index >= ARM_MOTOR_NUM)
	{
		return 0.0f;
	}
	if ((delta >= -(int32_t)ARM_POT_DEAD_ADC) &&
		(delta <= (int32_t)ARM_POT_DEAD_ADC))
	{
		return 0.0f;
	}
	if (delta > 0)
	{
		delta -= (int32_t)ARM_POT_DEAD_ADC;
	}
	else
	{
		delta += (int32_t)ARM_POT_DEAD_ADC;
	}

	offset = arm_joint_direction[index] * (float)delta *
		ARM_POT_FULL_SCALE_RAD / (float)ARM_POT_ADC_COUNTS;
	return offset;
}

static uint8_t arm_pot_sample_is_valid(uint8_t index, uint16_t adc)
{
	uint16_t bit;
	int32_t step;

	if (index >= ARM_MOTOR_NUM)
	{
		return 0U;
	}

	bit = (uint16_t)(1U << index);
	if ((arm_pot_valid_mask & bit) == 0U)
	{
		return 0U;
	}

	step = arm_adc_circular_delta(adc, arm_pot_last_accepted_adc[index]);
	if ((step > (int32_t)ARM_POT_MAX_STEP_ADC) ||
		(step < -(int32_t)ARM_POT_MAX_STEP_ADC))
	{
		arm_pot_runtime_fault_mask |= bit;
		arm_requested_position[index] = arm_applied_position[index];
		/* Resynchronize so one large transition cannot lock this joint forever. */
		arm_pot_last_accepted_adc[index] = adc;
		return 0U;
	}

	arm_pot_runtime_fault_mask &= (uint16_t)~bit;
	arm_pot_last_accepted_adc[index] = adc;
	return 1U;
}

static void arm_update_target_from_adc(uint8_t index, uint16_t adc)
{
	int32_t delta;
	float target;

	if ((index >= ARM_MOTOR_NUM) || (arm_home_valid[index] == 0U) ||
		(arm_pot_anchor_valid[index] == 0U))
	{
		return;
	}

	delta = arm_adc_circular_delta(adc, arm_pot_center_adc[index]);
	/* Direct, path-independent mapping: current ADC minus power-on ADC zero. */
	arm_pot_relative_delta[index] = delta;

	target = arm_pot_anchor_position[index] +
		arm_delta_to_offset(index, arm_pot_relative_delta[index]);
	arm_requested_position[index] = arm_apply_joint_limits(index, target);
}

static void esp32_uart_start_rx(void)
{
	esp32_uart_rx_head = 0U;
	esp32_uart_rx_tail = 0U;
	esp32_line_length = 0U;
	(void)HAL_UART_Receive_IT(&huart7, &esp32_uart_rx_byte, 1U);
}

static void esp32_uart_ensure_rx(void)
{
	if (huart7.RxState == HAL_UART_STATE_READY)
	{
		(void)HAL_UART_Receive_IT(&huart7, &esp32_uart_rx_byte, 1U);
	}
}

static void esp32_uart_push_from_isr(uint8_t byte)
{
	uint16_t next = (uint16_t)((esp32_uart_rx_head + 1U) % ESP32_UART_RX_RING_SIZE);

	if (next == esp32_uart_rx_tail)
	{
		arm_uart_overflow_count++;
		return;
	}
	esp32_uart_rx_ring[esp32_uart_rx_head] = byte;
	esp32_uart_rx_head = next;
}

static uint8_t esp32_uart_read_byte(uint8_t *byte)
{
	if ((byte == NULL) || (esp32_uart_rx_tail == esp32_uart_rx_head))
	{
		return 0U;
	}

	*byte = esp32_uart_rx_ring[esp32_uart_rx_tail];
	esp32_uart_rx_tail =
		(uint16_t)((esp32_uart_rx_tail + 1U) % ESP32_UART_RX_RING_SIZE);
	return 1U;
}

static void esp32_process_rx(void)
{
	uint8_t byte;

	while (esp32_uart_read_byte(&byte) != 0U)
	{
		esp32_push_parser_byte(byte);
	}
}

static void esp32_push_parser_byte(uint8_t byte)
{
	if (byte == '\r')
	{
		return;
	}
	if (byte == '\n')
	{
		if (esp32_line_length > 0U)
		{
			esp32_process_line(esp32_line, esp32_line_length);
		}
		esp32_line_length = 0U;
		return;
	}

	if ((byte < 0x21U) || (byte > 0x7EU))
	{
		esp32_line_length = 0U;
		return;
	}

	if ((esp32_line_length > 0U) &&
		(((byte == 'P') && (esp32_line[0] != 'S') &&
		  (esp32_line[0] != 's')) ||
		 (byte == 'S') || (byte == 's')))
	{
		esp32_line_length = 0U;
	}
	if ((esp32_line_length == 0U) &&
		(byte != 'P') &&
		(byte != 'S') && (byte != 's'))
	{
		return;
	}

	if (esp32_line_length >= ESP32_UART_LINE_SIZE)
	{
		esp32_line_length = 0U;
		return;
	}
	esp32_line[esp32_line_length++] = byte;

	if ((esp32_line[0] == 'P') &&
		(esp32_line_length == ESP32_POT_FRAME_LEN))
	{
		esp32_process_line(esp32_line, esp32_line_length);
		esp32_line_length = 0U;
	}
}

static void esp32_process_line(const uint8_t *data, uint16_t length)
{
	if (esp32_line_equal(data, length, "STOP") != 0U)
	{
		arm_teleop_link_active = 0U;
		arm_hold_last_targets();
		if ((arm_pot_calibrated == 0U) && (arm_pot_center_samples > 0U))
		{
			arm_reset_pot_calibration();
		}
		return;
	}

	(void)esp32_parse_pot_frame(data, length);
}

static uint8_t esp32_parse_pot_frame(const uint8_t *data, uint16_t length)
{
	uint16_t adc_values[ARM_MOTOR_NUM];
	uint16_t filtered_adc_values[ARM_MOTOR_NUM];
	uint16_t received_crc = 0U;
	uint16_t calculated_crc;
	uint16_t position = 1U;
	uint8_t index;
	uint8_t digit;
	uint8_t nibble;

	if ((data == NULL) || (length != ESP32_POT_FRAME_LEN) ||
		(data[0] != 'P') || (data[ESP32_POT_DATA_LEN] != '*'))
	{
		return 0U;
	}

	for (index = 0U; index < ARM_MOTOR_NUM; index++)
	{
		uint16_t value = 0U;

		for (digit = 0U; digit < ESP32_POT_DIGITS; digit++)
		{
			if ((data[position] < '0') || (data[position] > '9'))
			{
				return 0U;
			}
			value = (uint16_t)((value * 10U) +
				(uint16_t)(data[position] - '0'));
			position++;
		}
		if (value > ARM_POT_ADC_MAX)
		{
			return 0U;
		}
		adc_values[index] = value;
	}

	for (digit = 0U; digit < ESP32_POT_CRC_HEX_LEN; digit++)
	{
		if (esp32_hex_nibble(
				data[ESP32_POT_DATA_LEN + 1U + digit], &nibble) == 0U)
		{
			return 0U;
		}
		received_crc = (uint16_t)((received_crc << 4) | nibble);
	}

	calculated_crc = esp32_crc16_ccitt(data, ESP32_POT_DATA_LEN);
	if (received_crc != calculated_crc)
	{
		arm_uart_crc_error_count++;
		return 0U;
	}

	arm_uart_valid_frame_count++;
	arm_pot_last_tick = HAL_GetTick();
	if (arm_filter_pot_samples(adc_values, filtered_adc_values) == 0U)
	{
		return 1U;
	}

	if (arm_pot_calibrated == 0U)
	{
		for (index = 0U; index < ARM_MOTOR_NUM; index++)
		{
			int32_t delta;

			if (arm_pot_center_samples == 0U)
			{
				arm_pot_center_reference_adc[index] = filtered_adc_values[index];
			}
			delta = arm_adc_circular_delta(
				filtered_adc_values[index], arm_pot_center_reference_adc[index]);
			arm_pot_startup_delta_samples[index][arm_pot_center_samples] =
				(int16_t)delta;
		}
		arm_pot_center_samples++;

		if (arm_pot_center_samples >= ARM_POT_CENTER_SAMPLE_COUNT)
		{
			uint16_t unstable_mask = 0U;
			uint16_t trim = ARM_POT_CENTER_SAMPLE_COUNT / 10U;

			for (index = 0U; index < ARM_MOTOR_NUM; index++)
			{
				uint16_t bit = (uint16_t)(1U << index);
				int32_t median_delta =
					arm_sort_and_get_startup_median(index);
				int32_t spread =
					(int32_t)arm_pot_startup_delta_samples[index]
						[ARM_POT_CENTER_SAMPLE_COUNT - 1U - trim] -
					(int32_t)arm_pot_startup_delta_samples[index][trim];

				if (spread > (int32_t)ARM_POT_STARTUP_MAX_SPREAD_ADC)
				{
					unstable_mask |= bit;
				}
				arm_pot_center_adc[index] = arm_adc_wrap_value(
					(int32_t)arm_pot_center_reference_adc[index] +
					median_delta);
			}
			if (unstable_mask != 0U)
			{
				arm_reset_pot_calibration();
				arm_pot_runtime_fault_mask = unstable_mask;
				return 1U;
			}

			for (index = 0U; index < ARM_MOTOR_NUM; index++)
			{
				arm_feedback_snapshot_t feedback =
					arm_get_feedback_snapshot(index);
				arm_pot_relative_delta[index] = 0;
				arm_pot_last_accepted_adc[index] = filtered_adc_values[index];
				if ((arm_home_valid[index] != 0U) &&
					(feedback.ready != 0U) &&
					(arm_motor_state_is_usable(feedback.state) != 0U))
				{
					arm_pot_anchor_position[index] = arm_home_position[index];
					arm_requested_position[index] = arm_home_position[index];
					arm_applied_position[index] = arm_home_position[index];
					arm_pot_anchor_valid[index] = 1U;
				}
			}
			arm_pot_valid_mask = (uint16_t)ESP32_ARM_CHANNEL_MASK;
			arm_pot_runtime_fault_mask = 0U;
			arm_pot_calibrated = 1U;
			arm_teleop_link_active = 1U;
		}
		return 1U;
	}

	for (index = 0U; index < ARM_MOTOR_NUM; index++)
	{
		if (arm_pot_sample_is_valid(index, filtered_adc_values[index]) != 0U)
		{
			arm_update_target_from_adc(index, filtered_adc_values[index]);
		}
	}
	arm_teleop_link_active = 1U;
	return 1U;
}

static uint8_t esp32_hex_nibble(uint8_t value, uint8_t *nibble)
{
	if (nibble == NULL)
	{
		return 0U;
	}
	if ((value >= '0') && (value <= '9'))
	{
		*nibble = (uint8_t)(value - '0');
		return 1U;
	}
	if ((value >= 'A') && (value <= 'F'))
	{
		*nibble = (uint8_t)(value - 'A' + 10U);
		return 1U;
	}
	if ((value >= 'a') && (value <= 'f'))
	{
		*nibble = (uint8_t)(value - 'a' + 10U);
		return 1U;
	}
	return 0U;
}

static uint16_t esp32_crc16_ccitt(const uint8_t *data, uint16_t length)
{
	uint16_t crc = 0xFFFFU;
	uint16_t index;
	uint8_t bit;

	for (index = 0U; index < length; index++)
	{
		crc ^= (uint16_t)((uint16_t)data[index] << 8);
		for (bit = 0U; bit < 8U; bit++)
		{
			crc = ((crc & 0x8000U) != 0U) ?
				(uint16_t)((crc << 1) ^ 0x1021U) :
				(uint16_t)(crc << 1);
		}
	}
	return crc;
}

static uint8_t esp32_line_equal(const uint8_t *data, uint16_t length,
	                            const char *text)
{
	uint16_t index;

	if ((data == NULL) || (text == NULL))
	{
		return 0U;
	}

	for (index = 0U; index < length; index++)
	{
		uint8_t value = data[index];
		uint8_t expected;

		if (text[index] == '\0')
		{
			return 0U;
		}
		expected = (uint8_t)text[index];
		if ((value >= 'a') && (value <= 'z'))
		{
			value = (uint8_t)(value - ('a' - 'A'));
		}
		if ((expected >= 'a') && (expected <= 'z'))
		{
			expected = (uint8_t)(expected - ('a' - 'A'));
		}
		if (value != expected)
		{
			return 0U;
		}
	}
	return (text[length] == '\0') ? 1U : 0U;
}

void HAL_UART_RxCpltCallback(UART_HandleTypeDef *huart)
{
	if ((huart != NULL) && (huart->Instance == UART7))
	{
		esp32_uart_push_from_isr(esp32_uart_rx_byte);
		(void)HAL_UART_Receive_IT(&huart7, &esp32_uart_rx_byte, 1U);
	}
}

void HAL_UART_ErrorCallback(UART_HandleTypeDef *huart)
{
	if ((huart != NULL) && (huart->Instance == UART7))
	{
		__HAL_UART_CLEAR_OREFLAG(huart);
		(void)HAL_UART_Receive_IT(&huart7, &esp32_uart_rx_byte, 1U);
	}
}

/* Empty legacy hooks retained for compatibility with generated project declarations. */
void angle_motor_all_enable(void) {}
void angle_motor_all_disable(void) {}
void speed_motor_all_enable(void) {}
void speed_motor_all_disable(void) {}
void chssis_flag_to_tx(void) {}
void chassis_self_test(void) {}
