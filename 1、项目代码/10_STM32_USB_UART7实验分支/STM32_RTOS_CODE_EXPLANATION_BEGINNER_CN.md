# STM32H723 双臂控制程序与 FreeRTOS 零基础讲解

本文对应工程：

```text
G:\iwen-codex\codex-list\two_robot\robot_stm32_ros_usb_uart7
```

它面向没有接触过 RTOS 的读者。阅读目标不是一次记住全部函数，而是先建立一条清楚的主线：

```text
上电初始化 -> FreeRTOS 启动任务 -> 接收 UART7/USB 命令
-> 检查反馈和安全状态 -> 生成 14 个目标位置 -> CAN 发送 MIT 命令
-> CAN 中断接收电机反馈 -> 下一轮继续控制
```

## 1. 先认识工程中的主要文件

| 文件 | 作用 | 建议阅读顺序 |
|---|---|---:|
| `Core/Src/main.c` | 芯片上电入口，初始化时钟和外设，启动 RTOS | 1 |
| `Core/Src/freertos.c` | 创建 FreeRTOS 任务，设置优先级和任务栈 | 2 |
| `Task/CHASSIS_TASK.h` | 14 轴映射、参数、协议常量和调试变量声明 | 3 |
| `Task/CHASSIS_TASK.c` | 整个机械臂控制的核心逻辑 | 4 |
| `BSP/bsp_fdcan.c` | CAN 启动、过滤、发送和反馈中断 | 5 |
| `BSP/bsp_motor.c` | 达妙 MIT 命令编码及反馈解码 | 6 |
| `Core/Src/usart.c` | UART7 的 115200、8N1 和 PE7/PE8 配置 | 7 |
| `USB_DEVICE/App/usbd_cdc_if.c` | PA11/PA12 原生 USB CDC 收发缓冲区 | 8 |
| `Core/Src/stm32h7xx_it.c` | UART、CAN、USB 的底层中断入口 | 9 |

`Core` 主要由 STM32CubeMX 生成，`BSP` 是板级驱动，`Task` 是业务控制层。

## 2. 不使用 RTOS 和使用 RTOS 有什么区别

最简单的裸机程序通常是：

```c
int main(void)
{
    init_all();
    while (1)
    {
        read_command();
        control_motor();
    }
}
```

使用 FreeRTOS 后，`main()` 不再亲自永久执行控制循环。它先创建一个或多个任务，然后调用
`osKernelStart()` 启动调度器。调度器决定哪个任务在什么时候使用 CPU。

### 2.1 任务是什么

任务可以理解为一个永远不会主动返回的函数：

```c
void CHASSIS_TASK(void const *argument)
{
    for (;;)
    {
        do_control();
        vTaskDelayUntil(...);
    }
}
```

每个任务都有自己的：

- 运行位置，也就是下次从哪条指令继续。
- 栈，用于局部变量、函数参数和函数调用现场。
- 优先级。
- 状态，例如运行、就绪、延时或阻塞。

单核 STM32 在一个瞬间只执行一个普通任务。所谓“多个任务同时运行”，实际上是调度器快速切换任务。

### 2.2 中断不是任务

UART 收到一个字节、CAN 收到一帧、USB 收到一个数据包时，外设可以立即打断普通任务并进入中断函数。
中断应尽量短，只完成必须马上做的工作。本工程采用的原则是：

```text
中断：取走数据、记录时间、放入缓冲区
任务：校验协议、滤波、计算目标、执行安全判断
```

这样中断不会长时间占用 CPU，也不容易阻塞其他实时事件。

### 2.3 延时不是让芯片停机

任务调用 `osDelay(1000)` 后，这个任务进入延时状态约 1000 ms。CPU 可以去执行空闲任务、USB 中断、
CAN 中断或其他任务。因此 RTOS 延时和耗费 CPU 的空循环不同。

## 3. 上电后程序怎样开始

入口位于 `Core/Src/main.c` 的 `main()`：

