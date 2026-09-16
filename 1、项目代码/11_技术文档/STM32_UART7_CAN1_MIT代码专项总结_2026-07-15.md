# STM32 UART7、CAN1 与 MIT 模式代码专项总结

日期：2026-07-15  
固件工程：`G:\iwen-codex\codex-list\ros_contral\H7_arm8_v2_8`
当前目标：由 ROS 2 经 UART7 控制 CAN1 上的达妙电机 `0x01`

## 1. 文档目的

本文单独总结此前工作记录中没有完整展开的 STM32 固件。内容包括：

- FreeRTOS 任务及并发边界。
- UART7 接收、中断环形缓冲区和帧解析。
- ROS 2 与 STM32 的二进制协议。
- FDCAN1 与达妙 MIT 模式控制。
- 真实电机反馈、使能确认和故障状态。
- 上电位置作为相对零点的实现。
- 限位、斜坡、超时和保持策略。
- 从 1 个关节扩展到双 CAN、14 个关节时已有的结构和仍需完成的工作。

Gazebo 到实物的操作过程另见：

- [ROS 2 Jazzy Gazebo 到实物阶段工作总结](ROS2_Gazebo到实物阶段工作总结_2026-07-15.md)

## 2. 当前硬件与参数

| 项目 | 当前值 |
|---|---|
| MCU 通信串口 | UART7 |
| UART7 引脚 | PE8/TX、PE7/RX |
| 串口参数 | 115200 bit/s、8 数据位、1 停止位、无校验、无流控 |
| UART7 中断优先级 | 5 |
| 实物控制 CAN | FDCAN1 |
| CAN 帧格式 | Classic CAN、标准 11 位 ID |
| CAN 模式 | Normal，自动重发开启 |
| CAN 波特率 | 1 Mbit/s |
| 电机 | DM-J4310-2EC / 4310P-2EC |
| 电机控制模式 | MIT 模式 |
| 控制 ID | `0x01` |
| Master ID / 反馈 ID | `0x11` |
| MIT 位置量程 | `[-12.5, +12.5] rad` |
| MIT 速度量程 | `[-30, +30] rad/s` |
| MIT 力矩量程 | `[-10, +10] N·m` |
| 当前 Kp | 20.0 |
| 当前 Kd | 1.0 |
| 前馈力矩 | 0.0 N·m |
| ROS 相对运动范围 | `[-0.5235988, +0.5235988] rad`，约正负 30 度 |
| 最大目标变化速度 | 1.0 rad/s |

MIT 的 `P_MAX`、`V_MAX` 和 `T_MAX` 必须与电机当前配置一致。若上位机修改过电机参数，固件与 ROS 2 解码范围也必须同步修改，否则反馈和控制量会失真。

## 3. 固件总体结构

当前固件把“串口命令到 CAN 输出”集中交给一个 RTOS 任务处理：

```text
UART7 RX 中断
    |
    | 每次接收 1 字节
    v
512 字节环形缓冲区
    |
    | 临界区内取数据
    v
CHASSIS_TASK，10 ms 周期
    |
    +--> AA55 帧同步、长度检查、CRC 检查
    +--> HELLO / ENABLE / DISABLE / COMMAND
    +--> 上电零点、限位、目标斜坡、命令超时
    +--> FDCAN1 MIT 控制帧
    +--> 每 20 ms 通过 UART7 回传 STATE

FDCAN1 RX FIFO0 中断
    |
    +--> 解码电机状态、位置、速度、力矩和温度
    +--> 更新时间戳与 ready 标志
```

这样设计的核心是只有 `CHASSIS_TASK` 拥有控制命令状态并决定 CAN 输出。UART7 和 FDCAN 中断只搬运或更新必要数据，不在中断中运行完整控制流程。

## 4. FreeRTOS 配置与并发处理

### 4.1 任务配置

[freertos.c](H7_arm8_v2_8/Core/Src/freertos.c) 当前只创建一个业务线程：

```text
名称：NCHASSIS_TASK
入口：CHASSIS_TASK
优先级：osPriorityAboveNormal
栈深度：512
```

控制任务先等待 1000 ms，让电源、CAN 收发器和电机完成上电，然后执行：

