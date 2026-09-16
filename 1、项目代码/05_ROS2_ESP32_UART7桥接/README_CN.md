# ROS 2 经双 ESP32 蓝牙控制 STM32 双臂

日期：2026-07-25

本目录是一套独立工程，没有修改原来的电位器遥操作工程。数据链路为：

```text
ROS 2 / MoveIt 2 / Gazebo
        |
        | USB-UART0, 115200 8N1, 原始二进制
        v
ESP32 发送端  68:09:47:52:D9:5A
        |
        | Bluetooth Classic SPP，双向原始字节流
        v
ESP32 接收端  68:09:47:52:D2:D6
        |
        | UART2 GPIO17/16, 115200 8N1
        v
STM32 UART7 PE7/PE8
        |
        +--> CAN1 左臂 ID 1..7 / Master ID 0x11..0x17
        +--> CAN2 右臂 ID 1..7 / Master ID 0x11..0x17
```

链路是双向的。ROS 发送 HELLO、ENABLE、DISABLE 和位置命令，STM32 返回 READY、故障、
位置、速度、力矩与温度。ESP32 不修改位置数据，不重新计算 CRC。

## 1. 文件

- `esp32_ros_binary_sender/esp32_ros_binary_sender.ino`：接 Linux 的发送端。
- `esp32_ros_binary_receiver/esp32_ros_binary_receiver.ino`：接 STM32 UART7 的接收端。
- `stm32_ros_bt_uart7/`：独立 STM32 工程，UART7 直接解析 ROS 二进制帧。
- `tools/check_ros_binary_link.py`：只发送 HELLO 的只读链路测试，不使能电机。
- `ROS2_STM32_BINARY_PROTOCOL.md`：帧格式说明。
- `LINUX_ROS2_ESP32_REMOTE_GUIDE_CN.md`：VMware、Linux 串口、只读测试和 MoveIt 2 实物启动步骤。

## 2. ESP32 烧录

Arduino IDE 选择 `ESP32 Dev Module`，ESP32 Core 使用已验证的 `3.2.0`。

1. 将发送端草图烧录到 MAC 为 `68:09:47:52:D9:5A` 的 ESP32。
2. 将接收端草图烧录到 MAC 为 `68:09:47:52:D2:D6` 的 ESP32。
3. 先启动接收端，再启动发送端。

发送端 LED：快速闪烁表示正在连接，常亮表示蓝牙已连接。发送端 UART0 是纯二进制
协议口，运行 ROS 时不得打开串口监视器，也不得在程序中增加 `Serial.print()`。

接收端 UART0 只打印诊断，可以打开 115200 串口监视器。正常时会看到：

```text
[BT] Sender connected
BT=ON, PC_TO_STM32=..., STM32_TO_PC=...
```

## 3. 接收端 ESP32 与 STM32 接线

```text
ESP32 接收端 GPIO17 TX  ----> STM32 PE7  UART7_RX
ESP32 接收端 GPIO16 RX  <---- STM32 PE8  UART7_TX
ESP32 接收端 GND         ----- STM32 GND
```

TX 和 RX 必须交叉，必须共地。两边均为 3.3 V TTL，不要接 RS-232 电平，也不要把
5 V 接入 PE7、PE8、GPIO16 或 GPIO17。

发送端 ESP32 不需要连接 STM32，只用 USB 数据线连接 Linux 虚拟机。

## 4. STM32 烧录

Keil 工程：

```text
stm32_ros_bt_uart7/MDK-ARM/H7_CHASSIS.uvprojx
```

已生成 HEX：

```text
stm32_ros_bt_uart7/MDK-ARM/H7_CHASSIS/H7_CHASSIS.hex
```

该固件的 UART7 是 ROS 二进制通道，不再接收电位器的 `P...*CRC` 文本帧。原来的
`robot_stm32` 和 `robot_stm32_ros_usb_uart7` 没有被修改。

## 5. 上电前检查