1. `MPU_Config()`：设置内存保护属性。
2. `HAL_Init()`：初始化 HAL 和系统时间基准。
3. `SystemClock_Config()`：配置系统时钟，同时启用 USB 需要的 48 MHz 时钟源。
4. `MX_GPIO_Init()`、`MX_DMA_Init()`：初始化 GPIO 和 DMA。
5. `MX_FDCAN1_Init()`、`MX_FDCAN2_Init()`：配置左右臂 CAN 控制器。
6. `MX_UART7_Init()`：配置 UART7 为 115200、8 数据位、1 停止位、无校验。
7. `MX_USB_DEVICE_Init()`：启动原生 USB CDC 设备。
8. `MX_FREERTOS_Init()`：创建任务。
9. `osKernelStart()`：启动调度器。

调用 `osKernelStart()` 后，正常情况下不会再回到 `main()` 后面的 `while (1)`。以后真正工作的主循环在
`CHASSIS_TASK()` 中。

## 4. FreeRTOS 部分逐句解释

### 4.1 创建任务

`Core/Src/freertos.c` 中的关键代码是：

```c
osThreadDef(NCHASSIS_TASK, CHASSIS_TASK,
            osPriorityAboveNormal, 0, 1024);
NCHASSIS_TASKHandle = osThreadCreate(osThread(NCHASSIS_TASK), NULL);
```

参数含义：

| 参数 | 含义 |
|---|---|
| `NCHASSIS_TASK` | RTOS 对象名称 |
| `CHASSIS_TASK` | 任务入口函数 |
| `osPriorityAboveNormal` | 高于普通优先级 |
| `0` | 不使用多个任务实例 |
| `1024` | 任务栈深度参数 |

这个工程使用 CMSIS-RTOS v1 对 FreeRTOS 做了一层包装。虽然头文件注释把 `stacksize` 描述为字节，
当前适配实现却直接把 `1024` 传给 FreeRTOS 的 `xTaskCreate()` 作为栈单元数。Cortex-M7 的
`StackType_t` 为 4 字节，因此这里实际约分配 4 KB 任务栈。

14 轴 USB 状态数组和发送载荷已经声明为 `static`，放在全局静态内存，而不是每次进入函数都压入任务栈。
这是为了减小栈溢出的风险。

### 4.2 为什么 `freertos.c` 还有一个弱定义任务

文件末尾存在：

```c
__weak void CHASSIS_TASK(void const *argument)
{
    for (;;) { osDelay(1); }
}
```

`__weak` 表示弱定义。`Task/CHASSIS_TASK.c` 中存在同名的正常强定义，链接器会选择强定义。因此实际运行的是
`Task/CHASSIS_TASK.c` 的控制任务。弱定义只是 CubeMX 生成的备用入口，不会与真正函数同时运行。

### 4.3 空闲任务

当 `CHASSIS_TASK` 正在延时、没有其他普通任务可运行时，FreeRTOS 会运行 Idle Task。`freertos.c` 中的
`vApplicationGetIdleTaskMemory()` 为它提供静态任务控制块和栈。

### 4.4 当前没有创建哪些 RTOS 对象

当前工程没有创建用户互斥锁、信号量、消息队列或软件定时器。它使用：

- UART7 中断与单生产者/单消费者环形缓冲区传数据。
- USB 中断与 USB 环形缓冲区传数据。
- CAN 中断更新反馈，任务通过短临界区取得一致快照。

这是一个任务数量很少的结构。以后若增加日志任务、传感器任务或规划任务，再考虑使用队列和互斥锁。

## 5. `CHASSIS_TASK` 是整个程序的主循环

任务开始时执行：

```c
osDelay(1000U);
chassis_int();
esp32_uart_start_rx();
arm_enable_all_once();
```

含义如下：

1. 上电后等待 1 秒，让电源和外设稳定。
2. 清空软件状态、分配电机 ID、启动 CAN 和 CAN 接收中断。
3. 启动 UART7 单字节中断接收。
4. 左右总线交替发送 14 个电机使能命令，每对之间间隔 3 ms，避免瞬间塞满发送 FIFO。

然后进入永久循环，每 10 ms 执行一次：

```c
esp32_uart_ensure_rx();
esp32_process_rx();
ros2_usb_process_rx();
arm_capture_home_positions();
arm_check_control_source_timeout();
arm_apply_control();
ros2_usb_send_state();       // 每 20 ms 才发送一次
vTaskDelayUntil(..., 10 ms);
```

控制频率是 100 Hz，USB 状态反馈频率是 50 Hz。