1. 初始化 14 个预留电机对象的 ID 与量程。
2. 启动 FDCAN1 和 FDCAN2、过滤器及 RX 中断。
3. 启动 UART7 单字节中断接收。
4. 对 CAN1 的第 1 电机发送一次 MIT 使能帧。
5. 进入 10 ms 周期循环。

主循环每次执行：

1. 保证 UART7 接收中断仍处于启动状态。
2. 从环形缓冲区读取并解析串口帧。
3. 在首次有效 CAN 反馈时捕获上电位置。
4. 执行目标超时、斜坡和 MIT 输出。
5. 每 20 ms 发布一次 STATE 帧。

使用 `vTaskDelayUntil` 保持控制周期约为 10 ms，即 100 Hz，而不是简单累积延时。

### 4.2 中断与任务之间的数据保护

UART7 RX 中断写环形缓冲区，任务读取环形缓冲区。读取以及 CAN 反馈快照使用 `taskENTER_CRITICAL()` 和 `taskEXIT_CRITICAL()`，避免任务读取到一半更新的数据。

CAN RX 中断更新以下共享数据：

- `arm_motor_feedback_ready[]`
- `arm_motor_feedback_tick[]`
- `motor_info_t` 中的状态、位置、速度、力矩和温度

控制任务不会长期持有临界区，只在复制反馈快照时短暂关中断。浮点计算、串口发送和 CAN 发送均在临界区之外执行。

### 4.3 所有权原则

当前版本不再让多个旧任务同时控制相同电机。`RC_TASK`、`CONTROL_TASK` 等旧文件仍可能保留在工程目录作为历史接口，但最终控制链路为：

```text
UART7 ISR -> ring buffer -> CHASSIS_TASK -> FDCAN1
```

扩展 14 关节时，应继续保持单一控制所有者，或使用明确的消息队列与仲裁层，不能让多个任务直接向同一 CAN ID 发不同模式的命令。

## 5. UART7 实现

### 5.1 初始化

[usart.c](H7_arm8_v2_8/Core/Src/usart.c) 配置：

```text
PE8  -> UART7_TX
PE7  -> UART7_RX
115200, 8N1
无硬件流控
UART FIFO 模式关闭
UART7_IRQn priority = 5
```

[main.c](H7_arm8_v2_8/Core/Src/main.c) 在进入 RTOS 前调用 `MX_UART7_Init()`。USB Device 初始化代码仍可能存在于 CubeMX 工程，但它不再承担 ROS 2 命令链路。

### 5.2 接收环形缓冲区

[CHASSIS_TASK.c](H7_arm8_v2_8/Task/CHASSIS_TASK.c) 使用：

```text
环形缓冲区大小：512 字节
HAL_UART_Receive_IT：每次接收 1 字节
任务临时读取块：64 字节
```

`HAL_UART_RxCpltCallback()` 收到一个字节后将其压入环形缓冲区，并立即重新启动下一字节接收。`HAL_UART_ErrorCallback()` 也会重新启动接收，避免一次串口错误后永久停止。

当环形缓冲区满时，代码丢弃最旧字节并保留最新字节。这样做的目的是让帧解析器尽快重新找到新的 `AA 55` 帧头，而不是因旧积压数据永久失步。

### 5.3 发送

STATE 帧使用阻塞式 `HAL_UART_Transmit()`，超时为 20 ms。当前单关节状态帧约 30 字节，在 115200 bit/s 下发送时间约 2.6 ms，低于 20 ms 超时并可满足 50 Hz 状态频率。

扩展到 14 关节后，单帧会接近 212 字节，50 Hz 时串口占用会明显增加。届时建议重新计算带宽，并考虑以下方案之一：

- 降低状态发布频率。
- 使用 DMA TX。
- 提高 UART 波特率。
- 只回传本周期发生变化或被请求的关节。

## 6. ROS 2 与 STM32 二进制帧协议

### 6.1 通用帧结构

```text
偏移  大小  字段
0     1     Magic 0 = 0xAA
1     1     Magic 1 = 0x55
2     1     Version = 0x01
3     1     Message Type
4     2     Sequence，uint16 little-endian
6     2     Payload Length，uint16 little-endian
8     N     Payload
8+N   2     CRC16，uint16 little-endian
```

最大 payload 为 224 字节。多字节整数与 `float32` 都按 little-endian 传输；浮点数使用 IEEE 754 单精度格式。

