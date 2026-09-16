# ESP32 chassis and lift control

STM32 receives ESP32 data on UART7, 115200 8N1.

UART wiring:
- ESP32 receiver GPIO17 TX -> STM32 PE7 UART7_RX
- STM32 PE8 UART7_TX is configured but not required for this one-way control link
- ESP32 receiver GND -> STM32 GND

ESP32 sender wiring:
- Chassis joystick VRX -> GPIO34
- Chassis joystick VRY -> GPIO35
- Chassis joystick SW -> GPIO32 to GND
- Lift joystick VRX -> GPIO36
- Lift joystick SW -> GPIO33 to GND
- Joystick VCC -> ESP32 3V3
- GND -> ESP32 GND

Bluetooth:
- Sender sketch: `esp32_chassis_lift_sender/esp32_chassis_lift_sender.ino`
- Receiver sketch: `esp32_chassis_lift_receiver/esp32_chassis_lift_receiver.ino`
- Sender target receiver MAC: `A0:A3:B3:2E:8B:C2`

Bluetooth packet from sender to receiver keeps the old chassis fields first:

```text
JOY,seq,dir,rawX,rawY,normX,normY,SW,liftRawX,liftNormX,liftSW
```

STM32 control packet:

```text
XXXYYYZZZ\n
```

- `XXX`: chassis joystick X normalized to `-100..100`, then plus 100.
- `YYY`: chassis joystick Y normalized to `-100..100`, then plus 100.
- `ZZZ`: lift joystick X normalized to `-100..100`, then plus 100.
- The first six digits `XXXYYY` are the same chassis packet used by the earlier chassis-only program.
- Stop packet: `100100100`.

CAN output:
- CAN2 controls the four chassis motors through `speed_motor[0..3]`.
- CAN1 controls the lift motor.
- Default lift motor CAN ID is `0x01`.
- Default CAN1 lift command ID is `0x201`.

Direction/speed adjustment:
- ESP32 sender axis direction: `CHASSIS_X_SIGN`, `CHASSIS_Y_SIGN`, `LIFT_X_SIGN`.
- STM32 chassis left/right direction: `JOY_Y_SIGN` in `Task/CHASSIS_TASK.c`.
- STM32 lift direction: `LIFT_DIR` in `Task/CHASSIS_TASK.c`.
- STM32 lift speed: `LIFT_MAX_SPEED` in `Task/CHASSIS_TASK.c`.
- If the lift motor is not CAN ID `0x01`, change `LIFT_CAN1_MOTOR_CAN_ID`.