### 5.1 为什么用 `vTaskDelayUntil()`

普通 `osDelay(10)` 是“从执行到这一行开始再等 10 ms”。如果前面计算用了 3 ms，完整周期会变成约 13 ms。

`vTaskDelayUntil()` 是“尽量在固定时间点唤醒”。只要本轮计算没有超过 10 ms，下一轮仍保持约 10 ms 周期，
因此更适合电机控制。

## 6. 14 个电机如何放进数组

程序没有为每个电机写一套重复变量，而是用长度为 14 的数组：

| 数组索引 | CAN | 机械臂 | Control ID | Master ID |
|---:|---|---|---:|---:|
| 0..6 | CAN1 | 左臂 joint1..joint7 | 0x01..0x07 | 0x11..0x17 |
| 7..13 | CAN2 | 右臂 joint1..joint7 | 0x01..0x07 | 0x11..0x17 |

两条 CAN 总线彼此独立，所以左右臂可以使用相同 ID。`arm_index_is_can1()` 用索引是否小于 7 判断应发送到哪条总线。

### 6.1 Control ID 与 Master ID

- Control ID：STM32 向电机发命令时使用的 CAN 标识符。
- Master ID：电机向 STM32 返回反馈时使用的 CAN 标识符。

`motor_id_int()` 为每条总线分别设置 `0x01..0x07` 和 `0x11..0x17`。

## 7. 最重要的四组位置变量

每个关节都同时保存四种位置：

| 变量 | 含义 |
|---|---|
| `arm_home_position[i]` | STM32 本次上电后第一次有效电机反馈位置，作为 ROS 相对零位 |
| `arm_pot_anchor_position[i]` | 电位器完成本次标定时，对应电机当时的真实位置 |
| `arm_requested_position[i]` | 控制源最新要求的绝对目标位置 |
| `arm_applied_position[i]` | 经过速度斜坡后，本轮真正发给电机的位置 |

举例：

```text
上电反馈位置 home = 1.20 rad
ROS 相对目标       = 0.10 rad
绝对 requested     = 1.20 + 0.10 = 1.30 rad
```

`requested` 和 `applied` 分开非常重要。即使目标瞬间从 1.2 变成 2.2 rad，`applied` 也只会按照
2 rad/s 的限制逐步接近，电机不会一步跳到新目标。

## 8. 上电零位怎样建立

CAN 中断第一次收到某电机合法反馈后，`arm_capture_home_positions()` 执行：

```c
arm_home_position[index] = feedback.position;
arm_requested_position[index] = feedback.position;
arm_applied_position[index] = feedback.position;
arm_home_valid[index] = 1U;
```

也就是说：

- 没有使用上一次运行保存在 RAM 中的目标。
- ROS 的 0 rad 对应本次 STM32 上电时电机的实际姿态。
- 电机晚一点上线时，可以独立建立自己的零位。

如果一个已经运行过的电机反馈丢失或从 Enabled 变成 Disabled，程序认为它可能掉电重启。旧零位会失效，
控制源被释放，电位器也必须重新标定，避免重新上电后突然追赶旧目标。

## 9. CAN 初始化、发送和反馈中断

### 9.1 CAN 过滤器

`bsp_can_init()` 先调用 `can_filter_init()`。CAN1 和 CAN2 只接受标准 ID `0x11..0x17`，其他不匹配帧和远程帧被拒绝。
这样无关报文不会进入机械臂反馈处理。

### 9.2 CAN 发送

`fdcanx_send_data()` 构造 Classic CAN 标准数据帧，并调用：

```c
HAL_FDCAN_AddMessageToTxFifoQ(...);
```

返回 0 表示成功，非 0 表示发送队列加入失败。失败次数分别记入：

```text
arm_can_tx_error_count[0]  CAN1
arm_can_tx_error_count[1]  CAN2
```

### 9.3 CAN 反馈中断

底层 `FDCAN1_IT0_IRQHandler()` 或 `FDCAN2_IT0_IRQHandler()` 调用 HAL，随后进入
`HAL_FDCAN_RxFifo0Callback()`。回调循环取空 FIFO，并检查：

1. 必须是 CAN1 或 CAN2。
2. 必须是标准数据帧。
3. 长度必须为 8 字节。
4. Master ID 必须在 `0x11..0x17`。
5. 反馈第 0 字节低 4 位的电机 ID 必须与 Master ID 对应。

