# ROS 2 双 ESP32 机械臂控制工作区

该工作区专门用于以下数据链路，与原来的 ROS 直连 STM32 工作区分开：

```text
ROS 2 / MoveIt 2
  -> 发送端 ESP32 USB 串口
  -> Bluetooth Classic SPP
  -> 接收端 ESP32
  -> STM32 UART7
  -> CAN1/CAN2
  -> 达妙电机
```

发送端 MAC：`68:09:47:52:D9:5A`

接收端 MAC：`68:09:47:52:D2:D6`

## 1. 与旧工作区隔离

本工作区的软件包全部使用 `armrobot_esp32_*` 名称。不要从旧工作区复制 `build`、
`install` 或 `log`。Linux 中建议放在：

```text
/home/jojo/ros2_esp32_armrobot
```

当前安全调试配置只将 `shoulder_pitch` 映射为真实电机：协议索引0、CAN1、CAN ID
`0x01`、Master ID `0x11`、DM-J4310P-2EC、MIT模式。其余13个关节仍为虚拟预留。

## 2. 编译

```bash
source /opt/ros/jazzy/setup.bash
cd /home/jojo/ros2_esp32_armrobot

rosdep install --from-paths src --ignore-src -r -y --rosdistro jazzy
colcon build --symlink-install --parallel-workers 2
source install/setup.bash
```

确认新包来自独立工作区：

```bash
ros2 pkg prefix armrobot_esp32_moveit_config
ros2 pkg prefix armrobot_esp32_dm_hardware
```

返回路径必须以 `/home/jojo/ros2_esp32_armrobot/install/` 开头。

## 3. 确认发送端串口

发送端 ESP32 使用板载 USB 接入 Ubuntu 虚拟机：

```bash
ls -l /dev/ttyUSB* /dev/ttyACM* 2>/dev/null
ls -l /dev/serial/by-id/ 2>/dev/null
```

优先使用 `/dev/serial/by-id/...`；以下示例假设设备为 `/dev/ttyUSB0`：

```bash
PORT=/dev/ttyUSB0
sudo fuser -v "$PORT"
```

`fuser` 没有输出才可以继续。不得同时打开发送端 Arduino 串口监视器。

## 4. 只读链路测试

断开电机动力电源，先确认双向通信：

```bash
sudo apt install -y python3-serial
python3 /home/jojo/ros2_esp32_armrobot/tools/check_ros_binary_link.py \
  --port "$PORT" --timeout 20
```

收到 `STATE` 表示 Linux、双ESP32、STM32 UART7及返回路径均已打通。该脚本只发送
HELLO，不发送ENABLE和位置命令。

## 5. MoveIt 2 控制joint1

支撑机械臂并确认急停可用。第一次只连接一个电机，执行：

```bash
source /opt/ros/jazzy/setup.bash
source /home/jojo/ros2_esp32_armrobot/install/setup.bash

ros2 launch armrobot_esp32_moveit_config moveit_esp32_joint1.launch.py \
  serial_port:="$PORT" \
  joint_sliders:=true
```

另开终端检查：

```bash
source /opt/ros/jazzy/setup.bash
source /home/jojo/ros2_esp32_armrobot/install/setup.bash
ros2 control list_controllers
ros2 topic echo --once /joint_states
```

先命令 `0.05 rad`，确认方向、反馈和急停后再逐步增大。启动该工作区时不要同时运行
旧工作区的 `moveit_real_joint1.launch.py`、`gazebo_to_real` 或串口测试脚本，否则会争用
同一个USB串口。
