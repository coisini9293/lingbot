# ROS 2 / STM32 binary protocol v1

ESP32 只透明转发该协议。所有多字节整数和 IEEE-754 `float32` 都是小端。

## 帧

| 偏移 | 长度 | 字段 |
|---:|---:|---|
| 0 | 1 | `0xAA` |
| 1 | 1 | `0x55` |
| 2 | 1 | 版本 `0x01` |
| 3 | 1 | 消息类型 |
| 4 | 2 | sequence |
| 6 | 2 | payload length |
| 8 | N | payload |
| 8+N | 2 | CRC16-CCITT-FALSE，小端 |

CRC 从版本字节开始，覆盖到 payload 最后一个字节。初值 `0xFFFF`，多项式
`0x1021`，无 final XOR。

## 消息类型

| 类型 | 方向 | 功能 |
|---:|---|---|
| `0x01` | ROS -> STM32 | HELLO/请求状态 |
| `0x02` | ROS -> STM32 | ENABLE位置刚度控制 |
| `0x03` | ROS -> STM32 | DISABLE并回到阻尼状态 |
| `0x10` | ROS -> STM32 | 关节相对位置命令 |
| `0x11` | STM32 -> ROS | 电机状态与反馈 |

## COMMAND payload

```text
joint_count:u8
valid_mask:u16
position[joint_count]:float32
```

位置单位为 rad，相对于 STM32 本次上电捕获的真实电机初始位置。索引 0..6 是 CAN1
左臂，索引 7..13 是 CAN2 右臂。

## STATE payload

```text
joint_count:u8
ready_mask:u16
fault_mask:u16
status:u8
position[joint_count]:float32
velocity[joint_count]:float32
effort[joint_count]:float32
mos_temperature[joint_count]:u8
rotor_temperature[joint_count]:u8
```

状态位：`0x01 enabled`、`0x02 command fresh`、`0x04 home valid`。