通过后，CAN1 映射到索引 0..6，CAN2 映射到索引 7..13，然后更新电机结构体、时间戳和 ready 标志。

## 10. 为什么读取 CAN 反馈要用临界区

CAN 中断可能在任务读取 `Position` 后、读取 `Velocity` 前更新整个结构体。这样任务可能得到“旧位置加新速度”的混合数据。

`arm_get_feedback_snapshot()` 使用：

```c
taskENTER_CRITICAL();
// 快速复制 ready、state、position、velocity、torque、temperature
taskEXIT_CRITICAL();
```

临界区期间会暂时阻止会造成并发修改的中断或调度。这里复制的数据很少，所以临界区很短。

`volatile` 只是在告诉编译器“这个值可能被别处异步改变，不要擅自缓存”。它不能保证多个字段一起读取时一致，
因此 `volatile` 不能替代临界区。

反馈时间戳超过 100 ms 时，即使 ready 标志以前是 1，快照也会把它视为无效。

## 11. UART7 接收为何使用环形缓冲区

UART7 配置为：

```text
115200 baud, 8 data bits, 1 stop bit, no parity
PE7 = RX, PE8 = TX
```

`HAL_UART_Receive_IT(..., 1)` 每次等待一个字节。字节到达后：

```text
UART7_IRQHandler
-> HAL_UART_IRQHandler
-> HAL_UART_RxCpltCallback
-> esp32_uart_push_from_isr
```

回调只把字节写入 `esp32_uart_rx_ring[]`，立刻重新启动下一字节接收。复杂解析留给任务里的
`esp32_process_rx()`。

环形缓冲区用两个下标：

- `head`：中断下一次写入的位置。
- `tail`：任务下一次读取的位置。

若写入后的 `head` 将追上 `tail`，说明任务来不及处理，计数器 `arm_uart_overflow_count` 增加并丢弃该字节。

## 12. ESP32 电位器帧如何处理

UART7 一帧格式为：

```text
P + 14 个四位十进制 ADC 值 + * + 4 位十六进制 CRC16
```

例如每路都必须在 `0000..4095`，CRC 使用初值 `0xFFFF`、多项式 `0x1021`。

任务处理顺序：

1. 找到 `P` 帧头并收集固定长度帧。
2. 解析 14 个 ADC 值。
3. 验证 CRC。
4. 对每路做 5 点中值滤波，可去除连续 2 帧以内的孤立尖峰。
5. 尚未标定时，连续收集 25 组稳定数据作为电位器零位。
6. 标定后计算相对零位的环形差值。
7. 做死区处理，不使用 IIR 或历史增量累计。
8. 转换为电机目标位置。

### 12.1 为什么 0 和 4095 要作为相邻位置

圆形电位器跨过断点时可能从接近 0 跳到接近 4095。`arm_adc_circular_delta()` 把 4096 看成一个圆：

```text
普通差值 4090 - 10 = 4080
环形差值会减去 4096，得到 -16
```

因此它不会被错误理解为突然转了一整圈。该差值被限制在大约 `-2048..+2048`，所以当前单次相对映射范围约为正负半圈。

### 12.2 启动标定

每路先有 5 个样本用于中值滤波，然后需要 25 个样本。ESP32 以 50 Hz 发送时，稳定窗口约 0.5 s，前面另有约 0.1 s 的中值滤波填充时间。
任一路在窗口内的跨度超过 80 ADC，整组标定失败并重新开始。

标定完成时：

```text
当前电位器值 -> 电位器零位
当前真实电机位置 -> 电机锚点
arm_control_source -> 1
```

### 12.3 运行时异常样本

相邻样本的环形差值超过 64 ADC 时，该轴本次样本被拒绝并保持目标。64 ADC 约等于 0.098 rad。
这项检查针对单帧异常，最终电机输出仍另外受到 2 rad/s 斜坡限制。

## 13. USB CDC 如何接收 ROS 数据

USB CDC 在 Linux 中表现为 `/dev/ttyACM0`。PA11 是 USB D-，PA12 是 USB D+，它们不是普通 UART TX/RX。

