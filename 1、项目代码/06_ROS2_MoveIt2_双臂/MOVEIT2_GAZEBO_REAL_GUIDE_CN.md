# armrobot MoveIt 2 / Gazebo / 实物联调指南

## 1. 当前工程范围

- ROS 2：Jazzy，Ubuntu 24.04。
- Linux 工作区：`/home/jojo/ros2_armrobot`。
- MoveIt 规划组：`arm`、`left_arm`、`dual_arm`。
- 两条手臂各 7 个可动关节，共 14 个关节。
- `arm_controller` 只控制右臂 7 个关节。
- `left_arm_controller` 只控制左臂 7 个关节。
- 当前实物只启用 `shoulder_pitch`，其余 13 个关节仍为预留虚拟关节。
- joint1 使用 CAN1、CAN ID `0x01`、Master ID `0x11`，电机为 DM-J4310P-2EC MIT 模式。
- STM32 把本次上电第一次有效反馈位置作为 ROS 的 `0 rad`。
- 实物软件限位仍为正负 30 度；本次修复没有绕过限位、反馈检查或故障保护。

## 2. 为什么会出现 Plan 成功但 Execute 失败

`Plan` 只负责在规划场景中生成轨迹；`Execute` 还必须同时满足以下条件：

1. 对应的 `FollowJointTrajectory` 控制器已处于 `active` 状态。
2. MoveIt 中控制器的关节列表与 ros2_control 控制器完全一致。
3. 轨迹起点与 `/joint_states` 的当前状态一致。
4. 执行期间状态反馈持续更新，没有超过路径、目标或执行时间容差。

旧配置让一个 `arm_controller` 同时管理 14 个关节，而单臂规划只生成 7 个关节目标，执行依赖 `allow_partial_joints_goal`。现在已经拆成两个严格对应的 7 关节控制器，并由 spawner 统一管理控制器生命周期。

RViz 中最容易忽略的问题是把 `Start State` 设置成 `home`。如果机械臂当前不在 home，规划仍可能成功，但执行会因为轨迹起点与当前反馈不一致而被拒绝。正常操作必须保持：

```text
Start State: <current>
Goal State:  home / pose_1 / pose_2 / 其他目标
```

## 3. 把 Windows 源码同步到虚拟机

Windows 当前源码目录为：

```text
G:\iwen-codex\codex-list\two_robot\ros_contral\ros2\ros2_armrobot
```

将其中 `src` 和 `tools` 的最新内容同步到：

```text
/home/jojo/ros2_armrobot
```

同步后确认以下文件存在：

```bash
ls /home/jojo/ros2_armrobot/src/armrobot_moveit_config/config
ls /home/jojo/ros2_armrobot/src/armrobot_moveit_config/launch
```

## 4. 重新编译配置包

先关闭之前启动的 Gazebo、RViz 和 MoveIt 终端，再打开新终端执行：

```bash
source /opt/ros/jazzy/setup.bash
cd /home/jojo/ros2_armrobot
colcon build --symlink-install --packages-select armrobot_moveit_config
source /home/jojo/ros2_armrobot/install/setup.bash
ros2 pkg prefix armrobot_moveit_config
```

最后一条应输出：

```text
/home/jojo/ros2_armrobot/install/armrobot_moveit_config
```

## 5. 先验证纯 MoveIt 模式

该模式不连接串口，也不驱动实物：

```bash
source /opt/ros/jazzy/setup.bash
source /home/jojo/ros2_armrobot/install/setup.bash
ros2 launch armrobot_moveit_config demo.launch.py joint_sliders:=false
```

另开终端检查：

```bash
source /opt/ros/jazzy/setup.bash
source /home/jojo/ros2_armrobot/install/setup.bash
ros2 control list_controllers
ros2 action list -t | grep follow_joint_trajectory
```

预期控制器：

```text
joint_state_broadcaster  active
arm_controller          active
left_arm_controller     active
```

预期动作服务器：

```text
/arm_controller/follow_joint_trajectory
/left_arm_controller/follow_joint_trajectory
```

在 RViz 中：

1. `Planning Group` 选择 `arm`。
2. `Start State` 选择 `<current>`。
3. `Goal State` 选择 `shoulder_test_positive` 或拖动交互标记。
4. 先点一次 `Plan`，确认轨迹后再点一次 `Execute`。
5. 到达目标后应停止，不应循环播放；`Loop Animation` 保持关闭。

