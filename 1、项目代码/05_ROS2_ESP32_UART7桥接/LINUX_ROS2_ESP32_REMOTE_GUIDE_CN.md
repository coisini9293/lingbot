# Linux ROS 2 经双 ESP32 控制 STM32 机械臂

当前板卡：

```text
发送端 ESP32：68:09:47:52:D9:5A
接收端 ESP32：68:09:47:52:D2:D6
```

## 1. 数据链路

```text
ROS 2 / MoveIt 2（Ubuntu 24.04 Jazzy）
  -> USB 数据线
  -> 发送端 ESP32 UART0，115200 8N1，原始二进制
  -> Bluetooth Classic SPP
  -> 接收端 ESP32
  -> UART2 TX=GPIO17 / RX=GPIO16，115200 8N1
  -> STM32 UART7 RX=PE7 / TX=PE8
  -> CAN1 左臂 / CAN2 右臂
```

Linux 不需要搜索、配对或直接连接 ESP32 蓝牙，也不需要 Linux 蓝牙适配器。Linux 只把
发送端 ESP32 当作一个 USB 串口；两块 ESP32 之间的蓝牙连接由发送端固件自动完成。

## 2. 烧录顺序

Arduino IDE 选择 `ESP32 Dev Module`，ESP32 Core 使用 `3.2.0`：

1. 将 `esp32_ros_binary_receiver/esp32_ros_binary_receiver.ino` 烧录到
   `68:09:47:52:D2:D6`。
2. 将 `esp32_ros_binary_sender/esp32_ros_binary_sender.ino` 烧录到
   `68:09:47:52:D9:5A`。
3. 将 `stm32_ros_bt_uart7/MDK-ARM/H7_CHASSIS.uvprojx` 编译并烧录到 STM32。
4. 先给 STM32 和接收端 ESP32 上电，再给发送端 ESP32 上电。

发送端 UART0 是纯二进制 ROS 端口。烧录完成后不要打开它的 Arduino 串口监视器，也不要
在发送端程序中添加 `Serial.print()`。发送端 LED 快闪表示正在连接，常亮表示蓝牙已连接。

接收端 UART0 只用于诊断，可以打开 115200 串口监视器。正常应看到：

```text
Receiver local MAC: 68:09:47:52:D2:D6
Expected sender MAC: 68:09:47:52:D9:5A
[BT] Sender connected
BT=ON, PC_TO_STM32=..., STM32_TO_PC=...
```

## 3. 接收端到 STM32 接线

```text
接收端 ESP32 GPIO17 TX  -> STM32 PE7 UART7_RX
接收端 ESP32 GPIO16 RX  <- STM32 PE8 UART7_TX
接收端 ESP32 GND         -- STM32 GND
```

TX/RX 必须交叉且必须共地。两侧都是 3.3 V TTL，禁止接 RS-232 电平，禁止将 5 V 输入
GPIO16、GPIO17、PE7 或 PE8。发送端 ESP32 不连接 STM32，只通过 USB 数据线连接虚拟机。

## 4. VMware 把发送端 USB 交给 Ubuntu

1. 启动 Ubuntu 虚拟机。
2. 将发送端 ESP32 的 USB 数据线插入 Windows 主机。
3. VMware 菜单选择“虚拟机 -> 可移动设备 -> 对应的 USB 串口设备 -> 连接（断开与主机连接）”。
4. Ubuntu 执行：

```bash
sudo dmesg -w
```

重新插拔发送端 USB，应该看到 `ch341`、`cp210x`、`cdc_acm` 等驱动信息以及
`ttyUSB0` 或 `ttyACM0`。按 `Ctrl+C` 退出，再执行：

```bash
lsusb
ls -l /dev/ttyUSB* /dev/ttyACM* 2>/dev/null
ls -l /dev/serial/by-id/ 2>/dev/null
groups
```

优先使用 `/dev/serial/by-id/...` 的稳定路径。若没有 `by-id`，再使用实际出现的
`/dev/ttyUSB0` 或 `/dev/ttyACM0`。下面示例假设端口为 `/dev/ttyUSB0`：

```bash
PORT=/dev/ttyUSB0
echo "$PORT"
ls -l "$PORT"
sudo fuser -v "$PORT"
```

`fuser` 没有输出表示端口未被占用。Arduino 串口监视器、minicom、测试脚本和 ROS 节点
不能同时占用这个端口。

如果 `groups` 没有 `dialout`：

```bash
sudo usermod -aG dialout "$USER"
```

执行后注销 Ubuntu 用户并重新登录，再用 `groups` 确认。注销不会删除工作区或配置。

## 5. 先做只读双向通信测试

先支撑机械臂并断开电机动力电源。安装 Python 串口库：