USB 收到数据包时，`CDC_Receive_HS()` 把字节写入 USB 环形缓冲区并立即重新挂接下一次接收。
`CHASSIS_TASK` 中的 `ros2_usb_process_rx()` 再通过 `USB_CDC_Read()` 取出数据。

USB 环形缓冲区的读操作会短暂关闭中断，保证复制过程中 `head` 和 `tail` 不被 USB 回调同时修改。

### 13.1 ROS 二进制帧

帧格式是：

| 字段 | 长度 |
|---|---:|
| `0xAA 0x55` | 2 字节 |
| 协议版本 | 1 字节 |
| 消息类型 | 1 字节 |
| sequence | 2 字节，小端 |
| payload length | 2 字节，小端 |
| payload | 0..224 字节 |
| CRC16 | 2 字节，小端 |

消息类型：

| 类型 | 方向 | 作用 |
|---:|---|---|
| `0x01` | ROS -> STM32 | HELLO，请求状态 |
| `0x02` | ROS -> STM32 | ENABLE，请求 USB 控制权 |
| `0x03` | ROS -> STM32 | DISABLE，释放 USB 控制权 |
| `0x10` | ROS -> STM32 | 关节位置命令 |
| `0x11` | STM32 -> ROS | 14 轴状态 |

### 13.2 USB 帧解析器怎样重新同步

`ros2_usb_push_byte()` 先等待 `0xAA`，再等待 `0x55`，然后读取长度字段。版本错误、长度超过上限、
完整长度不一致或 CRC 错误时丢弃当前帧。这样即使数据流中途少了一个字节，后续仍能重新寻找帧头。

### 13.3 位置命令怎样变成电机目标

命令载荷包括：

```text
joint_count:u8
valid_mask:u16
position[joint_count]:float32
```

程序先把所有新目标放在临时数组中，确认每个被标记为有效的关节都满足以下条件后，才一次性提交：

- 数量和载荷长度正确。
- `valid_mask` 没有指向不存在的关节。
- 浮点数不是 NaN，也没有超过 MIT 位置范围。
- 对应电机已经建立上电零位并且反馈有效。
- 电机状态可用。

这样可以避免一帧中前几个关节已经更新，后面某个关节才发现错误的“半帧生效”情况。

绝对目标计算为：

```text
absolute_target = home_position + direction * ros_relative_target
```

## 14. UART7 与 USB 谁拥有控制权

`arm_control_source` 是控制权状态机：

```mermaid
stateDiagram-v2
    [*] --> NONE
    NONE --> UART7: 电位器完成稳定标定
    UART7 --> USB_ROS: ROS发送合法ENABLE
    NONE --> USB_ROS: ROS发送合法ENABLE
    USB_ROS --> NONE: DISABLE / USB断开 / 300ms超时
    UART7 --> NONE: STOP / 300ms超时
    UART7 --> NONE: 电机反馈丢失或重启
    USB_ROS --> NONE: 电机反馈丢失或重启
```

对应数值：

| 值 | 状态 |
|---:|---|
| 0 | `ARM_CONTROL_SOURCE_NONE` |
| 1 | `ARM_CONTROL_SOURCE_UART7_POT` |
| 2 | `ARM_CONTROL_SOURCE_USB_ROS` |

ROS 取得控制权后，UART7 数据仍可被接收和 CRC 计数，但不会改写目标。USB 释放后，UART7 必须重新静止标定，
不能继续使用接管前的旧电位器零位。

释放控制权时 `arm_hold_last_targets()` 把 `requested` 设置成当前 `applied`，因此电机保持最后安全位置，
而不是继续追赶尚未完成的远处目标。

## 15. 最终控制函数 `arm_apply_control()`

这个函数每 10 ms 遍历 14 个索引。对每个电机依次执行：

1. 读取一致的反馈快照。
2. 更新 ready、enabled、fault 三个位掩码。
3. 检测已经运行过的电机是否突然掉反馈或变 Disabled。
4. 没建立上电零位时，只尝试按 250 ms 间隔重新使能，不发送位置目标。
5. 反馈无效或状态错误时保持当前目标。
6. 电机 Disabled 时尝试重新使能。
7. 对 `requested` 做 2 rad/s 斜坡，得到 `applied`。
8. 根据索引选择 CAN1 或 CAN2，发送 MIT 命令。