## 6. 验证 Gazebo 执行链路

```bash
ros2 launch armrobot_moveit_config gazebo_moveit.launch.py \
  mirror_to_real:=false \
  joint_sliders:=false
```

确认控制器和关节反馈：

```bash
ros2 control list_controllers
ros2 topic hz /joint_states
ros2 topic echo /joint_states --once
ros2 action info /arm_controller/follow_joint_trajectory
```

`/joint_states` 应持续发布，并包含 `shoulder_pitch` 到 `wrist_roll` 以及左臂对应的 7 个关节。

不经过 MoveIt，直接测试右臂控制器动作服务器：

```bash
ros2 action send_goal /arm_controller/follow_joint_trajectory \
  control_msgs/action/FollowJointTrajectory \
  "{trajectory: {joint_names: [shoulder_pitch, shoulder_roll, upper_arm_yaw, elbow, wrist_yaw, wrist_pitch, wrist_roll], points: [{positions: [0.1, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0], time_from_start: {sec: 3, nanosec: 0}}]}}" \
  --feedback
```

- 此命令成功：ros2_control 和 Gazebo 正常，继续检查 MoveIt 起点与规划组。
- 此命令失败：优先检查控制器状态、动作结果和 `/joint_states`，问题不在 OMPL。

## 7. Execute 失败时收集准确日志

使用以下方式重新启动并保存日志：

```bash
ros2 launch armrobot_moveit_config gazebo_moveit.launch.py \
  mirror_to_real:=false \
  joint_sliders:=false 2>&1 | tee ~/armrobot_execute.log
```

失败后另开终端执行：

```bash
ros2 control list_controllers
ros2 action info /arm_controller/follow_joint_trajectory
ros2 topic echo /arm_controller/controller_state --once
ros2 topic echo /joint_states --once
grep -Ei "execute|trajectory|controller|tolerance|abort|failed|invalid" \
  ~/armrobot_execute.log | tail -n 160
```

常见日志含义：

- `start point deviates`：RViz 起点不是 `<current>`，或当前状态已变化。
- `controller ... inactive`：控制器没有成功激活，查看 spawner 前面的错误。
- `PATH_TOLERANCE_VIOLATED`：执行中实际/仿真反馈没有跟上目标轨迹。
- `GOAL_TOLERANCE_VIOLATED`：轨迹结束后没有在允许时间内到达目标。
- `TIMED_OUT`：控制器无结果，或仿真时钟、动作服务器异常。
- `Unable to identify any set of controllers`：MoveIt 与 ros2_control 的关节列表不一致，通常是旧安装目录仍在生效。

## 8. MoveIt 直接控制实物 joint1

只有纯仿真执行稳定后再连接实物。先确认串口未被占用：

```bash
groups
ls -l /dev/ttyUSB0
sudo fuser -v /dev/ttyUSB0
```

启动：

```bash
ros2 launch armrobot_moveit_config moveit_real_joint1.launch.py \
  serial_port:=/dev/ttyUSB0 \
  joint_sliders:=false
```

首次测试必须使用小角度目标 `shoulder_test_positive`、`shoulder_test_negative`，并保持 `Start State` 为 `<current>`。当前只有 `shoulder_pitch` 连接 STM32，另外 13 个关节仍由预留虚拟硬件提供状态。

## 9. 本次控制器修复内容

- 将原 14 关节 `arm_controller` 拆分为右臂 `arm_controller` 和左臂 `left_arm_controller`。
- 两个控制器各管理精确的 7 个关节，关闭部分关节目标。
- 三个启动文件都会启动两套控制器。
- MoveIt 不再尝试接管 ros2_control 控制器生命周期，避免与 spawner 重复配置。
- 执行时间缩放为 `2.0`，目标时间余量为 `3.0 s`。
- 保留状态反馈、轨迹容差、目标容差和所有实物安全保护。

## 10. 仍无法执行时需要提供的结果

请提供以下五项，而不是只提供 RViz 中的 `Failed` 提示：

```bash
ros2 control list_controllers
ros2 action list -t | grep follow_joint_trajectory
ros2 action info /arm_controller/follow_joint_trajectory
ros2 topic echo /joint_states --once
grep -Ei "execute|trajectory|controller|tolerance|abort|failed|invalid" \
  ~/armrobot_execute.log | tail -n 160
```

这些结果可以明确区分控制器未激活、动作服务器缺失、轨迹起点不一致、状态反馈异常和执行容差超限。