CRC 参数：

| 项目 | 值 |
|---|---|
| 算法 | CRC-16/CCITT-FALSE |
| 多项式 | `0x1021` |
| 初始值 | `0xFFFF` |
| 输入反转 | 否 |
| 输出反转 | 否 |
| 最终异或 | `0x0000` |
| 覆盖范围 | 从 Version 字节到 payload 末尾，不包含 `AA 55` 和 CRC 本身 |

### 6.2 消息类型

| 类型 | 值 | 方向 | 功能 |
|---|---:|---|---|
| HELLO | `0x01` | ROS 2 -> STM32 | 探测固件并请求立即回传状态 |
| ENABLE | `0x02` | ROS 2 -> STM32 | 请求实际电机进入 MIT 使能状态 |
| DISABLE | `0x03` | ROS 2 -> STM32 | 清除请求并发送实际 MIT 失能帧 |
| COMMAND | `0x10` | ROS 2 -> STM32 | 发送一个或多个关节相对位置目标 |
| STATE | `0x11` | STM32 -> ROS 2 | 回传就绪、故障和关节反馈 |

代码中的部分函数仍沿用 `ros2_usb_*` 名称，这是早期 USB CDC 方案遗留的命名。当前这些函数实际通过 UART7 读写，不代表仍使用 USB CDC。

### 6.3 COMMAND payload

```text
uint8   joint_count
uint16  valid_mask
float32 positions[joint_count]
```

规则：

- `joint_count` 必须在 1 到 14 之间。
- payload 长度必须严格等于 `3 + joint_count * 4`。
- `valid_mask` 的 bit 0 对应 `joint1`。
- 当前固件只实际处理 bit 0 和第一个位置值。
- NaN 或超出电机物理编码范围正负 12.5 rad 的输入会被拒绝。
- 有效输入随后被钳位到 joint1 的正负 0.5235988 rad 软件范围。

### 6.4 STATE payload

```text
uint8   joint_count
uint16  ready_mask
uint16  fault_mask
uint8   status

每个关节重复：
float32 position
float32 velocity
float32 effort
uint8   mos_temperature
uint8   rotor_temperature
```

每个关节占 14 字节。当前 `joint_count=1`，所以 payload 为 20 字节。

状态位：

| 位 | 宏 | 含义 |
|---|---|---|
| `0x01` | `ROS2_USB_STATUS_ENABLED` | 已收到 ENABLE 请求，且真实 CAN 反馈状态为 1 |
| `0x02` | `ROS2_USB_STATUS_COMMAND_FRESH` | 最近 300 ms 内收到过有效 COMMAND |
| `0x04` | `ROS2_USB_STATUS_HOME_VALID` | 上电位置已捕获且反馈仍可用 |

`ready_mask` 与 `fault_mask` 按关节编号使用 bit 位。当前 bit 0 对应 CAN1 电机 `0x01`。

## 7. 串口帧解析与抗失步

解析器采用流式状态：

1. 寻找 `0xAA`。
2. 验证下一个字节为 `0x55`。
3. 收满 8 字节固定头后读取 payload 长度。
4. payload 超过 224 字节时立即丢弃。
5. 收到预期长度后验证版本、完整长度与 CRC。
6. 校验成功后才分发消息。

若帧头、长度或 CRC 错误，当前帧不会影响电机目标。后续字节流可再次从新的 `AA 55` 同步。

## 8. CAN 初始化与反馈映射

### 8.1 FDCAN 参数

[fdcan.c](H7_arm8_v2_8/Core/Src/fdcan.c) 中 FDCAN1 和 FDCAN2 均配置为：

```text
Classic CAN
Normal mode
Auto retransmission enabled
NominalPrescaler = 1
NominalSyncJumpWidth = 20
NominalTimeSeg1 = 59
NominalTimeSeg2 = 20
```

在当前 80 MHz FDCAN 内核时钟下，对应 1 Mbit/s 标称速率。

[bsp_fdcan.c](H7_arm8_v2_8/BSP/bsp_fdcan.c) 启动两路 FDCAN、配置 FIFO0 接收与新消息中断。硬件过滤器接收标准数据帧，回调中再按反馈 ID 范围进行软件映射。

### 8.2 双 CAN、14 电机预留映射