1. 支撑机械臂，先断开电机动力电源。
2. 烧录 STM32、发送端 ESP32、接收端 ESP32。
3. 检查 GPIO17 到 PE7、GPIO16 到 PE8、GND 共地。
4. 确认 CAN1 接左臂、CAN2 接右臂，终端电阻和急停有效。
5. 先验证只读状态链路，再给单个电机上动力。

固件仍保留：第一次有效反馈作为上电零位、CRC16、300 ms 命令超时、CAN 反馈检查、
电机故障检查、MIT `[-12.5,+12.5] rad` 编码范围、2 rad/s 斜坡以及掉线 DISABLE。

## 6. Linux 识别发送端

把发送端 ESP32 的 USB 设备连接给 VMware 中的 Ubuntu：

```bash
ls -l /dev/ttyUSB* /dev/serial/by-id/* 2>/dev/null
groups
sudo fuser -v /dev/ttyUSB0
```

用户应在 `dialout` 组中，同一时间不能让 Arduino 串口监视器、`minicom` 和 ROS 节点
同时占用发送端串口。端口编号不是固定的，以实际 `by-id` 或 `ttyUSB*` 为准。

打开发送端串口会使部分 ESP32 开发板自动复位，蓝牙重新连接通常需要数秒。ROS 节点
会重复发送 HELLO，因此等待连接即可。

## 7. 先做只读通信测试

将 `tools/check_ros_binary_link.py` 放到 Linux 后执行：

```bash
python3 -m pip install pyserial
python3 check_ros_binary_link.py --port /dev/ttyUSB0 --timeout 15
```

成功示例：

```text
STATE count=14, ready_mask=0x0001, fault_mask=0x0000, status=0x04
```

这个脚本只发送 HELLO，不发送 ENABLE 或位置命令，电机不会因该测试进入位置刚度控制。

## 8. 使用现有 ROS 2 节点

当前实际工作区路径为 `/home/jojo/ros2_armrobot`：

```bash
source /opt/ros/jazzy/setup.bash
source /home/jojo/ros2_armrobot/install/setup.bash
sudo fuser -v /dev/ttyUSB0
```

先用现有 joint1 镜像节点测试：

```bash
ros2 run armrobot_dm_tools gazebo_to_real --ros-args \
  -p port:=/dev/ttyUSB0 \
  -p publish_rate_hz:=50.0 \
  -p source_topic:=/joint_states
```

也可以使用现有 MoveIt 入口：

```bash
ros2 launch armrobot_moveit_config moveit_real_joint1.launch.py \
  serial_port:=/dev/ttyUSB0
```

现有 `gazebo_to_real` 默认只映射 `shoulder_pitch`，且 ROS 侧默认位置限制仍是
`0.5235988 rad`。STM32 中取消 60 度特殊后仰限制不等于 ROS 节点的 30 度限制也自动
取消；扩大真实运动范围前，应先完成方向、机械限位和急停测试。

## 9. 14 轴带宽

14 轴 COMMAND 帧约 69 字节，完整 STATE 帧约 212 字节。STM32 状态周期设置为 100 ms，
ROS 命令建议使用 50 Hz，可为 115200 串口和蓝牙重传保留余量。扩展 ROS 的
`joint_names` 到 14 个时，顺序必须严格对应 CAN1 左臂 0..6、CAN2 右臂 7..13。

## 10. 故障判断

- `BT=OFF`：MAC、接收端供电或蓝牙连接问题。
- `PC_TO_STM32` 不增长：ROS 端口选错、发送端未连接或端口被占用。
- `PC_TO_STM32` 增长但 `STM32_TO_PC` 为 0：检查 GPIO17/16 与 PE7/8 是否交叉及共地。
- 有返回但 ROS 一直等待 READY：检查 CAN 反馈、Master ID、MIT 模式和电机动力。
- ROS 状态间歇超时：把命令频率降到 30 至 50 Hz，并缩短/固定 UART 和电源线。
