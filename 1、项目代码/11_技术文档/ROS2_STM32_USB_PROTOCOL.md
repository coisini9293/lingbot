# ROS 2 / STM32 serial protocol v1

The current transport is a `115200 8N1` UART7 link through a CH341 USB-to-TTL
adapter. The binary framing below is transport-independent.

All multibyte integers and IEEE-754 `float32` values are little-endian.

## Frame

| Offset | Size | Field |
| --- | ---: | --- |
| 0 | 1 | magic `0xAA` |
| 1 | 1 | magic `0x55` |
| 2 | 1 | protocol version `0x01` |
| 3 | 1 | message type |
| 4 | 2 | sequence |
| 6 | 2 | payload length |
| 8 | N | payload |
| 8+N | 2 | CRC16-CCITT-FALSE |

CRC starts at the version byte and ends at the last payload byte. Initial CRC
is `0xFFFF`, polynomial is `0x1021`, and there is no final XOR.

## Message types

| Type | Direction | Purpose |
| --- | --- | --- |
| `0x01` | PC -> STM32 | HELLO / request state |
| `0x02` | PC -> STM32 | enable position stiffness |
| `0x03` | PC -> STM32 | leave position stiffness and use damping |
| `0x10` | PC -> STM32 | position command |
| `0x11` | STM32 -> PC | motor state |

## Position command payload

`joint_count:u8`, `valid_mask:u16`, then `joint_count` target positions as
`float32` radians. Joint index 0 is CAN1 motor `0x01`; indices 0..6 are CAN1 and
indices 7..13 are CAN2.

## State payload

The payload is:

1. `joint_count:u8`
2. `ready_mask:u16`
3. `fault_mask:u16`
4. `status_flags:u8`
5. `position[joint_count]:float32`
6. `velocity[joint_count]:float32`
7. `effort[joint_count]:float32`
8. `mos_temperature[joint_count]:u8`
9. `rotor_temperature[joint_count]:u8`

Status bits are `0x01 enabled`, `0x02 command fresh`, and `0x04 home valid`.
Positions reported to ROS are relative to the motor position captured at STM32
startup.