| 总线 | 控制 ID | Master/反馈 ID | 数组索引 |
|---|---|---|---|
| CAN1 | `0x01` 到 `0x07` | `0x11` 到 `0x17` | 0 到 6 |
| CAN2 | `0x01` 到 `0x07` | `0x11` 到 `0x17` | 7 到 13 |

同一 CAN 总线内 ID 必须唯一；CAN1 与 CAN2 是两条独立物理总线，因此两路可以分别复用 `0x01` 到 `0x07` 和 `0x11` 到 `0x17`。

当前宏 `ARM_ACTIVE_MOTOR_NUM` 为 1，所以虽然数组和反馈映射已为 14 个电机保留空间，控制循环和 STATE 只启用 CAN1 的第一个电机。

### 8.3 反馈解码

达妙反馈帧解析为：

```text
byte 0 high nibble : motor state
byte 0 low nibble  : motor ID
byte 1..2          : position，16 bit
byte 3 + byte 4 hi : velocity，12 bit
byte 4 lo + byte 5 : torque，12 bit
byte 6             : MOS temperature
byte 7             : rotor temperature
```

整数按 `P_MAX`、`V_MAX` 和 `T_MAX` 线性转换为实际物理量。每次收到 `0x11` 到 `0x17` 的反馈后，固件更新对应电机对象、反馈时间戳和 ready 标志。

超过 100 ms 没有新的 CAN 反馈时，该关节在任务快照中被视为 not ready。

## 9. MIT 控制帧

### 9.1 使能与失能

发送到控制 ID `0x01`：

```text
使能：FF FF FF FF FF FF FF FC
失能：FF FF FF FF FF FF FF FD
```

### 9.2 位置控制帧

MIT 位置命令由以下五个量组成：

```text
position : 16 bit
velocity : 12 bit
Kp       : 12 bit，范围 0..500
Kd       : 12 bit，范围 0..5
torque   : 12 bit
```

8 字节布局：

```text
byte 0 : position[15:8]
byte 1 : position[7:0]
byte 2 : velocity[11:4]
byte 3 : velocity[3:0] | Kp[11:8]
byte 4 : Kp[7:0]
byte 5 : Kd[11:4]
byte 6 : Kd[3:0] | torque[11:8]
byte 7 : torque[7:0]
```

所有输入在编码前都会钳位到配置量程，防止浮点值转换后溢出位域。

当前正常位置保持命令为：

```text
position = 斜坡处理后的绝对目标
velocity = 0
Kp       = 20
Kd       = 1
torque   = 0
```

在尚未取得上电位置、未收到 ROS 2 使能请求或电机尚未反馈已使能时，固件使用 `Kp=0`、`Kd=1` 的阻尼命令，不主动拉向未知位置。

## 10. 上电零点与相对位置

固件不会把电机编码器绝对零点直接当作 ROS 关节零点。首次收到状态为 0 或 1 的有效反馈后：

```text
home_position      = 当前电机绝对位置
requested_position = home_position
applied_position   = home_position
home_valid         = true
```

ROS 2 发来的 `joint1` 是相对上电位置的目标：

```text
absolute_target = home_position + direction * relative_target
```

当前 `direction=+1`。STATE 回传给 ROS 2 时执行反向换算：

```text
relative_position = direction * (feedback_position - home_position)
relative_velocity = direction * feedback_velocity
relative_effort   = direction * feedback_torque
```

因此每次上电时机械臂所在姿态都会成为本次运行的相对零位。上电前必须把关节放在安全姿态并做好机械支撑。

## 11. 控制状态机

### 11.1 上电和等待反馈

- 任务启动约 1 秒后初始化 CAN 与串口。
- 固件发送一次 MIT 使能帧，使电机能够开始回传有效状态。
- 未捕获 home 时只发送 `Kp=0`、`Kd=1` 的阻尼命令。
- 只有状态 0 或 1 被视为可用于捕获 home。

### 11.2 ROS 2 请求使能

收到 ENABLE 时必须同时满足：

- home 已有效。
- CAN 反馈未超时。
- 电机状态为 0 或 1。

满足后固件发送真实 MIT 使能帧，并将 `ros2_enable_requested` 置 1。若电机仍反馈状态 0，每隔 100 ms 重试使能。

只有当电机反馈状态真正变为 1 时：

