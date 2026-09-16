# ROS 2 直接连接 STM32 的 Sim-to-Real 工程

## 1. 工程用途

本目录是一个独立 overlay 工作区，不修改原来的 `/home/jojo/ros2_armrobot`。它继续使用原工程中的机械臂 URDF、SRDF、MoveIt 配置、达妙硬件插件和 STM32 UART7 二进制协议，但提供新的执行配置与诊断工具。

当前链路为：

```text
RViz / Cartesian node
        |
        v
MoveIt 2 (IK、碰撞检查、规划、时间参数化)
        |
        v  FollowJointTrajectory action
ros2_control JointTrajectoryController
        |
        v  position command / measured state
armrobot_dm_hardware
        |
        v  115200 8N1 binary protocol
USB-TTL <-> STM32 UART7 (PE7 RX, PE8 TX)
        |
        v
STM32 safety task -> CAN1 -> DM-J4310P-2EC joint1
```

Gazebo 或 `mock_components` 用于在不上电时验证模型、规划和控制器接口。连接实物时并不需要 Gazebo；MoveIt 生成轨迹，`ros2_control` 执行轨迹，硬件插件负责串口通信。

## 2. 本次针对 Execute 问题的处理

1. 新轨迹从真实反馈位置开始，`interpolate_from_desired_state` 改为 `false`。这样电机滞后、上一次动作被取消或负载造成偏差时，不会继续从旧的期望位置累计。
2. 只启动右臂 `arm_controller`，避免左臂控制器或滑块工具成为第二个命令源。
3. 保留闭环反馈检查，适度增加轨迹完成时间；没有关闭路径容差、目标容差、STM32 软限位或故障保护。
4. `cartesian_once` 只计算并执行一条轨迹一次，默认 `execute=false`，不会自动循环。
5. `execution_monitor.py` 同时显示 joint1 的期望位置、反馈位置、误差、反馈新鲜度和 action 状态。
6. `joint1_action_probe.py` 绕过 MoveIt，直接测试 `FollowJointTrajectory`，用于判断故障位于 MoveIt 还是控制器/串口/电机层。

当前实物 URDF 只有 `shoulder_pitch` 接入 STM32 协议槽 0，其余 13 个关节仍由 `GenericSystem` 模拟。因此目前的笛卡尔实物测试属于“joint1 真实、其余关节虚拟”的联调模式。只有 STM32 开放其余协议槽并返回真实反馈后，才能称为完整 7 轴或 14 轴笛卡尔 Sim-to-Real。

## 3. 放入 Linux

将 Windows 目录：

```text
G:\iwen-codex\codex-list\ros_simtoreal
```

同步为：

```text
/home/jojo/ros_simtoreal
```

原工作区必须仍位于：

```text
/home/jojo/ros2_armrobot
```

## 4. 安装依赖并编译

打开新终端执行：

```bash
source /opt/ros/jazzy/setup.bash
source /home/jojo/ros2_armrobot/install/setup.bash
cd /home/jojo/ros_simtoreal

rosdep install --from-paths src --ignore-src -r -y --rosdistro jazzy
colcon build --symlink-install --parallel-workers 2
source /home/jojo/ros_simtoreal/install/setup.bash

ros2 pkg prefix armrobot_simtoreal
```

最后一条应输出：

```text
/home/jojo/ros_simtoreal/install/armrobot_simtoreal
```

每次打开新终端，依次加载：

```bash
source /opt/ros/jazzy/setup.bash
source /home/jojo/ros2_armrobot/install/setup.bash
source /home/jojo/ros_simtoreal/install/setup.bash
```

## 5. 第一阶段：纯仿真验证

不要连接串口，也不要给电机上动力电。终端 1：

```bash
ros2 launch armrobot_simtoreal sim.launch.py
```

RViz 中设置：

```text
Planning Group: arm
Start State: <current>
Loop Animation: 关闭
```

选择一个小目标，依次只点一次 `Plan` 和一次 `Execute`。另开终端检查：

```bash
ros2 control list_controllers
ros2 action info /arm_controller/follow_joint_trajectory
ros2 topic hz /joint_states
```

预期 `joint_state_broadcaster` 和 `arm_controller` 均为 `active`。

## 6. 第二阶段：一次笛卡尔运动

先让右臂处于一个非奇异姿态。全零姿态可能位于关节边界或奇异位置，KDL 不一定能生成笛卡尔路径。

先只计算 1 cm 路径，不执行：

```bash
ros2 launch armrobot_simtoreal cartesian_once.launch.py \
  dx:=0.0 dy:=0.0 dz:=0.01 \
  execute:=false
```

必须看到 `fraction` 接近 `100%`。确认路径安全后才执行一次：

```bash
ros2 launch armrobot_simtoreal cartesian_once.launch.py \
  dx:=0.0 dy:=0.0 dz:=0.01 \
  velocity_scaling:=0.10 \
  acceleration_scaling:=0.10 \
  execute:=true
```

节点执行完成后会退出，不会重复发送。如果 `fraction` 低于 `98%`，节点拒绝执行；可先换方向、减小位移，不能通过降低检查值强行驱动实物。

## 7. 第三阶段：直接连接 STM32

接线：