```bash
sudo apt update
sudo apt install -y python3-serial
```

把本目录的 `tools/check_ros_binary_link.py` 放到 Linux，例如：

```text
/home/jojo/robot_esp32tostm32_tools/check_ros_binary_link.py
```

运行：

```bash
PORT=/dev/ttyUSB0
python3 /home/jojo/robot_esp32tostm32_tools/check_ros_binary_link.py \
  --port "$PORT" --timeout 20
```

脚本只发送 HELLO，不发送 ENABLE 和位置命令。成功示例：

```text
STATE count=14, ready_mask=0x0001, fault_mask=0x0000, status=0x04
```

`ready_mask` 取决于当前实际连接并有 CAN 反馈的电机。只连接 CAN1 joint1 时正常值通常是
`0x0001`；十四个电机都正常反馈时应为 `0x3FFF`。只要收到合法 STATE，就证明以下双向
链路全部打通：Linux串口、发送端蓝牙、接收端 UART2、STM32 UART7 和返回路径。

## 6. 启动现有 ROS 2 工作区

每次打开新终端先执行：

```bash
source /opt/ros/jazzy/setup.bash
source /home/jojo/ros2_armrobot/install/setup.bash
ros2 pkg prefix armrobot_moveit_config
ros2 pkg prefix armrobot_dm_hardware
```

两个包都应返回 `/home/jojo/ros2_armrobot/install/...`。如果源码修改后尚未编译：

```bash
source /opt/ros/jazzy/setup.bash
cd /home/jojo/ros2_armrobot
colcon build --symlink-install --parallel-workers 2
source install/setup.bash
```

## 7. MoveIt 2 控制实物 joint1

运动前确认：机械臂有支撑、急停有效、只连接准备测试的 joint1、CAN ID 为 `0x01`、
Master ID 为 `0x11`、电机为 MIT 模式。

确认端口无人占用：

```bash
PORT=/dev/ttyUSB0
sudo fuser -v "$PORT"
```

启动真实硬件 MoveIt：

```bash
source /opt/ros/jazzy/setup.bash
source /home/jojo/ros2_armrobot/install/setup.bash

ros2 launch armrobot_moveit_config moveit_real_joint1.launch.py \
  serial_port:="$PORT" \
  joint_sliders:=true
```

该启动文件已经加载 `armrobot_dm_hardware`，它直接打开发送端 ESP32 的 USB 串口。此时不要
再单独运行 `gazebo_to_real`，否则两个进程会争用同一个串口。

另开终端检查：

```bash
source /opt/ros/jazzy/setup.bash
source /home/jojo/ros2_armrobot/install/setup.bash
ros2 control list_controllers
ros2 topic echo --once /joint_states
```

控制器应为 `active`。先使用关节滑块让 joint1 只变化约 `0.05 rad`，确认方向正确，再逐步
扩大到 `0.10 rad`。使用 MoveIt 时，在 RViz 设置目标后执行 `Plan`，确认轨迹安全后再点
`Execute`；仅拖动目标模型不会自动驱动真实电机。

## 8. 关闭顺序

1. 在 ROS 启动终端按 `Ctrl+C`，等待控制器退出。
2. 确认机械臂保持稳定。
3. 关闭电机动力电源。
4. 最后关闭接收端、发送端和 STM32 控制电源。

STM32 保留 300 ms 命令超时和反馈故障保护；蓝牙断开时接收端还会主动向 STM32 发送
DISABLE。但这些软件保护不能代替急停和机械支撑。

## 9. 故障定位

| 现象 | 优先检查 |
|---|---|
| Ubuntu 没有 ttyUSB/ttyACM | VMware USB 是否已从 Windows 切换到虚拟机、USB 数据线是否支持数据 |
| Permission denied | `dialout` 用户组，注销后重新登录 |
| Device or resource busy | `sudo fuser -v "$PORT"`，关闭 Arduino 串口监视器和旧 ROS 节点 |
| 发送端 LED 一直快闪 | 接收端供电、接收端 MAC、是否烧录正确接收端草图 |
| 接收端 `BT=OFF` | 两块 ESP32 的 MAC、烧录对象或距离/供电问题 |
| `PC_TO_STM32` 不增长 | Linux 端口选错、ROS/测试脚本未发送、发送端蓝牙未连接 |
| `PC_TO_STM32` 增长但 `STM32_TO_PC=0` | GPIO17/16 与 PE7/8 接线、共地、STM32 UART7 固件 |
| 收到 STATE 但 ready_mask 为 0 | CAN 接线、终端电阻、Master ID、MIT 模式、电机动力电源 |
| Plan 成功但 Execute 失败 | 控制器状态、串口反馈新鲜度、joint 名称/控制器映射和执行容差 |