每轮最大位置变化：

```text
2 rad/s * 0.010 s = 0.02 rad
```

## 16. 软件限位

`arm_apply_joint_limits()` 把所有电机最终绝对位置限制在 `[-12.5, +12.5] rad`，与当前
MIT 编码范围一致。先前左右臂 joint1 相对上电位置的 60 度后仰限制已取消。

`arm_joint_direction[]` 中 P3、P4、P12、P13 为 `-1.0f`，其余项（包括 P10）为 `+1.0f`。某轴映射方向相反时，只修改对应项。

## 17. 达妙 MIT 命令如何打包

当前电机参数必须是：

```text
DM-J4310P-2EC
P_MAX = 12.5 rad
V_MAX = 30 rad/s
T_MAX = 10 N·m
Kp = 20
Kd = 1
t_ff = 0
```

不要换成手册其他示例的 `12.5/45/18`，因为编码比例会发生变化。

MIT 命令把 5 个物理量压入 8 字节：

| 物理量 | 位数 | 编码范围 |
|---|---:|---|
| position | 16 | `-P_MAX..+P_MAX` |
| velocity | 12 | `-V_MAX..+V_MAX` |
| Kp | 12 | `0..500` |
| Kd | 12 | `0..5` |
| torque | 12 | `-T_MAX..+T_MAX` |

字节布局：

```text
byte0: position[15:8]
byte1: position[7:0]
byte2: velocity[11:4]
byte3: velocity[3:0] | Kp[11:8]
byte4: Kp[7:0]
byte5: Kd[11:4]
byte6: Kd[3:0] | torque[11:8]
byte7: torque[7:0]
```

`motor_float_to_uint()` 先把输入限制在范围内，再做线性整数映射。使能命令是 7 个 `0xFF` 加末尾 `0xFC`。

## 18. 电机反馈如何解码

8 字节反馈被 `motor_info_updata()` 解码为：

```text
byte0 高4位: State
byte0 低4位: 电机 ID
byte1..2: 16位位置
byte3 和 byte4 高4位: 12位速度
byte4 低4位和 byte5: 12位转矩
byte6: MOS 温度
byte7: 转子温度
```

位置、速度和转矩再通过 `uint_to_float()` 按 P/V/T 范围恢复为实际物理量。

## 19. USB 状态怎样返回 ROS

`ros2_usb_send_state()` 每 20 ms 读取 14 个反馈快照，构造：

```text
joint_count
ready_mask
fault_mask
status_flags
position[14]
velocity[14]
effort[14]
mos_temperature[14]
rotor_temperature[14]
```

返回 ROS 的位置是：

```text
direction * (actual_position - power_on_home_position)
```

因此 ROS 看见的 0 rad 就是本次上电初始位置。

状态缓冲区使用 `static`，因为 14 个反馈快照加 202 字节载荷如果全部放在任务栈上，会明显增加栈压力。
`CDC_Transmit_HS()` 若发现上一包还没发完会返回 Busy，此时计数器 `arm_usb_tx_busy_count` 增加，控制任务不会阻塞等待。

## 20. 超时和安全保护汇总

| 保护 | 当前值 | 结果 |
|---|---:|---|
| 控制循环周期 | 10 ms | 100 Hz 更新 |
| USB 状态周期 | 20 ms | 50 Hz 返回 ROS |
| CAN 反馈超时 | 100 ms | 对应反馈判无效并保持 |
| UART7 命令超时 | 300 ms | 释放 UART7 控制并重新标定 |
| USB ROS 命令超时 | 300 ms | 释放 USB 控制并保持最后目标 |
| 电机使能重试 | 250 ms | 避免连续高速发送使能帧 |
| 输出速度限制 | 2 rad/s | 目标缓慢接近 |
| 电位器单帧跳变 | 64 ADC | 拒绝本次异常样本 |
| 电位器启动稳定范围 | 80 ADC | 不稳定时整组重新标定 |
| CRC16 | 两条输入都有 | 拒绝通信损坏帧 |

保护的基本原则是：数据不可信时保持当前位置，不继续累加旧命令，也不绕过反馈直接控制实物。

## 21. 位掩码是什么

14 个布尔状态可以放进一个 16 位整数。第 `i` 位对应第 `i` 个电机：