- STATE 的 enabled 位才置 1。
- 固件才使用 `Kp=20`、`Kd=1` 输出位置保持命令。

这项逻辑修复了旧版本“软件已标记 enabled，但真实电机并未使能”的问题。

### 11.3 接收位置命令

有效 COMMAND 会更新相对目标和时间戳。目标先经过正负 30 度限位，然后转换为绝对位置，再被正负 12.5 rad 物理编码范围钳位。

`applied_position` 不会跳到新目标，而是按最大 1 rad/s 逐周期逼近。10 ms 周期下，每周期最大变化约 0.01 rad。

### 11.4 命令超时

超过 300 ms 未收到新 COMMAND 时：

- `command_fresh` 清零。
- `requested_position` 固定为最后一次已经应用的目标。
- 若真实电机仍使能且反馈正常，继续用位置环保持该位置。

所以当前超时策略是“保持最后安全目标”，不是自动失能。这个策略适合避免关节因突然失能坠落，但系统仍需硬件急停和机械限位。

### 11.5 反馈丢失或异常状态

若反馈超过 100 ms 未更新，或状态不是 0/1：

- 清除 ROS 2 使能请求。
- 保持最后应用目标。
- 不再报告 enabled。
- 根据条件置位 `fault_mask`。

桥接节点看到未使能后会重新走 ENABLE 握手，但只有反馈恢复到可用状态后 STM32 才接受。

### 11.6 DISABLE

收到 DISABLE 后：

- 清除使能请求。
- 清除命令新鲜状态。
- 保留最后目标。
- 发送真实 MIT 失能帧 `... FD`。

## 12. 电机状态与故障解释

当前固件按手册使用的主要状态：

| 状态 | 含义 | 固件处理 |
|---:|---|---|
| 0 | Disabled | 可捕获 home，可接受 ENABLE |
| 1 | Enabled | 可正常位置控制 |
| 2 | 输出编码器未校准/异常 | fault，不用于控制 |
| 8 | 过压 | fault |
| 9 | 欠压 | fault |
| A | 过流 | fault |
| B | MOS 过温 | fault |
| C | 电机绕组过温 | fault |
| D | 通信丢失 | fault |
| E | 过载 | fault |

当前 STATE 协议没有单独发送原始 state nibble，而是通过 ready、enabled 和 fault 位反映其结果。后续调试 14 关节时，建议为 STATE 增加每关节原始状态码，便于 ROS 2 精确显示故障原因。

## 13. 安全限制

| 安全项 | 当前值 | 行为 |
|---|---:|---|
| 相对位置限位 | 正负 0.5235988 rad | 最终在 STM32 钳位 |
| 电机编码范围 | 正负 12.5 rad | MIT 编码前再次钳位 |
| 目标斜坡 | 1 rad/s | 避免指令跳变 |
| 命令超时 | 300 ms | 保持最后应用目标 |
| CAN 反馈超时 | 100 ms | 清除使能请求，报告异常 |
| 使能重试 | 100 ms | 等待真实反馈 state=1 |
| 状态周期 | 20 ms | 50 Hz 回传 ROS 2 |
| 控制周期 | 10 ms | 100 Hz MIT 输出 |

这里的正负 30 度是相对于上电位置，不是绝对编码器正负 30 度。例如 home 为 `-0.2696 rad` 时，正向相对终点的绝对反馈约为 `+0.2540 rad`。

改变运动范围时，必须同步检查 ROS 键盘节点、Gazebo-to-real 桥接参数、URDF/MoveIt 限位和 STM32 限位。STM32 限位应作为最后一道保护保留。

## 14. 主要文件职责

