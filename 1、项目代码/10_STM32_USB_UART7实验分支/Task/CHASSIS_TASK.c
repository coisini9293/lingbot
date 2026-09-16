#include "CHASSIS_TASK.h"
#include "usart.h"
#include "usbd_cdc_if.h"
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
volatile uint8_t arm_control_source = ARM_CONTROL_SOURCE_NONE;
volatile uint8_t arm_ros_enabled = 0U;
volatile uint8_t arm_ros_command_fresh = 0U;
volatile uint32_t arm_usb_valid_frame_count = 0U;
volatile uint32_t arm_usb_crc_error_count = 0U;
volatile uint32_t arm_usb_tx_busy_count = 0U;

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
static int32_t arm_pot_center_delta_sum[ARM_MOTOR_NUM];
static int32_t arm_pot_center_min_delta[ARM_MOTOR_NUM];
static int32_t arm_pot_center_max_delta[ARM_MOTOR_NUM];
static uint16_t arm_pot_last_accepted_adc[ARM_MOTOR_NUM];
static uint16_t arm_pot_median_history[ARM_MOTOR_NUM][ARM_POT_MEDIAN_SAMPLE_COUNT];
static uint8_t arm_pot_median_count[ARM_MOTOR_NUM];
static uint8_t arm_pot_median_write_index[ARM_MOTOR_NUM];
static uint8_t arm_pot_center_samples = 0U;
static uint32_t arm_pot_last_tick = 0U;