```c
uint16_t bit = (uint16_t)(1U << index);
mask |= bit;       // 把该位置 1
mask &= ~bit;      // 把该位清 0
mask & bit         // 检查该位
```

例如：

```text
0x0001  只有索引0正常
0x007F  CAN1左臂7轴正常
0x3F80  CAN2右臂7轴正常
0x3FFF  全部14轴正常
```

## 22. Keil Watch 中最值得观察的变量

| 变量 | 正常现象 |
|---|---|
| `arm_control_source` | 0 无输入，1 UART7，2 USB ROS |
| `arm_feedback_ready_mask` | 已收到新反馈的轴置位，全14轴为 `0x3FFF` |
| `arm_enabled_mask` | 已 Enabled 的轴置位 |
| `arm_fault_mask` | 正常应为 0 |
| `arm_pot_calibrated` | 电位器稳定标定后为 1 |
| `arm_pot_valid_mask` | 全14路可用为 `0x3FFF` |
| `arm_pot_runtime_fault_mask` | 显示发生单帧异常的电位器通道 |
| `arm_uart_valid_frame_count` | UART7 正常时持续增加 |
| `arm_uart_crc_error_count` | 正常时不增加或极少增加 |
| `arm_uart_overflow_count` | 正常应保持 0 |
| `arm_usb_valid_frame_count` | ROS 连接后持续增加 |
| `arm_usb_crc_error_count` | 正常应保持 0 |
| `arm_usb_tx_busy_count` | 偶尔增加可接受，快速连续增加说明 USB 发送拥堵 |
| `arm_can_tx_error_count` | 正常应保持不变 |
| `arm_motor_rehome_count[i]` | 对应电机掉电或丢反馈后增加 |

## 23. 初学者推荐的调试顺序

1. 不接电机动力，只运行 STM32，确认程序没有进入 `Error_Handler()`。
2. 连接 USB，确认 Linux 出现 `/dev/ttyACM0`。
3. 不发送运动目标，只确认 `arm_usb_valid_frame_count` 增加。
4. 连接 CAN，但先只给一个电机动力，确认对应 ready 位出现。
5. 确认该电机的 `Position`、`Velocity`、`State` 会随实物变化。
6. 只给 joint1 一个不超过 0.05 rad 的目标，确认方向。
7. 停止 ROS，确认 300 ms 后 `arm_control_source` 回到 0 并保持位置。
8. 测试 UART7 时，14 个电位器先保持静止，等待 `arm_pot_calibrated=1`。
9. 最后再逐个增加电机，不要一次给 14 个关节全部上动力。

## 24. 当前 RTOS 结构的边界

当前结构适合一个核心控制任务加多个外设中断，但要知道它还没有：

- 用户消息队列。
- 用户互斥锁或信号量。
- 独立日志任务。
- 独立故障管理任务。
- 已配置的 FreeRTOS 栈溢出 Hook 检查。

如果以后加入 IMU、力传感器、SD 卡日志或网络通信，不应把所有耗时操作都塞进 `CHASSIS_TASK`。
更合理的扩展方式是新增低优先级任务，通过队列向控制任务传递已经整理好的数据，同时保证 10 ms 控制周期不被破坏。

## 25. 建议怎样继续读源码

按下面顺序逐步单步或设置断点：

1. `main()`，观察外设初始化和 `osKernelStart()`。
2. `MX_FREERTOS_Init()`，理解任务从哪里被创建。
3. `CHASSIS_TASK()`，先只看永久循环的七个步骤。
4. `arm_capture_home_positions()`，理解上电零位。
5. `arm_apply_control()`，理解每个电机何时发送、何时保持。
6. `HAL_FDCAN_RxFifo0Callback()`，理解反馈怎样进入数组。
7. `HAL_UART_RxCpltCallback()` 和环形缓冲区。
8. `esp32_parse_pot_frame()`，理解电位器标定和相对映射。
9. `ros2_usb_handle_command()`，理解 ROS 相对目标。
10. `motor_mit_control_on_bus()`，最后看 8 字节 MIT 编码。

第一次阅读时先追踪索引 0，也就是 CAN1、Control ID 0x01、Master ID 0x11。把一个关节的数据路径完全看懂后，
其余 13 个关节只是数组索引和 CAN 总线不同。