| 文件 | 当前职责 |
|---|---|
| [Task/CHASSIS_TASK.h](H7_arm8_v2_8/Task/CHASSIS_TASK.h) | 电机数量、ID、MIT 量程、周期、超时、限位、协议类型和状态位 |
| [Task/CHASSIS_TASK.c](H7_arm8_v2_8/Task/CHASSIS_TASK.c) | RTOS 控制循环、home、斜坡、握手、UART 环形缓冲区、协议解析和 STATE 发布 |
| [Core/Src/freertos.c](H7_arm8_v2_8/Core/Src/freertos.c) | 创建唯一业务控制线程，规定控制所有权 |
| [Core/Src/main.c](H7_arm8_v2_8/Core/Src/main.c) | 初始化 UART7、FDCAN1/2 与 RTOS |
| [Core/Src/usart.c](H7_arm8_v2_8/Core/Src/usart.c) | UART7 115200 8N1、PE7/PE8 和 IRQ 配置 |
| [Core/Src/fdcan.c](H7_arm8_v2_8/Core/Src/fdcan.c) | FDCAN1/2 Classic CAN、1 Mbit/s 时序和 GPIO |
| [BSP/bsp_fdcan.c](H7_arm8_v2_8/BSP/bsp_fdcan.c) | CAN 启动、过滤、收发、双总线反馈 ID 到数组索引映射 |
| [BSP/bsp_motor.c](H7_arm8_v2_8/BSP/bsp_motor.c) | MIT 使能/失能、5 参数打包、反馈解码、CAN1/CAN2 发送封装 |

## 15. 从 1 关节扩展到 14 关节

当前已经具备：

- `ARM_CAN_NUM=2`。
- 每路 CAN 预留 7 个电机。
- 14 个 `motor_info_t`、home、requested、applied、ready 和 timestamp 数组。
- CAN1 与 CAN2 的 `0x11..0x17` 独立反馈映射。
- CAN1 与 CAN2 的 MIT 使能、失能和控制函数。
- COMMAND 的 `joint_count`、`valid_mask` 和位置数组格式。
- STATE 的按关节重复 14 字节格式。

扩展前仍需完成：

1. 将 `ARM_ACTIVE_MOTOR_NUM` 从 1 改为实际启用数量。
2. 把只处理索引 0 的 home、enable、control、command 和 state 逻辑改为遍历活动关节。
3. 为每个关节配置独立方向、相对最小/最大角、最大速度、Kp、Kd 和力矩上限。
4. 确认两条 CAN 上每台电机的控制 ID 与 Master ID。
5. 对 CAN2 的 7 个电机逐台验证反馈映射。
6. 在 ROS 2 URDF、ros2_control、MoveIt 和串口桥中加入相同顺序的 14 个 joint 名称。
7. 评估 14 关节 STATE 在 115200 bit/s 下的带宽。
8. 增加每关节原始电机状态码、通信错误计数和独立故障复位。
9. 加入总急停输入、关节级使能掩码与机械限位验证。

建议按 1、2、4、7、14 关节分阶段启用，每次只新增少量关节并保存标定表，不要一次性打开全部电机。

## 16. 最终编译产物

Keil 构建工具：

```text
ARM Compiler V5.06 update 7, build 960
Target: H7_CHASSIS
```

最终构建结果：

```text
Program Size: Code=39900 RO-data=948 RW-data=492 ZI-data=43844
0 Error(s), 0 Warning(s)
Build Time: 00:00:34
```

HEX 文件：

```text
G:\iwen-codex\codex-list\ros_contral\H7_arm8_v2_8\MDK-ARM\H7_CHASSIS\H7_CHASSIS.hex
```

SHA-256：

```text
D4CDF657D41492B2F1F4C52B385C96D289E6E57BEDC7D2E26AF47DB23386A5EF
```

构建日志：

- [ros2_enable_build.log](H7_arm8_v2_8/MDK-ARM/ros2_enable_build.log)

烧录后若行为与本文不一致，可先对 HEX 重新计算 SHA-256，确认使用的是本次验证通过的固件。

## 17. 最终验证结论

当前固件已经完成并验证：

- UART7 与 CH341 双向通信正常。
- 二进制帧同步、长度和 CRC 校验正常。
- FreeRTOS 控制链路不存在多个任务争抢同一电机的问题。
- CAN1 能收到 Master ID `0x11` 的有效反馈。
- MIT 使能由真实电机状态确认，不再使用虚假的软件 enabled。
- 上电位置能够成为本次运行的 ROS 相对零点。
- 位置命令经过正负 30 度限位和 1 rad/s 斜坡。
- 300 ms 命令超时后保持最后位置。
- ROS 2 Gazebo 镜像命令能够驱动真实 `0x01` 电机。
- 电机已经能够正常启动。

当前结论只适用于已验证的 CAN1 第 1 关节。14 关节所需的数据结构已经预留，但每个新增关节仍必须逐台完成方向、零位、限位、PID 和负载测试。