```text
USB-TTL TXD -> STM32 PE7  (UART7_RX)
USB-TTL RXD <- STM32 PE8  (UART7_TX)
USB-TTL GND -> STM32 GND
```

不要将 USB-TTL 的 5 V 接到 STM32 逻辑引脚。串口为 `115200, 8N1`。

先确认设备和占用情况：

```bash
ls -l /dev/ttyUSB* /dev/serial/by-id/ 2>/dev/null
groups
sudo fuser -v /dev/ttyUSB0
```

确保没有 Arduino 串口监视器、`cat`、旧 ROS 节点或 Python 脚本占用串口。然后启动：

```bash
ros2 launch armrobot_simtoreal real_joint1.launch.py \
  serial_port:=/dev/ttyUSB0
```

启动日志必须确认：

```text
STM32 READY
STM32 acknowledged ENABLE
arm_controller active
```

监视器应持续打印类似：

```text
shoulder_pitch: reference=... actual=... error=... age=...
```

`age` 应小于 `0.5 s`。如果反馈过期或 STM32 报故障，先停机处理，不能继续 Execute。

## 8. 先绕过 MoveIt 测试完整执行

第一次只使用约 `0.05 rad` 的小动作：

```bash
ros2 run armrobot_simtoreal joint1_action_probe.py --ros-args \
  -p execute:=true \
  -p delta:=0.05 \
  -p duration:=4.0
```

结果含义：

- `SUCCESSFUL`：控制器、硬件插件、串口、STM32、CAN 和反馈闭环可以完成动作；若 RViz 仍失败，问题在 MoveIt 起点或控制器映射层。
- `PATH_TOLERANCE_VIOLATED (-4)`：运动过程中实际电机明显跟不上轨迹。检查负载、MIT `Kp/Kd`、电机使能、CAN 反馈和 STM32 斜坡。
- `GOAL_TOLERANCE_VIOLATED (-5)`：结束后 8 秒内仍未进入 `0.10 rad` 目标误差。不能只把容差无限放大，应先确认真实位置反馈、方向、零位和承载能力。
- action server 不存在：`arm_controller` 没有激活或加载了错误工作区。

## 9. 再使用 MoveIt 驱动实物

直接 action 测试成功后，在 RViz 中：

1. `Planning Group` 选择 `arm`。
2. `Start State` 必须是 `<current>`。
3. 只设置小目标，且 joint1 保持在正负 30 度软件限位内。
4. 确保 `Loop Animation` 关闭。
5. 点一次 `Plan`，确认轨迹后点一次 `Execute`。
6. 执行期间不要运行 `rqt_joint_trajectory_controller`、键盘节点或其他轨迹发布器。

要在实物模式测试笛卡尔轨迹，保持 `real_joint1.launch.py` 运行，再按第 6 节启动 `cartesian_once.launch.py`。第一次把位移减到 `0.005 m`，先使用 `execute:=false`。

## 10. Execute 失败的精确诊断

执行失败后立即运行：

```bash
ros2 control list_controllers
ros2 action info /arm_controller/follow_joint_trajectory
ros2 topic echo /arm_controller/controller_state --once
ros2 topic echo /joint_states --once
ros2 topic echo /arm_controller/follow_joint_trajectory/_action/status --once
ros2 topic info /arm_controller/joint_trajectory -v
```

判断顺序：

1. `Plan` 失败：检查 IK、碰撞、关节限位和起始状态，与串口无关。
2. action goal 被拒绝：检查控制器状态、关节名称和轨迹时间戳。
3. action 执行后 `ABORTED`：查看 monitor 的期望值/反馈值误差，通常是跟踪容差或反馈中断。
4. action `SUCCEEDED` 但电机不动：真实反馈可能并非来自电机，或 STM32 没有把命令送到 CAN；应核对 CAN 帧和电机反馈，而不是继续调 MoveIt。
5. action 被 `CANCELED`：通常存在第二个命令源或手动取消。关闭 rqt、键盘节点和重复 launch。

## 11. MoveIt、Gazebo 与 MoveIt Servo 的选择

- 离散目标位姿、避障、点到点动作：使用 MoveIt 2 + `FollowJointTrajectory`，这是本工程当前方案。
- 先验证模型和控制器：使用 Gazebo 或 `mock_components`，它们不是实物运行的必需中间层。
- 摇杆/键盘连续控制末端速度或位姿：后续使用 MoveIt Servo。它需要高频、稳定且准确的全部真实关节反馈；当前只有 joint1 真实反馈，暂时不应直接用于 7 轴实物遥操作。

官方参考：

- MoveIt 低层控制器配置：https://moveit.picknik.ai/main/doc/examples/controller_configuration/controller_configuration_tutorial.html
- MoveGroup 笛卡尔路径：https://moveit.picknik.ai/main/doc/examples/move_group_interface/move_group_interface_tutorial.html
- MoveIt Servo：https://moveit.picknik.ai/main/doc/examples/realtime_servo/realtime_servo_tutorial.html
- ros2_control JointTrajectoryController：https://control.ros.org/jazzy/doc/ros2_controllers/joint_trajectory_controller/doc/userdoc.html
- ros2_control 官方示例：https://github.com/ros-controls/ros2_control_demos