/* Change an entry to -1.0f if that physical joint needs reversed motion. */
static const float arm_joint_direction[ARM_MOTOR_NUM] =
{
	/* P0..P6: CAN1 left arm; P3 and P4 are reversed. */
	1.0f, 1.0f, 1.0f, -1.0f, -1.0f, 1.0f, 1.0f,
	/* P7..P13: CAN2 right arm; P12 and P13 are reversed. */
	1.0f, 1.0f, 1.0f, 1.0f, 1.0f, -1.0f, -1.0f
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

static uint8_t esp32_uart_rx_ring[ESP32_UART_RX_RING_SIZE];
static volatile uint16_t esp32_uart_rx_head = 0U;
static volatile uint16_t esp32_uart_rx_tail = 0U;
static uint8_t esp32_uart_rx_byte = 0U;
static uint8_t esp32_line[ESP32_UART_LINE_SIZE];
static uint16_t esp32_line_length = 0U;

static uint8_t ros2_usb_rx_frame[ROS2_USB_MAX_FRAME_SIZE];
static uint16_t ros2_usb_rx_length = 0U;
static uint16_t ros2_usb_tx_sequence = 0U;
static uint32_t ros2_usb_last_control_tick = 0U;
static uint32_t ros2_usb_last_state_tick = 0U;
static uint8_t ros2_usb_command_received = 0U;

typedef struct
{
	uint8_t ready;
	int16_t state;
	float position;
	float velocity;
	float torque;
	float temperature_mos;
	float temperature_rotor;
} arm_feedback_snapshot_t;

static void arm_enable_all_once(void);
static void arm_enable_index(uint8_t index);
static void arm_retry_enable(uint8_t index, uint32_t now);
static void arm_capture_home_positions(void);
static void arm_apply_control(void);
static void arm_hold_last_targets(void);
static void arm_reset_pot_calibration(void);
static void arm_release_control_source(uint8_t source);
static void arm_check_control_source_timeout(void);
static uint8_t arm_filter_pot_samples(const uint16_t *input, uint16_t *output);
static void arm_update_target_from_adc(uint8_t index, uint16_t adc);
static uint8_t arm_pot_sample_is_valid(uint8_t index, uint16_t adc);
static int32_t arm_adc_circular_delta(uint16_t adc, uint16_t reference);
static uint16_t arm_adc_wrap_value(int32_t value);
static float arm_delta_to_offset(uint8_t index, int32_t delta);
static float arm_clamp(float value, float min_value, float max_value);
static float arm_apply_joint_limits(uint8_t index, float target);
static float arm_slew(float current, float target, float max_step);
static uint8_t arm_index_is_can1(uint8_t index);
static uint8_t arm_motor_state_is_usable(int16_t state);
static arm_feedback_snapshot_t arm_get_feedback_snapshot(uint8_t index);
static uint8_t arm_send_position(uint8_t index, float position);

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

static void ros2_usb_process_rx(void);
static void ros2_usb_push_byte(uint8_t byte);
static void ros2_usb_handle_frame(const uint8_t *frame, uint16_t length);
static void ros2_usb_handle_command(const uint8_t *payload, uint16_t length);
static void ros2_usb_claim_control(void);
static void ros2_usb_send_state(void);
static uint8_t ros2_usb_send_frame(uint8_t type, const uint8_t *payload,
	                               uint16_t payload_length);
static uint16_t ros2_crc16_ccitt(const uint8_t *data, uint16_t length);
static uint16_t ros2_read_u16(const uint8_t *data);
static void ros2_write_u16(uint8_t *data, uint16_t value);
static float ros2_read_float(const uint8_t *data);
static void ros2_write_float(uint8_t *data, float value);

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
		ros2_usb_process_rx();
		arm_capture_home_positions();
		arm_check_control_source_timeout();
		arm_apply_control();

		if ((USB_CDC_IsConfigured() != 0U) &&
			((HAL_GetTick() - ros2_usb_last_state_tick) >=
			 ARM_USB_STATE_PERIOD_MS))
		{
			ros2_usb_last_state_tick = HAL_GetTick();
			ros2_usb_send_state();
		}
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
	memset(arm_pot_center_delta_sum, 0,
	       sizeof(arm_pot_center_delta_sum));
	memset(arm_pot_last_accepted_adc, 0,
	       sizeof(arm_pot_last_accepted_adc));
	memset(arm_pot_median_history, 0, sizeof(arm_pot_median_history));
	memset(arm_pot_median_count, 0, sizeof(arm_pot_median_count));
	memset(arm_pot_median_write_index, 0, sizeof(arm_pot_median_write_index));

	for (index = 0U; index < ARM_MOTOR_NUM; index++)
	{
		chassis_move.arm_motor[index].P_MAX = ARM_MOTOR_P_MAX;
		chassis_move.arm_motor[index].V_MAX = ARM_MOTOR_V_MAX;
		chassis_move.arm_motor[index].T_MAX = ARM_MOTOR_T_MAX;
		arm_motor_feedback_ready[index] = 0U;
		arm_motor_feedback_tick[index] = 0U;
		arm_pot_center_min_delta[index] = (int32_t)ARM_POT_ADC_COUNTS;
		arm_pot_center_max_delta[index] = -(int32_t)ARM_POT_ADC_COUNTS;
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
	arm_control_source = ARM_CONTROL_SOURCE_NONE;
	arm_ros_enabled = 0U;
	arm_ros_command_fresh = 0U;
	arm_usb_valid_frame_count = 0U;
	arm_usb_crc_error_count = 0U;
	arm_usb_tx_busy_count = 0U;
	ros2_usb_rx_length = 0U;
	ros2_usb_tx_sequence = 0U;
	ros2_usb_last_control_tick = 0U;
	ros2_usb_last_state_tick = 0U;
	ros2_usb_command_received = 0U;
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
	snapshot.temperature_mos = motor->Temperature_MOS;
	snapshot.temperature_rotor = motor->Temperature_Rotor;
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
			arm_home_valid[index] = 1U;
		}
		if ((arm_pot_calibrated != 0U) &&
			(arm_pot_anchor_valid[index] == 0U) &&
			(feedback.ready != 0U) &&
			(arm_motor_state_is_usable(feedback.state) != 0U))
		{
			/* A late/recovered motor joins at its current physical position. */
			arm_pot_anchor_position[index] = feedback.position;
			arm_requested_position[index] = feedback.position;
			arm_applied_position[index] = feedback.position;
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
	uint8_t index;

	memset(arm_pot_relative_delta, 0, sizeof(arm_pot_relative_delta));
	memset(arm_pot_center_adc, 0, sizeof(arm_pot_center_adc));
	memset(arm_pot_center_reference_adc, 0,
	       sizeof(arm_pot_center_reference_adc));
	memset(arm_pot_center_delta_sum, 0,
	       sizeof(arm_pot_center_delta_sum));
	memset(arm_pot_last_accepted_adc, 0,
	       sizeof(arm_pot_last_accepted_adc));
	memset(arm_pot_anchor_valid, 0, sizeof(arm_pot_anchor_valid));
	memset(arm_pot_median_history, 0, sizeof(arm_pot_median_history));
	memset(arm_pot_median_count, 0, sizeof(arm_pot_median_count));
	memset(arm_pot_median_write_index, 0, sizeof(arm_pot_median_write_index));
	for (index = 0U; index < ARM_MOTOR_NUM; index++)
	{
		arm_pot_center_min_delta[index] = (int32_t)ARM_POT_ADC_COUNTS;
		arm_pot_center_max_delta[index] = -(int32_t)ARM_POT_ADC_COUNTS;
	}
	arm_pot_center_samples = 0U;
	arm_pot_calibrated = 0U;
	arm_pot_valid_mask = 0U;
	arm_pot_runtime_fault_mask = 0U;
}

static void arm_release_control_source(uint8_t source)
{
	if (arm_control_source != source)
	{
		return;
	}

	arm_hold_last_targets();
	arm_control_source = ARM_CONTROL_SOURCE_NONE;
	arm_teleop_link_active = 0U;
	arm_ros_enabled = 0U;
	arm_ros_command_fresh = 0U;
	ros2_usb_command_received = 0U;
	arm_reset_pot_calibration();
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

static void arm_check_control_source_timeout(void)
{
	uint32_t now = HAL_GetTick();

	if ((arm_control_source == ARM_CONTROL_SOURCE_UART7_POT) &&
		(arm_teleop_link_active != 0U) &&
		((HAL_GetTick() - arm_pot_last_tick) > ARM_POT_TIMEOUT_MS))
	{
		arm_release_control_source(ARM_CONTROL_SOURCE_UART7_POT);
	}

	if ((arm_control_source == ARM_CONTROL_SOURCE_USB_ROS) &&
		((USB_CDC_IsConfigured() == 0U) ||
		 ((now - ros2_usb_last_control_tick) > ARM_USB_COMMAND_TIMEOUT_MS)))
	{
		arm_release_control_source(ARM_CONTROL_SOURCE_USB_ROS);
	}
}

static uint8_t arm_send_position(uint8_t index, float position)
{
	if (arm_index_is_can1(index) != 0U)
	{
		return motor_mit_control_can1(&chassis_move.arm_motor[index],
		                              position, 0.0f,
		                              ARM_TELEOP_KP, ARM_TELEOP_KD,
		                              ARM_TORQUE_FF);
	}

	return motor_mit_control_can2(&chassis_move.arm_motor[index],
	                              position, 0.0f,
	                              ARM_TELEOP_KP, ARM_TELEOP_KD,
	                              ARM_TORQUE_FF);
}

static void arm_apply_control(void)
{
	uint8_t index;
	uint16_t ready_mask = 0U;
	uint16_t enabled_mask = 0U;
	uint16_t fault_mask = 0U;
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
			/* Never reuse a position target after a motor power cycle or feedback loss. */
			arm_hold_last_targets();
			arm_home_valid[index] = 0U;
			arm_pot_anchor_valid[index] = 0U;
			arm_motor_was_enabled[index] = 0U;
			arm_motor_rehome_count[index]++;
			if (arm_control_source != ARM_CONTROL_SOURCE_NONE)
			{
				arm_release_control_source(arm_control_source);
			}
			else
			{
				arm_reset_pot_calibration();
			}
			continue;
		}
		if ((feedback.ready != 0U) &&
			(feedback.state == ARM_MOTOR_STATE_ENABLED))
		{
			arm_motor_was_enabled[index] = 1U;
		}

		if (arm_home_valid[index] == 0U)
		{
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
			continue;
		}

		if (feedback.state == ARM_MOTOR_STATE_DISABLED)
		{
			arm_retry_enable(index, now);
			continue;
		}

		arm_applied_position[index] = arm_slew(
			arm_applied_position[index],
			arm_requested_position[index],
			arm_joint_max_speed_rad_s[index] *
				((float)ARM_CONTROL_PERIOD_MS / 1000.0f));

		if (arm_send_position(index, arm_applied_position[index]) != 0U)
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
}

static float arm_clamp(float value, float min_value, float max_value)
{
	if (value < min_value)
	{
		return min_value;
	}
	if (value > max_value)
	{
		return max_value;
	}
	return value;
}

static float arm_apply_joint_limits(uint8_t index, float target)
{
	(void)index;
	return arm_clamp(target, -ARM_MOTOR_P_MAX, ARM_MOTOR_P_MAX);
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
		if (arm_control_source == ARM_CONTROL_SOURCE_UART7_POT)
		{
			arm_release_control_source(ARM_CONTROL_SOURCE_UART7_POT);
		}
		else if (arm_control_source != ARM_CONTROL_SOURCE_USB_ROS)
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

	/* USB ROS owns the targets until it disables or times out. */
	if (arm_control_source == ARM_CONTROL_SOURCE_USB_ROS)
	{
		return 1U;
	}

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
			arm_pot_center_delta_sum[index] += delta;
			if (delta < arm_pot_center_min_delta[index])
			{
				arm_pot_center_min_delta[index] = delta;
			}
			if (delta > arm_pot_center_max_delta[index])
			{
				arm_pot_center_max_delta[index] = delta;
			}
		}
		arm_pot_center_samples++;

		if (arm_pot_center_samples >= ARM_POT_CENTER_SAMPLE_COUNT)
		{
			uint16_t unstable_mask = 0U;

			for (index = 0U; index < ARM_MOTOR_NUM; index++)
			{
				uint16_t bit = (uint16_t)(1U << index);
				int32_t spread = arm_pot_center_max_delta[index] -
					arm_pot_center_min_delta[index];

				if (spread > (int32_t)ARM_POT_STARTUP_MAX_SPREAD_ADC)
				{
					unstable_mask |= bit;
				}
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
				int32_t average_delta = arm_pot_center_delta_sum[index] /
					(int32_t)ARM_POT_CENTER_SAMPLE_COUNT;

				arm_pot_center_adc[index] = arm_adc_wrap_value(
					(int32_t)arm_pot_center_reference_adc[index] +
					average_delta);
				arm_pot_relative_delta[index] = 0;
				arm_pot_last_accepted_adc[index] = filtered_adc_values[index];
				if ((arm_home_valid[index] != 0U) &&
					(feedback.ready != 0U) &&
					(arm_motor_state_is_usable(feedback.state) != 0U))
				{
					arm_pot_anchor_position[index] = feedback.position;
					arm_requested_position[index] = feedback.position;
					arm_applied_position[index] = feedback.position;
					arm_pot_anchor_valid[index] = 1U;
				}
			}
			arm_pot_valid_mask = (uint16_t)ESP32_ARM_CHANNEL_MASK;
			arm_pot_runtime_fault_mask = 0U;
			arm_pot_calibrated = 1U;
			arm_teleop_link_active = 1U;
			arm_control_source = ARM_CONTROL_SOURCE_UART7_POT;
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
	if (arm_control_source == ARM_CONTROL_SOURCE_UART7_POT)
	{
		arm_teleop_link_active = 1U;
	}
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

static void ros2_usb_process_rx(void)
{
	uint8_t buffer[64];
	uint16_t received;
	uint16_t index;

	if (USB_CDC_IsConfigured() == 0U)
	{
		ros2_usb_rx_length = 0U;
		return;
	}

	do
	{
		received = USB_CDC_Read(buffer, (uint16_t)sizeof(buffer));
		for (index = 0U; index < received; index++)
		{
			ros2_usb_push_byte(buffer[index]);
		}
	} while (received == (uint16_t)sizeof(buffer));
}

static void ros2_usb_push_byte(uint8_t byte)
{
	uint16_t payload_length;
	uint16_t expected_length;

	if (ros2_usb_rx_length == 0U)
	{
		if (byte == ROS2_USB_MAGIC_0)
		{
			ros2_usb_rx_frame[ros2_usb_rx_length++] = byte;
		}
		return;
	}

	if (ros2_usb_rx_length == 1U)
	{
		if (byte == ROS2_USB_MAGIC_1)
		{
			ros2_usb_rx_frame[ros2_usb_rx_length++] = byte;
		}
		else
		{
			ros2_usb_rx_length = (byte == ROS2_USB_MAGIC_0) ? 1U : 0U;
			if (ros2_usb_rx_length != 0U)
			{
				ros2_usb_rx_frame[0] = byte;
			}
		}
		return;
	}

	if (ros2_usb_rx_length >= ROS2_USB_MAX_FRAME_SIZE)
	{
		ros2_usb_rx_length = 0U;
		return;
	}

	ros2_usb_rx_frame[ros2_usb_rx_length++] = byte;
	if (ros2_usb_rx_length < ROS2_USB_HEADER_SIZE)
	{
		return;
	}

	payload_length = ros2_read_u16(&ros2_usb_rx_frame[6]);
	if ((ros2_usb_rx_frame[2] != ROS2_USB_VERSION) ||
		(payload_length > ROS2_USB_MAX_PAYLOAD_SIZE))
	{
		ros2_usb_rx_length = 0U;
		return;
	}

	expected_length = (uint16_t)(ROS2_USB_HEADER_SIZE + payload_length +
		ROS2_USB_CRC_SIZE);
	if (ros2_usb_rx_length == expected_length)
	{
		ros2_usb_handle_frame(ros2_usb_rx_frame, ros2_usb_rx_length);
		ros2_usb_rx_length = 0U;
	}
	else if (ros2_usb_rx_length > expected_length)
	{
		ros2_usb_rx_length = 0U;
	}
}

static void ros2_usb_handle_frame(const uint8_t *frame, uint16_t length)
{
	uint16_t payload_length;
	uint16_t received_crc;
	uint16_t calculated_crc;
	uint8_t type;

	if ((frame == NULL) ||
		(length < (ROS2_USB_HEADER_SIZE + ROS2_USB_CRC_SIZE)) ||
		(frame[0] != ROS2_USB_MAGIC_0) ||
		(frame[1] != ROS2_USB_MAGIC_1) ||
		(frame[2] != ROS2_USB_VERSION))
	{
		return;
	}

	payload_length = ros2_read_u16(&frame[6]);
	if (length != (uint16_t)(ROS2_USB_HEADER_SIZE + payload_length +
		ROS2_USB_CRC_SIZE))
	{
		return;
	}

	received_crc = ros2_read_u16(&frame[ROS2_USB_HEADER_SIZE + payload_length]);
	calculated_crc = ros2_crc16_ccitt(&frame[2],
		(uint16_t)(6U + payload_length));
	if (received_crc != calculated_crc)
	{
		arm_usb_crc_error_count++;
		return;
	}

	arm_usb_valid_frame_count++;
	type = frame[3];
	if ((type == ROS2_USB_MSG_HELLO) && (payload_length == 0U))
	{
		ros2_usb_send_state();
	}
	else if ((type == ROS2_USB_MSG_ENABLE) && (payload_length == 0U))
	{
		ros2_usb_claim_control();
	}
	else if ((type == ROS2_USB_MSG_DISABLE) && (payload_length == 0U))
	{
		arm_release_control_source(ARM_CONTROL_SOURCE_USB_ROS);
	}
	else if (type == ROS2_USB_MSG_COMMAND)
	{
		ros2_usb_handle_command(&frame[ROS2_USB_HEADER_SIZE], payload_length);
	}
}

static void ros2_usb_claim_control(void)
{
	uint8_t index;
	uint8_t any_ready = 0U;

	for (index = 0U; index < ARM_MOTOR_NUM; index++)
	{
		arm_feedback_snapshot_t feedback = arm_get_feedback_snapshot(index);

		if ((arm_home_valid[index] != 0U) && (feedback.ready != 0U) &&
			(arm_motor_state_is_usable(feedback.state) != 0U))
		{
			any_ready = 1U;
			break;
		}
	}
	if (any_ready == 0U)
	{
		return;
	}

	arm_hold_last_targets();
	arm_reset_pot_calibration();
	arm_control_source = ARM_CONTROL_SOURCE_USB_ROS;
	arm_teleop_link_active = 0U;
	arm_ros_enabled = 1U;
	arm_ros_command_fresh = 0U;
	ros2_usb_command_received = 0U;
	ros2_usb_last_control_tick = HAL_GetTick();
}

static void ros2_usb_handle_command(const uint8_t *payload, uint16_t length)
{
	float targets[ARM_MOTOR_NUM];
	uint16_t valid_mask;
	uint16_t allowed_mask;
	uint8_t joint_count;
	uint8_t index;

	if ((payload == NULL) || (length < 3U) ||
		(arm_control_source != ARM_CONTROL_SOURCE_USB_ROS) ||
		(arm_ros_enabled == 0U))
	{
		return;
	}

	joint_count = payload[0];
	valid_mask = ros2_read_u16(&payload[1]);
	if ((joint_count == 0U) || (joint_count > ARM_MOTOR_NUM) ||
		(length != (uint16_t)(3U + ((uint16_t)joint_count * 4U))))
	{
		return;
	}

	allowed_mask = (uint16_t)((1UL << joint_count) - 1UL);
	if ((valid_mask == 0U) || ((valid_mask & (uint16_t)~allowed_mask) != 0U))
	{
		return;
	}

	memcpy(targets, arm_requested_position, sizeof(targets));
	for (index = 0U; index < joint_count; index++)
	{
		uint16_t bit = (uint16_t)(1U << index);
		float relative_target;
		arm_feedback_snapshot_t feedback;

		if ((valid_mask & bit) == 0U)
		{
			continue;
		}

		relative_target = ros2_read_float(&payload[3U + ((uint16_t)index * 4U)]);
		feedback = arm_get_feedback_snapshot(index);
		if ((relative_target != relative_target) ||
			(relative_target < -ARM_MOTOR_P_MAX) ||
			(relative_target > ARM_MOTOR_P_MAX) ||
			(arm_home_valid[index] == 0U) ||
			(feedback.ready == 0U) ||
			(arm_motor_state_is_usable(feedback.state) == 0U))
		{
			return;
		}

		targets[index] = arm_apply_joint_limits(index,
			arm_home_position[index] +
			(arm_joint_direction[index] * relative_target));
	}

	for (index = 0U; index < joint_count; index++)
	{
		if ((valid_mask & (uint16_t)(1U << index)) != 0U)
		{
			arm_requested_position[index] = targets[index];
		}
	}
	ros2_usb_last_control_tick = HAL_GetTick();
	ros2_usb_command_received = 1U;
	arm_ros_command_fresh = 1U;
}

static void ros2_usb_send_state(void)
{
	static arm_feedback_snapshot_t feedback[ARM_MOTOR_NUM];
	static uint8_t payload[6U + (ARM_MOTOR_NUM * 14U)];
	uint16_t ready_mask = 0U;
	uint16_t enabled_mask = 0U;
	uint16_t fault_mask = 0U;
	uint16_t offset = 0U;
	uint8_t status = 0U;
	uint8_t index;

	for (index = 0U; index < ARM_MOTOR_NUM; index++)
	{
		uint16_t bit = (uint16_t)(1U << index);

		feedback[index] = arm_get_feedback_snapshot(index);
		if ((arm_home_valid[index] != 0U) &&
			(feedback[index].ready != 0U) &&
			(arm_motor_state_is_usable(feedback[index].state) != 0U))
		{
			ready_mask |= bit;
		}
		if ((feedback[index].ready != 0U) &&
			(feedback[index].state == ARM_MOTOR_STATE_ENABLED))
		{
			enabled_mask |= bit;
		}
		if (((arm_home_valid[index] != 0U) &&
			 (feedback[index].ready == 0U)) ||
			((feedback[index].ready != 0U) &&
			 (arm_motor_state_is_usable(feedback[index].state) == 0U)))
		{
			fault_mask |= bit;
		}
	}

	if (ready_mask != 0U)
	{
		status |= ROS2_USB_STATUS_HOME_VALID;
	}
	if ((arm_control_source == ARM_CONTROL_SOURCE_USB_ROS) &&
		(arm_ros_enabled != 0U) && (ready_mask != 0U) &&
		((enabled_mask & ready_mask) == ready_mask))
	{
		status |= ROS2_USB_STATUS_ENABLED;
	}
	if ((arm_control_source == ARM_CONTROL_SOURCE_USB_ROS) &&
		(ros2_usb_command_received != 0U) &&
		((HAL_GetTick() - ros2_usb_last_control_tick) <=
		 ARM_USB_COMMAND_TIMEOUT_MS))
	{
		status |= ROS2_USB_STATUS_COMMAND_FRESH;
		arm_ros_command_fresh = 1U;
	}
	else
	{
		arm_ros_command_fresh = 0U;
	}

	payload[offset++] = ARM_MOTOR_NUM;
	ros2_write_u16(&payload[offset], ready_mask);
	offset += 2U;
	ros2_write_u16(&payload[offset], fault_mask);
	offset += 2U;
	payload[offset++] = status;

	for (index = 0U; index < ARM_MOTOR_NUM; index++)
	{
		float value = 0.0f;
		if ((ready_mask & (uint16_t)(1U << index)) != 0U)
		{
			value = arm_joint_direction[index] *
				(feedback[index].position - arm_home_position[index]);
		}
		ros2_write_float(&payload[offset], value);
		offset += 4U;
	}
	for (index = 0U; index < ARM_MOTOR_NUM; index++)
	{
		float value = 0.0f;
		if ((ready_mask & (uint16_t)(1U << index)) != 0U)
		{
			value = arm_joint_direction[index] * feedback[index].velocity;
		}
		ros2_write_float(&payload[offset], value);
		offset += 4U;
	}
	for (index = 0U; index < ARM_MOTOR_NUM; index++)
	{
		float value = 0.0f;
		if ((ready_mask & (uint16_t)(1U << index)) != 0U)
		{
			value = arm_joint_direction[index] * feedback[index].torque;
		}
		ros2_write_float(&payload[offset], value);
		offset += 4U;
	}
	for (index = 0U; index < ARM_MOTOR_NUM; index++)
	{
		payload[offset++] = (feedback[index].temperature_mos <= 0.0f) ? 0U :
			(feedback[index].temperature_mos >= 255.0f) ? 255U :
			(uint8_t)feedback[index].temperature_mos;
	}
	for (index = 0U; index < ARM_MOTOR_NUM; index++)
	{
		payload[offset++] = (feedback[index].temperature_rotor <= 0.0f) ? 0U :
			(feedback[index].temperature_rotor >= 255.0f) ? 255U :
			(uint8_t)feedback[index].temperature_rotor;
	}

	(void)ros2_usb_send_frame(ROS2_USB_MSG_STATE, payload, offset);
}

static uint8_t ros2_usb_send_frame(uint8_t type, const uint8_t *payload,
	                               uint16_t payload_length)
{
	static uint8_t frame[ROS2_USB_MAX_FRAME_SIZE];
	uint16_t frame_length;
	uint16_t crc;
	uint8_t result;

	if ((payload_length > ROS2_USB_MAX_PAYLOAD_SIZE) ||
		((payload == NULL) && (payload_length > 0U)) ||
		(USB_CDC_IsConfigured() == 0U))
	{
		return 1U;
	}

	frame[0] = ROS2_USB_MAGIC_0;
	frame[1] = ROS2_USB_MAGIC_1;
	frame[2] = ROS2_USB_VERSION;
	frame[3] = type;
	ros2_write_u16(&frame[4], ros2_usb_tx_sequence++);
	ros2_write_u16(&frame[6], payload_length);
	if (payload_length > 0U)
	{
		memcpy(&frame[ROS2_USB_HEADER_SIZE], payload, payload_length);
	}

	crc = ros2_crc16_ccitt(&frame[2], (uint16_t)(6U + payload_length));
	ros2_write_u16(&frame[ROS2_USB_HEADER_SIZE + payload_length], crc);
	frame_length = (uint16_t)(ROS2_USB_HEADER_SIZE + payload_length +
		ROS2_USB_CRC_SIZE);
	result = CDC_Transmit_HS(frame, frame_length);
	if (result != USBD_OK)
	{
		arm_usb_tx_busy_count++;
	}
	return result;
}

static uint16_t ros2_crc16_ccitt(const uint8_t *data, uint16_t length)
{
	uint16_t crc = 0xFFFFU;
	uint16_t index;
	uint8_t bit;

	for (index = 0U; index < length; index++)
	{
		crc ^= (uint16_t)data[index] << 8;
		for (bit = 0U; bit < 8U; bit++)
		{
			crc = ((crc & 0x8000U) != 0U) ?
				(uint16_t)((crc << 1) ^ 0x1021U) :
				(uint16_t)(crc << 1);
		}
	}
	return crc;
}

static uint16_t ros2_read_u16(const uint8_t *data)
{
	return (uint16_t)((uint16_t)data[0] | ((uint16_t)data[1] << 8));
}

static void ros2_write_u16(uint8_t *data, uint16_t value)
{
	data[0] = (uint8_t)(value & 0xFFU);
	data[1] = (uint8_t)(value >> 8);
}

static float ros2_read_float(const uint8_t *data)
{
	float value;
	memcpy(&value, data, sizeof(value));
	return value;
}

static void ros2_write_float(uint8_t *data, float value)
{
	memcpy(data, &value, sizeof(value));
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
