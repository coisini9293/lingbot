#ifndef CHASSIS_TASK_H
#define CHASSIS_TASK_H

#include "main.h"
#include "bsp_fdcan.h"
#include "bsp_motor.h"

/*
 * Dual-arm mapping:
 *   indices 0..6   -> CAN1, left arm,  control IDs 0x01..0x07
 *   indices 7..13  -> CAN2, right arm, control IDs 0x01..0x07
 * Each motor reports on Master IDs 0x11..0x17 on its own CAN bus.
 */
#define ARM_CAN_NUM                    2U
#define ARM_PER_CAN_MOTOR_NUM          7U
#define ARM_MOTOR_NUM                  (ARM_CAN_NUM * ARM_PER_CAN_MOTOR_NUM)
#define ARM_LEFT_BASE_INDEX            0U
#define ARM_RIGHT_BASE_INDEX           ARM_PER_CAN_MOTOR_NUM
#define ARM_CAN1_BASE_INDEX            ARM_LEFT_BASE_INDEX
#define ARM_CAN2_BASE_INDEX            ARM_RIGHT_BASE_INDEX
#define ARM_MOTOR_CAN_ID_BASE          0x01U
#define ARM_MOTOR_MASTER_ID_BASE       0x11U

/* DM-J4310P-2EC MIT ranges. They must match the values in the motor setup tool. */
#define ARM_MOTOR_P_MAX                12.5f
#define ARM_MOTOR_V_MAX                30.0f
#define ARM_MOTOR_T_MAX                10.0f

#define ARM_CONTROL_PERIOD_MS          10U
#define ARM_USB_STATE_PERIOD_MS        20U
#define ARM_USB_COMMAND_TIMEOUT_MS     300U
#define ARM_FEEDBACK_TIMEOUT_MS        100U
#define ARM_MOTOR_ENABLE_RETRY_MS      250U
#define ARM_POT_TIMEOUT_MS             300U

#define ARM_MOTOR_STATE_DISABLED       0
#define ARM_MOTOR_STATE_ENABLED        1
#define ARM_MOTOR_STATE_ENCODER_ERROR  2

/* Output slew remains active even though the old +/-30 degree relative clamp is removed. */
#define ARM_DEFAULT_MAX_SPEED_RAD_S    2.0f
#define ARM_TELEOP_KP                  20.0f
#define ARM_TELEOP_KD                  1.0f
#define ARM_DAMPING_KD                 1.0f
#define ARM_TORQUE_FF                  0.0f

#define ARM_POT_ADC_MAX                4095U
#define ARM_POT_ADC_COUNTS             4096U
#define ARM_POT_DEAD_ADC               20U
#define ARM_POT_CENTER_SAMPLE_COUNT    25U
#define ARM_POT_MEDIAN_SAMPLE_COUNT    5U
#define ARM_POT_STARTUP_MAX_SPREAD_ADC 80U
#define ARM_POT_MAX_STEP_ADC           64U
#define ARM_POT_FULL_SCALE_RAD         6.2831853f

/*
 * UART7 protocol, excluding the trailing newline:
 *   P + 14 raw ADC values (0000..4095) + * + 4-hex-digit CRC16
 * ESP32 performs no angle conversion. STM32 establishes the power-on
 * potentiometer zero and converts current ADC displacement to radians.
 */
#define ESP32_ARM_POT_COUNT            ARM_MOTOR_NUM
#define ESP32_ARM_CHANNEL_MASK         ((1U << ESP32_ARM_POT_COUNT) - 1U)
#define ESP32_POT_DIGITS               4U
#define ESP32_POT_DATA_LEN             (1U + (ESP32_ARM_POT_COUNT * ESP32_POT_DIGITS))
#define ESP32_POT_CRC_HEX_LEN          4U
#define ESP32_POT_FRAME_LEN            (ESP32_POT_DATA_LEN + 1U + ESP32_POT_CRC_HEX_LEN)
#define ESP32_UART_RX_RING_SIZE         512U
#define ESP32_UART_LINE_SIZE            96U

/* Native USB CDC protocol used by ROS 2 on /dev/ttyACM*. */
#define ROS2_USB_MAGIC_0               0xAAU
#define ROS2_USB_MAGIC_1               0x55U
#define ROS2_USB_VERSION               0x01U
#define ROS2_USB_HEADER_SIZE           8U
#define ROS2_USB_CRC_SIZE              2U
#define ROS2_USB_MAX_PAYLOAD_SIZE      224U
#define ROS2_USB_MAX_FRAME_SIZE        \
	(ROS2_USB_HEADER_SIZE + ROS2_USB_MAX_PAYLOAD_SIZE + ROS2_USB_CRC_SIZE)

#define ROS2_USB_MSG_HELLO             0x01U
#define ROS2_USB_MSG_ENABLE            0x02U
#define ROS2_USB_MSG_DISABLE           0x03U
#define ROS2_USB_MSG_COMMAND           0x10U
#define ROS2_USB_MSG_STATE             0x11U

#define ROS2_USB_STATUS_ENABLED        0x01U
#define ROS2_USB_STATUS_COMMAND_FRESH  0x02U
#define ROS2_USB_STATUS_HOME_VALID     0x04U

typedef enum
{
	ARM_CONTROL_SOURCE_NONE = 0,
	ARM_CONTROL_SOURCE_UART7_POT = 1,
	ARM_CONTROL_SOURCE_USB_ROS = 2
} arm_control_source_e;

typedef enum
{
	CHASSIS_OPEN,
	CHASSIS_STATE,
	CHASSIS_NO_MOVE
} chassis_mode_e;

typedef struct
{
	motor_info_t arm_motor[ARM_MOTOR_NUM];
	motor_info_t speed_motor[4];
	motor_info_t angle_motor[4];
	chassis_mode_e chassis_mode;
} chassis_move_t;

extern chassis_move_t chassis_move;
extern volatile uint8_t arm_motor_feedback_ready[ARM_MOTOR_NUM];
extern volatile uint32_t arm_motor_feedback_tick[ARM_MOTOR_NUM];

/* Useful live values for the Keil Watch window during commissioning. */
extern volatile uint16_t arm_feedback_ready_mask;
extern volatile uint16_t arm_enabled_mask;
extern volatile uint16_t arm_fault_mask;
extern volatile uint8_t arm_pot_calibrated;
extern volatile uint8_t arm_teleop_link_active;
extern volatile uint16_t arm_pot_valid_mask;
extern volatile uint16_t arm_pot_runtime_fault_mask;
extern volatile uint32_t arm_uart_valid_frame_count;
extern volatile uint32_t arm_uart_crc_error_count;
extern volatile uint32_t arm_uart_overflow_count;
extern volatile uint32_t arm_can_tx_error_count[ARM_CAN_NUM];
extern volatile uint32_t arm_motor_rehome_count[ARM_MOTOR_NUM];
extern volatile uint8_t arm_control_source;
extern volatile uint8_t arm_ros_enabled;
extern volatile uint8_t arm_ros_command_fresh;
extern volatile uint32_t arm_usb_valid_frame_count;
extern volatile uint32_t arm_usb_crc_error_count;
extern volatile uint32_t arm_usb_tx_busy_count;

void CHASSIS_TASK(void const *argument);
void chassis_int(void);
void motor_id_int(void);
void motor_max_int(void);

/* Legacy declarations retained because the Cube/Keil project already references them. */
void angle_motor_all_enable(void);
void angle_motor_all_disable(void);
void speed_motor_all_enable(void);
void speed_motor_all_disable(void);
void chssis_flag_to_tx(void);
void chassis_self_test(void);

#endif
