# ROS 2 原生 USB 与 UART7 电位器双输入说明

## 1. 工程边界

本目录是从 `two_robot/robot_stm32` 复制出的独立 STM32 工程。原工程没有加入
ROS USB 代码，也不应使用本目录的固件覆盖后再误认为它仍是原电位器专用版本。

本工程同时保留两条物理链路：

```text
ROS 2 -> Linux /dev/ttyACM0 -> STM32 PA11/PA12 原生 USB CDC
ESP32 电位器接收端 GPIO17 -> STM32 PE7 UART7_RX, 115200 8N1
STM32 -> CAN1 左臂 / CAN2 右臂 -> 达妙 MIT 电机
```

USB CDC 和 UART7 只共享最终的 14 轴安全控制函数，不共享字节协议：

- USB CDC 使用 `AA 55` 开头的 ROS 2 二进制协议。
- UART7 使用 `P + 14 路原始 ADC + CRC16` 文本帧。
- UART7 的 ESP32 发送端、接收端程序不需要修改。
- 14 轴 USB 状态缓冲区放在静态内存中，`CHASSIS_TASK` 的栈深度参数由 512 增加到 1024。
  这个 CMSIS-RTOS v1 适配层最终把它作为 FreeRTOS 栈单元数传入；H7 的栈单元为 4 字节，
  因此实际约为 4 KB，而不是 1024 字节。

## 2. 控制权仲裁

`arm_control_source` 的值为：

| 值 | 控制源 |
|---:|---|
| 0 | 无外部控制源，保持最后安全目标 |
| 1 | UART7 电位器遥操作 |
| 2 | USB CDC ROS 2 |

仲裁规则如下：

1. 上电后没有控制源，电机先用第一次有效反馈建立本次上电零位。
2. UART7 完成 14 路静止标定后取得控制权。
3. ROS 发送合法 `ENABLE` 后，USB 立即取得控制权并清除 UART7 的旧标定。
4. USB 控制期间，UART7 帧仍做 CRC 校验和计数，但不能改写目标位置。
5. ROS 发送 `DISABLE`、USB 断开或 300 ms 没有合法控制命令时，STM32 保持最后目标并释放 USB。
6. UART7 恢复控制前必须重新完成静止标定，不能沿用 USB 接管前的旧电位器偏移。
7. 任一电机反馈丢失、掉电重启或报告故障时，当前控制源被释放，旧目标不再复用。

两路命令因此不会同时写入 `arm_requested_position[]`。

## 3. 接线

### 原生 USB CDC

```text
USB D- -> STM32 PA11 / USB_DM
USB D+ -> STM32 PA12 / USB_DP
USB GND -> STM32 GND
```

PA11/PA12 是 USB 差分数据线，不能接 USB 转 TTL 的 TX/RX。应使用开发板已经布线的
USB Device 接口；裸芯片板还需要正确的 USB 接口、电源检测和保护电路。烧录后在 VMware
中把 STM32 USB Device 连接给 Ubuntu，Linux 应出现 `/dev/ttyACM0`。

### UART7 电位器链路

```text
ESP32 接收端 GPIO17 / UART2_TX -> STM32 PE7 / UART7_RX
ESP32 GND                       -> STM32 GND
```

CAN 映射保持不变：索引 0..6 为 CAN1 左臂，索引 7..13 为 CAN2 右臂；每条总线的
Control ID 都是 `0x01..0x07`，Master ID 都是 `0x11..0x17`。

## 4. STM32 编译与烧录

用 Keil 打开并编译：

```text
G:\iwen-codex\codex-list\two_robot\robot_stm32_ros_usb_uart7\MDK-ARM\H7_CHASSIS.uvprojx
```

烧录前先支撑机械臂并断开电机动力。烧录完成后先只连接 USB，不启动 ROS 运动命令，确认：

```text
arm_feedback_ready_mask
arm_enabled_mask
arm_fault_mask
arm_control_source
arm_usb_valid_frame_count
arm_usb_crc_error_count
arm_usb_tx_busy_count
```

## 5. ROS 2 构建

新增的 ROS 启动文件为：

```text
armrobot_moveit_config/launch/moveit_real_joint1_usb_cdc.launch.py
```

把更新后的 `ros2_armrobot/src` 同步到 Ubuntu 工作区后执行：

```bash
cd /home/jojo/ros2_armrobot
source /opt/ros/jazzy/setup.bash
colcon build --symlink-install --packages-select armrobot_moveit_config
source /home/jojo/ros2_armrobot/install/setup.bash
```

## 6. 启动 USB ROS 控制

先确认设备和占用情况：

```bash
ls -l /dev/ttyACM* /dev/serial/by-id/ 2>/dev/null
sudo fuser -v /dev/ttyACM0
```

再启动：

```bash
ros2 launch armrobot_moveit_config moveit_real_joint1_usb_cdc.launch.py \
  serial_port:=/dev/ttyACM0
```

原来的 `moveit_real_joint1.launch.py` 和 `/dev/ttyUSB0` 默认值未被修改。它只能与此前使用
UART7 二进制 ROS 协议的 STM32 固件配套；本双输入固件的 UART7 是 ESP32 原始 ADC 协议，
不能把 ROS 二进制帧再发到 UART7。

## 7. 首次验证顺序

1. 电机动力断开，先验证 Ubuntu 能识别 `/dev/ttyACM0`。
2. 启动 ROS 后确认 `arm_usb_valid_frame_count` 增长且 CRC 错误不连续增加。
3. 确认 `arm_control_source` 从 0 或 1 变为 2。
4. 只给 joint1 接动力，发送不超过 `0.05 rad` 的小目标。
5. 验证方向、反馈、停止和 300 ms 超时保持，再逐步扩大范围。
6. ROS 停止后确认 USB 控制权释放；电位器保持静止完成重新标定后，UART7 才恢复为 1。

最终命令仍经过电机反馈检查、MIT 位置范围和 2 rad/s 输出斜坡，
不应为了调试绕过这些保护。
