# Codex 账号切换完整接力文档

更新时间：2026-07-15  
当前主要任务：使用真实 `armrobot` URDF 建立 ROS 2 Jazzy + MoveIt 2 + Gazebo + STM32 UART7 + 达妙电机 Sim-to-Real 系统。  
Windows 项目根目录：`G:\iwen-codex\codex-list`  
当前真实机械臂 ROS 工程：`G:\iwen-codex\codex-list\ros_contral\ros2\ros2_armrobot`

> 给新 Codex：请先完整阅读本文件，再阅读
> `ros_contral/ros2/ros2_armrobot/MOVEIT2_GAZEBO_REAL_GUIDE_CN.md`，然后检查实际文件。
> 涉及实物前必须重点阅读第 4A 节“达妙 DM-J4310P-2EC 专项知识库”，并将其参数与当前固件、达妙上位机配置逐项核对。
> 不要从零重新生成项目，也不要覆盖用户其他工程。当前代码已经写完，但尚未在用户 Ubuntu 虚拟机完成首次编译和运行验证。

## 1. 当前最重要的接力点

用户虚拟机中的真实源码路径是：

```text
/home/jojo/ros2_armrobot
```

之前建议建立的干净工作区是：

```text
/home/jojo/armrobot_ws
```

用户刚刚在 `/home/jojo/armrobot_ws` 执行：

```bash
colcon build --symlink-install --parallel-workers 2
```

结果为：

```text
Summary: 0 packages finished [0.19s]
```

这不是代码编译失败，而是 `/home/jojo/armrobot_ws/src` 中没有 ROS 包。下一步必须先执行：

```bash
find /home/jojo/ros2_armrobot/src \
  -maxdepth 2 -type f -name package.xml -print
```

如果能看到 5 个包，则复制到干净工作区：

```bash
mkdir -p /home/jojo/armrobot_ws/src
cp -a /home/jojo/ros2_armrobot/src/. \
  /home/jojo/armrobot_ws/src/

cd /home/jojo/armrobot_ws
colcon list
```

`colcon list` 应出现：

```text
armrobot_bringup
armrobot_description
armrobot_dm_hardware
armrobot_dm_tools
armrobot_moveit_config
```

然后逐条执行，不能把 `rosdep` 和 `colcon` 粘成一条命令：

```bash
source /opt/ros/jazzy/setup.bash
cd /home/jojo/armrobot_ws
rosdep install --from-paths src --ignore-src -r -y --rosdistro jazzy
colcon build --symlink-install --parallel-workers 2
source /home/jojo/armrobot_ws/install/setup.bash
ros2 pkg prefix armrobot_moveit_config
ros2 launch armrobot_moveit_config demo.launch.py
```

## 2. 用户环境和固定版本

### 2.1 主机与虚拟机

- Windows 主机。
- VMware Workstation 17 Pro。
- Ubuntu 24.04 LTS 虚拟机。
- ROS 2 版本：Jazzy。
- Linux 用户名：`jojo`。
- 当前用户已加入 `dialout` 组。
- USB 转 TTL 在虚拟机中识别为 `/dev/ttyUSB0`。
- 用户需要中文、逐步、可直接复制执行的命令，尤其容易把两个命令粘到同一行，因此每条命令要明确分开。

### 2.2 已存在的 ROS 工作区

```text
/home/jojo/dm_arm_jazzy_ws
/home/jojo/ros2_ws
/home/jojo/ros2_armrobot
/home/jojo/armrobot_ws
```

- `/home/jojo/dm_arm_jazzy_ws`：之前由我们创建的一关节达妙电机示例，6 个包已经成功编译。
- `/home/jojo/ros2_ws`：用户复制来的旧 MoveIt 示例，包含 `my_robot_*` 包；曾因为复制完整 `ros2_controllers` 导致 3.8 GiB 内存虚拟机编译卡顿。
- 已在旧 `ros2_ws/src/ros2_controllers` 放置 `COLCON_IGNORE`，避免重复编译系统已安装的控制器。
- `/home/jojo/ros2_armrobot`：用户现在提供的真实 URDF 工程源码。
- `/home/jojo/armrobot_ws`：建议用来干净编译当前真实模型的新工作区。

### 2.3 网络和 ROS 软件源经验

- VPN：优信云。
- Windows 主机代理曾使用：`http://192.168.220.1:7897`。
- 虚拟机地址曾为：`192.168.220.128/24`。
- VMware NAT 主机/网关地址：`192.168.220.1`。
- 用户切换 VPN 节点/IP 时，只要主机代理监听地址和端口仍是 `192.168.220.1:7897`，Linux 代理配置通常无需改变。
- `~/.bashrc` 曾配置：

```bash
export http_proxy="http://192.168.220.1:7897"
export https_proxy="$http_proxy"
export HTTP_PROXY="$http_proxy"
export HTTPS_PROXY="$http_proxy"
export ALL_PROXY="$http_proxy"
export no_proxy="127.0.0.1,localhost,::1"
export NO_PROXY="$no_proxy"
```

- 中科大 ROS 2 apt 镜像曾出现仓库索引和 `.deb` 不同步导致 404。
- 已切换清华 TUNA 镜像，`rosdep update --rosdistro jazzy` 成功。
- `rosdep` 输出的 `pkg_resources is deprecated` 只是警告，不是失败原因。
- 已成功安装 `ros-jazzy-gz-ros2-control`，当时版本为 `1.2.19-1noble...`。

## 3. 固定硬件参数

### 3.1 当前真实关节

- 目前只连接并启用一台真实电机。
- ROS 关节名：`shoulder_pitch`。
- 机械关节序号：关节 1。
- 达妙电机型号：用户明确给出 `4310P-2EC`，ROS 元数据统一写为 `DM-J4310P-2EC`。
- 电机模式：MIT。
- CAN 通道：CAN1。
- CAN ID：`0x01`。
- Master ID：`0x11`。
- ROS/STM32 协议索引：0。

### 3.2 STM32 串口

- 使用 UART7，不再使用 PA11/PA12 USB FS。
- USB 转 TTL TXD -> STM32 `PE7` / UART7_RX。
- USB 转 TTL RXD -> STM32 `PE8` / UART7_TX。
- USB 转 TTL GND -> STM32 GND。
- 波特率：115200。
- 格式：8N1。
- Linux 设备：`/dev/ttyUSB0`。
- PA11/PA12 方案之前无法被电脑枚举，所以已经弃用。

### 3.3 STM32 当前控制参数

文件：`ros_contral/H7_arm8_v2_8/Task/CHASSIS_TASK.h`

```c
#define ARM_ACTIVE_MOTOR_NUM           1U
#define ARM_MOTOR_CAN_ID_BASE          0x01U
#define ARM_MOTOR_MASTER_ID_BASE       0x11U
#define ARM_JOINT1_MIN_RAD             (-0.5235988f)
#define ARM_JOINT1_MAX_RAD             0.5235988f
#define ARM_JOINT1_MAX_SPEED_RAD_S     1.0f
#define ARM_JOINT1_DIRECTION           1.0f
#define ARM_JOINT1_MIT_KP              20.0f
#define ARM_JOINT1_MIT_KD              1.0f
```

- 上电位置记录为相对零位。
- ROS 的 `0 rad` 对应 STM32 上电记录的初始位置。
- 当前软件限位为正负 30 度，即正负 `0.5235988 rad`。
- STM32 还具有命令超时、反馈超时、故障掩码和电机使能状态保护。
- 如果实际方向反了，应优先在 STM32 将 `ARM_JOINT1_DIRECTION` 改为 `-1.0f`，不要在多个 ROS 节点分别反向。

## 4. ROS 2 与 STM32 二进制协议

帧格式：

```text
AA 55 | version | type | sequence(u16) | payload_length(u16) | payload | CRC16-CCITT
```

固定值：

```text
version       = 0x01
HELLO         = 0x01
ENABLE        = 0x02
DISABLE       = 0x03
COMMAND       = 0x10
STATE         = 0x11
```

状态位：

```text
STATUS_ENABLED       = 0x01
STATUS_COMMAND_FRESH = 0x02
STATUS_HOME_VALID    = 0x04
```

COMMAND payload：

```text
joint_count(u8) | valid_mask(u16) | float32 position[joint_count]
```

STATE payload：

```text
count(u8)
ready_mask(u16)
fault_mask(u16)
status(u8)
position[count] float32
velocity[count] float32
effort[count] float32
mos_temperature[count] u8
rotor_temperature[count] u8
```

STM32 使用 FreeRTOS。UART7 ISR 只把字节放入环形缓冲区，控制任务负责解析协议和输出 CAN，避免 ISR 与控制逻辑互相抢占。当前固件已经能周期发送合法 STATE 帧。

之前 Linux 原始串口检查成功读到多帧：

```text
aa 55 01 11 ...
```

之后 Gazebo-to-real 日志也曾达到：

```text
ready=True
enabled=True
command_fresh=True
ready_mask=0x0001
fault_mask=0x0000
status=0x07
```

## 4A. 达妙 DM-J4310P-2EC 专项知识库（新账号必须掌握）

这一节是后续账号维护实物控制时的必读内容。信息来源有两类：

1. 官方协议资料：`G:\iwen-codex\codex-list\shuoming.doc`。
2. 已经驱动实物成功的 STM32 工程：`G:\iwen-codex\codex-list\ros_contral\H7_arm8_v2_8`。

当手册示例、旧工程和当前固件不一致时，以电机上位机中真实配置与当前固件中的 `P_MAX/V_MAX/T_MAX` 一致为最高原则。不能只照抄手册中的通用示例值。

### 4A.1 当前电机身份与实际配置

| 项目 | 当前值 |
|---|---|
| 用户给出的型号 | `4310P-2EC` |
| 工程内统一名称 | `DM-J4310P-2EC` / 部分注释写作 `DM-J4310-2EC` |
| 控制模式 | MIT 模式 |
| 当前物理总线 | STM32 `FDCAN1/CAN1` |
| 控制 ID / CAN ID | `0x01` |
| 反馈 ID / Master ID | `0x11` |
| ROS 关节 | `shoulder_pitch` / joint1 |
| ROS/STM32 电机索引 | `0` |
| 位置编码范围 | `-12.5 .. +12.5 rad` |
| 速度编码范围 | `-30 .. +30 rad/s` |
| 力矩编码范围 | `-10 .. +10 N·m` |
| 当前 MIT `Kp` | `20.0` |
| 当前 MIT `Kd` | `1.0` |
| 当前前馈力矩 `t_ff` | `0.0 N·m` |
| 当前关节软件限位 | `-0.5235988 .. +0.5235988 rad`，即正负 30 度 |
| 当前目标最大变化速度 | `1.0 rad/s` |
| 控制周期 | `10 ms`，即 100 Hz |

当前宏定义来自 `Task/CHASSIS_TASK.h`：

```c
#define ARM_ACTIVE_MOTOR_NUM           1U
#define ARM_MOTOR_CAN_ID_BASE          0x01U
#define ARM_MOTOR_MASTER_ID_BASE       0x11U
#define ARM_MOTOR_P_MAX                12.5f
#define ARM_MOTOR_V_MAX                30.0f
#define ARM_MOTOR_T_MAX                10.0f
#define ARM_JOINT1_MIN_RAD             (-0.5235988f)
#define ARM_JOINT1_MAX_RAD             0.5235988f
#define ARM_JOINT1_MAX_SPEED_RAD_S     1.0f
#define ARM_JOINT1_DIRECTION           1.0f
#define ARM_JOINT1_MIT_KP              20.0f
#define ARM_JOINT1_MIT_KD              1.0f
#define ARM_DAMPING_KD                 1.0f
#define ARM_TORQUE_FF                  0.0f
```

特别注意：手册还出现过 `P=12.5、V=45、T=18` 的通用 MIT 示例。那不是当前这台电机在本项目中的编码配置。当前项目与手册 DM4310 示例采用的是 `12.5/30/10`。编码端和解码端只要有一端使用了错误范围，位置、速度或力矩就会发生线性比例错误。

`P_MAX/V_MAX/T_MAX` 是协议满量程和量化换算参数，不能直接理解为机械系统可长期安全运行的极限。尤其 `T_MAX=10` 不代表电机能在任意散热和负载条件下持续安全输出 10 N·m；持续力矩、峰值时间、温升和减速器负载仍应查该型号数据表或在上位机中核实，不能凭空推断。

### 4A.2 MIT 控制的含义

MIT 模式可以概念化为：

```text
tau_cmd ~= Kp * (p_des - p_measured)
         + Kd * (v_des - v_measured)
         + t_ff
```

- `p_des`：目标位置，rad。
- `v_des`：目标速度，rad/s。
- `Kp`：位置刚度。增大后位置保持更硬，但过大会振荡、冲击、发热或过流。
- `Kd`：速度阻尼。适量增加可抑制振荡；过大会响应迟钝、噪声和电流增大。
- `t_ff`：前馈力矩，N·m，可用于重力补偿或已知外载补偿。

手册规定的 MIT 增益编码范围为：

```text
Kp: 0 .. 500，12 bit
Kd: 0 .. 5，12 bit
```

当前正常保持命令为：

```text
p_des = 上电初始位置 + ROS 相对目标
v_des = 0
Kp    = 20
Kd    = 1
t_ff  = 0
```

在尚未取得可靠初始位置，或 ROS 尚未请求使能时，固件使用 `Kp=0、Kd=1、t_ff=0`。这样只提供阻尼，不会因为未知的绝对 `p_des=0` 突然把电机拉向编码器绝对零点。

### 4A.3 MIT 命令帧，8 字节标准 CAN

MIT 模式使用 Classic CAN 标准帧，仲裁 ID 为电机 Control/CAN ID；当前 joint1 即 `0x01`。数据区布局：

| 字节/位 | 内容 | 位宽 | 当前工程范围 |
|---|---|---:|---|
| D0, D1 | `p_des` | 16 bit | `-12.5 .. +12.5 rad` |
| D2, D3 高 4 位 | `v_des` | 12 bit | `-30 .. +30 rad/s` |
| D3 低 4 位, D4 | `Kp` | 12 bit | `0 .. 500` |
| D5, D6 高 4 位 | `Kd` | 12 bit | `0 .. 5` |
| D6 低 4 位, D7 | `t_ff` | 12 bit | `-10 .. +10 N·m` |

当前 `BSP/bsp_motor.c` 的打包顺序是：

```c
data[0] = pos_tmp >> 8;
data[1] = pos_tmp;
data[2] = vel_tmp >> 4;
data[3] = ((vel_tmp & 0x0F) << 4) | (kp_tmp >> 8);
data[4] = kp_tmp;
data[5] = kd_tmp >> 4;
data[6] = ((kd_tmp & 0x0F) << 4) | (tor_tmp >> 8);
data[7] = tor_tmp;
```

浮点与无符号整数的映射：

```text
uint  = (value - min) * ((1 << bits) - 1) / (max - min)
float = uint * (max - min) / ((1 << bits) - 1) + min
```

当前实现会先将每个字段限制到合法范围，再编码发送。按当前量程计算，理论量化步长约为：

```text
位置：25 / 65535  = 0.0003815 rad/count，约 0.0219 度/count
速度：60 / 4095   = 0.01465 rad/s/count
力矩：20 / 4095   = 0.004884 N·m/count
Kp：  500 / 4095  = 0.1221/count
Kd：  5 / 4095    = 0.001221/count
```

主要发送接口：

```c
motor_mit_control_can1(motor, position, velocity, kp, kd, torque);
motor_mit_control_can2(motor, position, velocity, kp, kd, torque);
```

底层共用 `motor_mit_control_on_bus()`，因此后续第二条机械臂可以复用相同编码逻辑，仅切换 CAN 总线和数组索引。

### 4A.4 使能、失能、清错和设置零位

模式对应的 CAN ID 偏移：

```text
MIT 模式：            0x000 + Control ID
位置-速度模式：       0x100 + Control ID
速度模式：            0x200 + Control ID
力位混合模式：        0x300 + Control ID
```

特殊命令均为 8 字节，前 7 个字节为 `FF`：

```text
使能：          FF FF FF FF FF FF FF FC
失能：          FF FF FF FF FF FF FF FD
保存当前位置为零：FF FF FF FF FF FF FF FE
清除错误：      FF FF FF FF FF FF FF FB
```

当前工程只通过 `motor_enable_can1/can2()` 和 `motor_disable_can1/can2()` 使用使能、失能命令。当前工程没有在每次启动时向电机发送 `FE` 保存零位，而是在 STM32 RAM 中记录第一次有效反馈位置作为本次启动的相对零位。这两种“零位”必须严格区分：

- 电机保存零位：会修改电机内部参数，需要明确的标定流程。
- 本项目上电初始位置：只在本次运行期间有效，断电后重新采集，不写电机 Flash。

禁止把 `FE` 放在上电循环或控制循环中，否则可能反复改变机械零位。

### 4A.5 达妙反馈帧与故障码

电机反馈帧的 CAN 仲裁 ID 是 Master ID；当前 joint1 为 `0x11`，不是命令 ID `0x01`。8 字节数据区：

| 字节/位 | 内容 |
|---|---|
| D0 高 4 位 | 电机状态/错误码 |
| D0 低 4 位 | 电机内部 CAN ID |
| D1, D2 | 位置，16 bit |
| D3, D4 高 4 位 | 速度，12 bit |
| D4 低 4 位, D5 | 力矩，12 bit |
| D6 | MOS 温度，摄氏度 |
| D7 | 转子/线圈温度，摄氏度 |

当前 `motor_info_updata()` 解包：

```c
State = rxdata[0] >> 4;
ID = rxdata[0] & 0x0F;
P_int = (rxdata[1] << 8) | rxdata[2];
V_int = (rxdata[3] << 4) | (rxdata[4] >> 4);
T_int = ((rxdata[4] & 0x0F) << 8) | rxdata[5];
```

然后分别使用电机结构体中的 `P_MAX/V_MAX/T_MAX` 解码。手册中的状态值：

```text
0x0 = 失能
0x1 = 使能
0x2 = 输出轴编码器未标定
0x8 = 过压
0x9 = 欠压
0xA = 过流
0xB = MOS 过温
0xC = 电机线圈过温
0xD = 通信丢失
0xE = 过载
```

当前固件将状态 `0`、`1` 视为可识别状态；`2` 或大于等于 `8` 会进入故障判定。反馈超过 `100 ms` 未更新也视为不可用，并在 ROS STATE 帧中设置对应 `fault_mask`。

由于 D0 低 4 位只容纳电机 CAN ID，手册提示电机内部 CAN ID 不应超过 `0x0F`，否则会与高 4 位状态字段重叠。当前 `0x01..0x07` 或历史的 `0x01..0x08` 都在合法范围内。

### 4A.6 CAN ID、Master ID 和双 CAN 扩展规则

- Control/CAN ID：STM32 向某台电机发送命令时使用。
- Master ID：该电机返回反馈帧时使用。
- 同一条物理 CAN 总线上的 Control ID 必须能唯一寻址电机。
- 同一条物理 CAN 总线上的 Master ID 必须唯一，否则反馈帧会冲突，STM32 无法判断来源。
- CAN1 和 CAN2 是两条独立物理总线，所以两边可以各自复用 `CAN ID 0x01..0x07` 和 `Master ID 0x11..0x17`。
- 手册建议 Master ID 大于 Control ID。当前分配遵循这一建议。

双 7 轴预留映射：

```text
CAN1 左/第一条手臂：数组 0..6，CAN ID 0x01..0x07，Master ID 0x11..0x17
CAN2 右/第二条手臂：数组 7..13，CAN ID 0x01..0x07，Master ID 0x11..0x17
```

当前只激活数组索引 0。`ARM_CAN_NUM=2`、`ARM_PER_CAN_MOTOR_NUM=7`、`ARM_MOTOR_NUM=14` 已保留两条机械臂空间，不能误以为固件当前已经安全启用了 14 台电机。

手册还建议：若同一总线不能保证反馈完全错开，应在多电机命令之间留出大于 `200 us` 的间隔，以降低丢帧、冲突和总线拥塞风险。扩展到 7 台电机时要重新审查发送调度，不能在一个时间点无间隔地把所有帧塞入发送 FIFO。

### 4A.7 CAN 物理层和负载要求

- 当前底层发送的是 `FDCAN_STANDARD_ID`、`FDCAN_DATA_FRAME`、`FDCAN_CLASSIC_CAN`，未启用 BRS。
- 电机手册示例使用 Classic CAN 1 Mbps；实机已经跑通的 CubeMX/FDCAN 时序应保留，修改时必须同时确认电机端波特率。
- 一条 CAN 总线的两端各接一个 120 欧终端电阻。断电测量 CAN_H 与 CAN_L，正常并联结果通常约为 60 欧。
- 所有节点必须共地，并检查 CAN_H/CAN_L 没有接反。
- 手册给出的 1 Mbps Classic CAN 实用调度参考约为 6000 帧/秒：3 台电机可约 1 kHz，6 台约 0.5 kHz，12 台约 0.25 kHz，并建议帧间隔大于 200 us。
- 当前项目控制频率只有 100 Hz，是首次联调时刻意采用的保守频率，不是电机或 CAN 的最高能力。

### 4A.8 其他达妙模式，当前项目不要误用

手册还定义了以下模式：

```text
位置-速度模式：CAN ID = 0x100 + Control ID
数据 = p_des(float32 little-endian) + v_des(float32 little-endian)，共 8 字节

速度模式：CAN ID = 0x200 + Control ID
数据 = v_des(float32 little-endian)，共 4 字节

力位混合模式：CAN ID = 0x300 + Control ID
包含 float32 位置以及压缩后的速度限制、电流/力矩限制
```

本 ROS Sim-to-Real 工程明确使用 MIT 模式。历史工程中曾使用速度模式控制转圈或摇杆正反转，但不能把那些 `0x200 + ID` 帧直接复制到当前 MIT 工程。

### 4A.9 上位机寄存器读写知识

手册的电机参数读写使用广播仲裁 ID `0x7FF`：

```text
读取操作码：0x33
写入操作码：0x55
保存操作码：0xAA
```

已确认的寄存器索引：

| 地址 | 名称 | 类型 | 含义 |
|---:|---|---|---|
| `0x00` | `UV_Value` | float | 欠压阈值 |
| `0x01` | `KT_Value` | float | 力矩常数 |
| `0x02` | `OT_Value` | float | 过温阈值 |
| `0x03` | `OC_Value` | float | 过流阈值 |
| `0x04` | `ACC` | float | 加速度 |
| `0x05` | `DEC` | float | 减速度 |
| `0x06` | `MAX_SPD` | float | 最大速度 |
| `0x07` | `MST_ID` | uint32 | Master/反馈 ID |
| `0x08` | `ESC_ID` | uint32 | Control/接收 ID |

写寄存器后参数会立即生效，但只有发送保存命令后才会掉电保留。保存操作必须在电机失能时执行，手册提示预留约 `30 ms`，Flash 擦写寿命约一万次。因此：

- 不要在实时控制循环中写寄存器。
- 不要在每次收到 ROS 命令时保存参数。
- 修改 ID、模式、量程或保护参数前记录原值。
- 完成一次明确配置后，再在失能状态保存一次。

当前 STM32 Sim-to-Real 固件不在运行时读写这些寄存器；它假设电机已通过达妙上位机配置为 MIT 模式、`CAN ID=0x01`、`Master ID=0x11`，且量程与 `12.5/30/10` 一致。

### 4A.10 当前 STM32 上电与控制流程

`Task/CHASSIS_TASK.c` 当前顺序：

1. FreeRTOS 任务启动后等待 1 秒。
2. 初始化 14 槽位数组、ID 和 `P/V/T` 范围，但只激活 joint1。
3. 启动 UART7 中断接收和 ROS 二进制协议解析。
4. 在 CAN1 向 `0x01` 发送一次使能帧。
5. 等待 CAN 仲裁 ID `0x11` 的有效反馈。
6. 将第一次有效反馈位置保存到 `arm_home_position[0]`。
7. ROS 发送的是相对目标；STM32 转换为 `home + direction * relative_target`。
8. 将相对目标限制在正负 30 度，并将绝对目标再次限制在电机协议的正负 12.5 rad。
9. 以最大 `1 rad/s` 斜坡逼近目标。10 ms 周期下每次最多变化 `0.01 rad`。
10. 使能且反馈正常时发送 `Kp=20、Kd=1` 的 MIT 保持命令。
11. ROS 命令超过 `300 ms` 未刷新时保持最后已应用目标，不继续外推。
12. 电机反馈超过 `100 ms`、编码器未标定或出现 `0x8..0xE` 故障时，撤销 ROS 使能请求并保持最后目标。
13. 每 `20 ms` 向 ROS 发送一次 STATE，即 50 Hz。

上电初始位置只是本次会话的相对零位，因此开机时机械臂必须处于安全、无干涉姿态。重新上电会重新定义 ROS 的 `0 rad`。

### 4A.11 位置太软、负载下垂时如何正确调节

用户此前遇到过承重关节加约 2.5 kg 后偏移约 15 度的问题。新账号处理这类问题时应遵循：

1. 先确认机械减速器、供电电压、电流能力、抱闸、固定件和编码器标定正常。
2. 计算负载力矩，而不是只看质量：`tau = m * g * L`。必须知道负载质心到关节轴的力臂 `L`。
3. 确认 STM32 与电机上位机使用完全相同的 `P_MAX/V_MAX/T_MAX`。
4. 小步提高 MIT `Kp` 来增加刚度，例如每次只增加一个较小档位，并在悬空、限位和急停可用的条件下测试。
5. 若提高 `Kp` 后出现振荡，再小步提高 `Kd` 增加阻尼；不能一次把 `Kp/Kd` 拉到上限。
6. 若主要是恒定重力造成稳态偏差，应实现按关节姿态计算的重力补偿，并通过 `t_ff` 提供前馈，而不是无限增大 `Kp`。
7. 持续观察反馈力矩、MOS 温度、线圈温度、电流、噪声和振动；出现过流、过温或机械冲击立即失能。
8. 电机上位机中的内部 PID/保护参数属于另一层配置。修改前保存截图和原值，确认电机处于正确模式，并且只在明确理解参数意义时保存。

当前 joint1 的 `Kp=20、Kd=1、t_ff=0` 是保守联调起点，不是适用于所有关节和负载的最终参数。扩展 14 轴时，每个关节都应有独立的方向、零位、软限位、速度限制、`Kp/Kd` 和重力补偿参数。

### 4A.12 新账号绝对不要做的事

- 不要把手册通用 `12.5/45/18` 直接替换当前 `12.5/30/10`。
- 不要用 CAN ID `0x01` 去过滤 joint1 的反馈；反馈仲裁 ID 是 Master ID `0x11`。
- 不要在同一条 CAN 总线上给多台电机设置相同 Master ID。
- 不要把 MIT、速度模式和位置-速度模式的仲裁 ID及数据格式混在一起。
- 不要在未取得第一次有效反馈前使用非零 `Kp` 拉向绝对位置 0。
- 不要每次上电发送“保存当前位置为零”或频繁写 Flash。
- 不要绕过 STM32 正负 30 度软限位和 1 rad/s 斜坡直接做大幅动作。
- 不要把 `T_MAX` 当作持续安全力矩，也不要在未知力臂时仅凭“2.5 kg”判断增益。
- 不要只发布命令而不检查 `ready_mask/fault_mask/status` 和实际反馈。
- 不要在负载未支撑、急停不可用或人员处于运动范围内时调高增益。

### 4A.13 达妙相关代码定位

```text
官方协议：
G:\iwen-codex\codex-list\shuoming.doc

电机结构体、反馈解码和 MIT 编码：
G:\iwen-codex\codex-list\ros_contral\H7_arm8_v2_8\BSP\bsp_motor.h
G:\iwen-codex\codex-list\ros_contral\H7_arm8_v2_8\BSP\bsp_motor.c

CAN 过滤、接收回调和 Master ID 到数组索引映射：
G:\iwen-codex\codex-list\ros_contral\H7_arm8_v2_8\BSP\bsp_fdcan.h
G:\iwen-codex\codex-list\ros_contral\H7_arm8_v2_8\BSP\bsp_fdcan.c

当前参数、FreeRTOS 控制流程、上电零位和 ROS 串口协议：
G:\iwen-codex\codex-list\ros_contral\H7_arm8_v2_8\Task\CHASSIS_TASK.h
G:\iwen-codex\codex-list\ros_contral\H7_arm8_v2_8\Task\CHASSIS_TASK.c
```

## 5. 当前真实 URDF 关节链

真实模型路径：

```text
G:\iwen-codex\codex-list\ros_contral\ros2\ros2_armrobot\src\armrobot_description
```

原始 7 个转动关节：

```text
1 shoulder_pitch
2 shoulder_roll
3 upper_arm_yaw
4 elbow
5 wrist_yaw
6 wrist_pitch
7 wrist_roll
```

当前决定：

- MoveIt 只规划前 6 个关节。
- `wrist_roll` 已在 URDF 中改为 `fixed`，末端最后一个关节不会动。
- 保留 `wrist_3` 作为规划链末端。
- 增加 `world` link 和 `world_to_base` fixed joint，以固定 Gazebo 基座。
- `shoulder_pitch` URDF 限位同步为正负 `0.5235988 rad`，速度 `0.5 rad/s`。
- 其他关节几何、坐标、网格、原有限位保持原模型逻辑。

网格文件包括：

```text
base_link.stl
shoulder_1.stl
shoulder_2.stl
shoulder_3.stl
upper_arm.stl
lower_arm.stl
wrist_1.stl
wrist_2.stl
writs_3.stl
```

注意最后一个网格原文件名就是拼写为 `writs_3.stl`，代码已按现有文件名引用，不要擅自改名而不更新 URDF。

## 6. 本轮已经创建或修改的 ROS 包

当前 `ros2_armrobot/src` 有 5 个包：

```text
armrobot_description
armrobot_bringup
armrobot_dm_hardware
armrobot_dm_tools
armrobot_moveit_config
```

### 6.1 armrobot_description

主要改动：

- `urdf/armrobot.urdf.xacro`：移除旧的直接 mock ros2_control include；增加 world 固定基座。
- `urdf/arm.xacro`：第一轴安全范围改为正负 30 度；`wrist_roll` 改为 fixed。
- `urdf/armrobot.urdf`：手工同步上述变化，供旧 display 启动使用。
- `urdf/arm.ros2_control.xacro`：移除 `wrist_roll` 控制接口并增加第一轴上下限；该文件现在属于旧显示兼容文件，新的 MoveIt 启动不直接使用它。

### 6.2 armrobot_dm_hardware

这是从已验证的 `my_robot_dm_hardware` 复制并独立重命名的 C++ `ros2_control` SystemInterface。

功能：

- 打开 `/dev/ttyUSB0`，115200 8N1。
- 发送 HELLO、ENABLE、DISABLE、COMMAND。
- 解析 STATE、CRC、ready/fault/status。
- 将 STM32 position/velocity/effort 反馈导出为 ros2_control state interfaces。
- 验证协议索引必须连续。
- 当前 physical system 只包含 `shoulder_pitch`，索引 0。

插件名：

```text
armrobot_dm_hardware/DmSerialSystem
```

### 6.3 armrobot_dm_tools

Python 工具包，包含：

- `gazebo_to_real`：订阅 Gazebo `/joint_states`，只取 `shoulder_pitch`，通过 UART7 发给 STM32。
- 实物反馈发布到 `/real_joint_states`，避免覆盖 Gazebo `/joint_states`。
- `keyboard_shoulder_pitch`：A/D 控制第一轴，0 回零，Q 退出。
- 与 STM32 完全相同的 CRC16、帧解析和状态解码。

### 6.4 armrobot_moveit_config

包含三套 robot_description：

```text
armrobot.urdf.xacro          纯 mock
armrobot.real.urdf.xacro     第一轴真实、其余五轴虚拟
armrobot.gazebo.urdf.xacro   Gazebo gz_ros2_control
```

MoveIt 规划组：

```text
arm
```

规划链：

```text
base_link -> wrist_3
```

实际活动关节为前 6 个，`wrist_roll` fixed 不会成为规划变量。

命名姿态：

```text
home
shoulder_test_positive
shoulder_test_negative
pose_1
pose_2
```

具体值：

| Pose | shoulder_pitch | shoulder_roll | upper_arm_yaw | elbow | wrist_yaw | wrist_pitch |
|---|---:|---:|---:|---:|---:|---:|
| home | 0 | 0 | 0 | 0 | 0 | 0 |
| shoulder_test_positive | 0.1 | 0 | 0 | 0 | 0 | 0 |
| shoulder_test_negative | -0.1 | 0 | 0 | 0 | 0 | 0 |
| pose_1 | 0 | 0.7873 | 0.9945 | 0.0173 | 1.197 | -0.4339 |
| pose_2 | 0.5 | 0.8702 | 0.663 | 0.6072 | -1.3358 | 0 |

第一次带实物只测试正负 `0.1 rad`，不要直接执行 `pose_2`，因为第一轴 `0.5 rad` 已接近当前 `0.5235988 rad` 上限。

控制器：

```text
joint_state_broadcaster
arm_controller (JointTrajectoryController)
```

`arm_controller` 包含 6 个活动关节，允许 partial joint goal，位置命令，位置状态，100 Hz controller manager。

### 6.5 启动文件

纯虚拟 MoveIt：

```bash
ros2 launch armrobot_moveit_config demo.launch.py
```

Gazebo + MoveIt，不连接实物：

```bash
ros2 launch armrobot_moveit_config gazebo_moveit.launch.py \
  mirror_to_real:=false
```

Gazebo + MoveIt + 第一轴实物镜像：

```bash
ros2 launch armrobot_moveit_config gazebo_moveit.launch.py \
  mirror_to_real:=true \
  serial_port:=/dev/ttyUSB0
```

MoveIt 直接控制真实第一轴，其余五轴虚拟：

```bash
ros2 launch armrobot_moveit_config moveit_real_joint1.launch.py \
  serial_port:=/dev/ttyUSB0
```

Gazebo 启动同时尝试打开 RQT Joint Trajectory Controller。Gazebo 本身没有我们新增的“关节按钮”，用户所说的按钮/滑块由 RQT 提供：

```bash
ros2 run rqt_joint_trajectory_controller rqt_joint_trajectory_controller
```

选择：

```text
Controller Manager: /controller_manager
Controller: arm_controller
```

RViz 中可以选择 Planning Group `arm`，拖动末端交互标记，然后点击 `Plan & Execute`；也可以选择命名 Pose。

## 7. 当前电机扩展映射

文件：`armrobot_moveit_config/config/dm_motor_mapping.yaml`

| protocol_index | ROS joint | 当前状态 | CAN | CAN ID | Master ID |
|---:|---|---|---:|---:|---:|
| 0 | shoulder_pitch | active | 1 | 0x01 | 0x11 |
| 1 | shoulder_roll | reserved | 1 | 0x02 | 0x12 |
| 2 | upper_arm_yaw | reserved | 1 | 0x03 | 0x13 |
| 3 | elbow | reserved | 1 | 0x04 | 0x14 |
| 4 | wrist_yaw | reserved | 1 | 0x05 | 0x15 |
| 5 | wrist_pitch | reserved | 1 | 0x06 | 0x16 |
| 6 | wrist_roll | locked_in_urdf | 1 | 0x07 | 0x17 |

扩展下一台真实电机时，必须同时完成：

1. STM32 增加 active count、CAN 收发、home、反馈、限位和 STATE 数组内容。
2. 协议索引必须连续，不能只启用索引 2 而跳过索引 1。
3. 把对应关节从 `ArmRobotReservedVirtual` 移到 `ArmRobotPhysical`。
4. 保持 ROS 和 STM32 payload 顺序一致。
5. 单关节低速验证后再执行多关节 MoveIt 动作。

## 8. 已完成的代码校验

校验脚本：

```text
ros_contral/ros2/ros2_armrobot/tools/validate_workspace.py
```

Windows 上执行：

```powershell
C:\Users\JOJO\.local\bin\python3.14.exe -B tools\validate_workspace.py
```

结果：

```text
armrobot source validation passed
```

已检查：

- Python AST 语法。
- XML、Xacro、URDF、SRDF 基本 XML 语法。
- 6 个活动关节在 URDF、SRDF、ros2_control、MoveIt controller、initial positions 中完全一致。
- `wrist_roll` 是 fixed，且未进入任何控制器。
- 协议索引 0 到 6 连续。
- 索引 0 对应 `shoulder_pitch / 0x01 / 0x11`。
- Python 串口命令帧、分片解析、CRC 和 STATE 解码。
- 源码目录没有残留 `__pycache__`。

尚未完成：

- 当前新包尚未在 Ubuntu Jazzy 首次 `colcon build`。
- 尚未实际展开 Xacro 并运行 `check_urdf`。
- 尚未打开新的 RViz 验证真实网格显示。
- 尚未运行新的 Gazebo 验证模型固定、控制器和 6 关节动作。
- 尚未用新 `armrobot` 模型连接真实电机。

新 Codex 不应声称以上运行验证已经完成。

## 9. Ubuntu 编译后的验证顺序

编译成功后先执行：

```bash
source /opt/ros/jazzy/setup.bash
source /home/jojo/armrobot_ws/install/setup.bash
ros2 pkg prefix armrobot_moveit_config
```

推荐检查 Xacro：

```bash
xacro \
  $(ros2 pkg prefix --share armrobot_moveit_config)/config/armrobot.urdf.xacro \
  > /tmp/armrobot.urdf
check_urdf /tmp/armrobot.urdf
```

然后按顺序：

1. `demo.launch.py`，不接串口。
2. RViz 显示网格、规划组 `arm`、正负 0.1 rad Pose。
3. RQT 单关节滑块。
4. `gazebo_moveit.launch.py mirror_to_real:=false`。
5. `ros2 control list_controllers`，确认两个控制器 active。
6. Gazebo 中通过 RViz Plan & Execute 或 RQT 滑块运动。
7. 电机悬空、准备急停、确认上电初始位置。
8. 检查 `/dev/ttyUSB0` 和 `sudo fuser -v /dev/ttyUSB0`。
9. 启动 `mirror_to_real:=true`。
10. 只测试正负 0.1 rad。
11. 检查 `/real_joint_states`。
12. 最后再测试 MoveIt 直接实物模式。

## 10. 安全边界

- 不允许 Gazebo 镜像模式和 MoveIt 直接实物模式同时运行，它们会争抢 `/dev/ttyUSB0`。
- 上电位置就是 ROS 零位，上电前必须先把机械臂放在安全姿态。
- 第一次测试电机必须悬空或卸载，准备断电/急停。
- RQT 滑块直接向控制器发指令，不经过 MoveIt 碰撞规划。
- MoveIt `pose_2` 第一轴目标为 0.5 rad，不用于首次实物测试。
- 当前 STM32 仍会将目标夹在正负 0.5235988 rad。
- 若停止 ROS 节点，正常析构会发送 DISABLE；异常情况下 STM32 命令超时仍会介入，但不能把软件保护当作急停替代品。
- 不要随意修改达妙电机上位机中的 PID/模式参数；修改前应记录原值并确认 MIT 模式范围与固件一致。

## 11. 常见错误和已经掌握的排查方法

### 11.1 Package not found

检查搜索路径：

```bash
echo "$AMENT_PREFIX_PATH" | tr ':' '\n'
ros2 pkg prefix armrobot_moveit_config
```

如果没有 `/home/jojo/armrobot_ws/install`，说明没编译或没 source。

### 11.2 Summary: 0 packages finished

这表示工作区 `src` 没有被 colcon 识别的包。先执行：

```bash
find src -maxdepth 4 -type f -name package.xml -print
find src -maxdepth 4 -name COLCON_IGNORE -print
colcon list
```

### 11.3 controller_manager 服务不存在

`ros2 control list_controllers` 本身不会启动 controller manager。必须先保持 launch 终端正在运行，再在第二终端查询。若 launch 终端已失败，应先检查其最早的 ERROR。

### 11.4 串口权限或占用

```bash
groups
ls -l /dev/ttyUSB0
sudo fuser -v /dev/ttyUSB0
```

用户应在 `dialout` 组；`fuser` 无输出表示没有程序占用。

### 11.5 ready=False

检查：

- STM32 和电机供电。
- CAN1 ID `0x01`、Master `0x11`。
- 电机 MIT 模式。
- STM32 是否收到电机反馈。
- USB-TTL RXD 是否连接 PE8。
- 共地。

### 11.6 enabled=False

通常说明 STM32 到电脑方向可读，但电脑到 STM32方向失败。检查 USB-TTL TXD -> PE7 和共地。

### 11.7 command_fresh=False

检查 `/joint_states` 是否包含 `shoulder_pitch`，以及 bridge 是否收到 Gazebo 状态：

```bash
ros2 topic echo /joint_states --once
```

### 11.8 Gazebo 能动但实物不动

必须使用：

```bash
mirror_to_real:=true
```

同时确认日志达到 `ready=True, enabled=True, command_fresh=True`。Gazebo 的 ros2_control 本身不会自动控制真实串口，必须运行 bridge。

### 11.9 编译 ros2_ws 卡死

用户虚拟机只有约 3.8 GiB 内存。不要再次编译复制来的整个 `ros2_controllers` 源码。优先使用 apt 安装的 Jazzy 控制器，并用：

```bash
colcon build --symlink-install --parallel-workers 2
```

## 12. 历史项目目录和不要混淆的工程

```text
G:\iwen-codex\codex-list\H7_arm8_v2_7
G:\iwen-codex\codex-list\H7_arm8_v2_8
G:\iwen-codex\codex-list\H7_Chassis_control
G:\iwen-codex\codex-list\H7_CHASSIS_4pi_v2_7
G:\iwen-codex\codex-list\ros_contral
G:\iwen-codex\codex-list\ros_contral\H7_arm8_v2_8
G:\iwen-codex\codex-list\ros_contral\ros2\dm_arm_jazzy_ws
G:\iwen-codex\codex-list\ros_contral\ros2\ros2_ws
G:\iwen-codex\codex-list\ros_contral\ros2\ros2_armrobot
G:\iwen-codex\codex-list\ros_contral\picture
```

目录可能存在同名或历史副本。当前 ROS 真实模型只以：

```text
ros_contral/ros2/ros2_armrobot
```

为准。当前 STM32 串口固件只以：

```text
ros_contral/H7_arm8_v2_8
```

为准。不要因为旧工程名字相似而修改错误目录。

## 13. ESP32 和机械臂历史固定信息

对话中曾使用两组 ESP32 MAC：

早期电位器板：

```text
ESP32_POT_TX  24:D7:EB:0C:82:06
ESP32_POT_RX  D4:D4:DA:71:C8:4E
```

后来更换的新板：

```text
Sender   90:38:0C:A2:61:DE
Receiver A0:A3:B3:2E:8B:C2
```

曾实现或讨论：

- 一个电位器通过两块 ESP32 蓝牙控制机械臂 ID 0x01。
- 两个双轴摇杆控制底盘和升降机构。
- ESP32 接收端仅保留 STOP 和 X 数据。
- 14 个电位器映射两条 7 轴机械臂，CAN1/CAN2 各一条。
- ESP32 Arduino 3.2.0 中 `BluetoothSerial::connect` 需要非 const `uint8_t*`，曾出现 `const uint8_t*` 转换编译错误。
- 新程序曾要求上电打印 MAC，随后又要求删除周期打印避免影响控制。

这些 ESP32 功能不是当前 MoveIt 首次编译任务的一部分。除非用户明确要求，不要在当前 ROS 排错期间同时改 ESP32。

## 14. 用户需求时间线（按对话顺序压缩保留）

以下是本对话中用户提示的技术意图记录。不是隐藏系统提示的导出，而是对用户全部可执行需求和反馈的接力整理。

1. 在 `H7_arm8_v2_7` 中根据 `shuoming.doc` 控制 8 自由度机械臂，电机 CAN ID 01-08，Master ID 11-18，MIT 模式，CAN2 输出，上电自检让 ID 0x01 转 0.5 rad。
2. 改为上电位置保持，有阻尼，外力推动后自动回到上电初始位置。
3. 用电位器、两块 ESP32 蓝牙和 STM32 控制 ID 0x01。
4. 把以前底盘双键控制和 ESP32 收发程序放入 `H7_Chassis_control`。
5. ESP32 端每 3 秒发送 MAC。
6. 写入早期 MAC `24:D7:EB:0C:82:06` 和 `D4:D4:DA:71:C8:4E`，删除周期打印。
7. 8DOF 动作：ID1 正负 30 度往复，ID3 反向抵消，ID4 和 ID7 上电位置保持。
8. 给 ID2 加位置锁定。
9. ID2 太软，增强位置控制。
10. ID2 承载 2.5 kg 后偏移约 15 度，继续增强并解释如何用上位机调 PID。
11. ID1 上电先以最大速度转 5 圈，再进入正常程序。
12. 查询旧程序，用双轴摇杆控制 ID1 正反转，不限圈数。
13. 改回电位器控制旋转，ESP32 收发保持原程序，其他不改。
14. 再改为上电自检，ID1 转 0.5 rad。
15. 返回 ID1/ID3 往复、ID4/ID7 保持的 8DOF 程序。
16. 在 `H7_arm8_v2_8` 改速度模式，双轴摇杆控制正反，ESP32 文件全部放在该目录。
17. 新 ESP32 增加打印 MAC。
18. 写入新 MAC `90:38:0C:A2:61:DE`、`A0:A3:B3:2E:8B:C2` 并删除打印。
19. STM32 接收串口改为 UART7。
20. ESP32 接收端只保留 STOP 和 X；STM32 也只解析这两个数据，参考双轴摇杆底盘程序。
21. 增加上电自检转一圈；电机本身已设置速度模式，注意偏移量。
22. 讨论 CAN2 现有机械臂之外，在 CAN1 增加对称 7DOF 机械臂；确认不同 CAN 总线可复用 CAN ID。
23. 讨论 Master ID 是否可以相同；结论是不同 CAN 总线可相同，同一总线必须避免冲突并按达妙协议配置。
24. 在 `H7_CHASSIS_4pi_v2_7` 综合：CAN2 控制底盘，CAN1 控制升降，两块 ESP32 通讯，删除旧 CAN1 控制。
25. STM32 用 UART7 接收 ESP32。
26. 发送端用两个双轴摇杆，一个输出底盘 X/Y，一个只输出升降 X。
27. 解释 ESP32 GPIO36 对应板上 VP/SVP/36，部分板丝印不同。
28. 将新 ESP32 MAC 写入底盘程序。
29. 修正底盘左右映射反向，前后保持。
30. 统计代码行数。
31. 修改底盘转向，让向左/右时四轮都参与，避免前后轮形成阻碍力。
32. 删除 `H7_arm8_v2_8` 原 ESP32 文件，改为 14 电位器遥操作两条 7 轴机械臂，CAN1/CAN2 各一条，MAC 通讯并上电显示 MAC。
33. 修复 ESP32 Arduino 3.2.0 `BluetoothSerial.connect` 的 const 地址编译错误。
34. 讨论独立完成机械臂、ROS2、MuJoCo/仿真后的薪资能力。
35. 开始 ROS2 控制达妙电机，通过电脑串口到 STM32，实现 Sim-to-Real；参考 XL330 示例和 `ros_contral` 旧项目。
36. 用户澄清此前 ROS2 从未真正跑通，代码来自他人；环境为 Jazzy，从零开始。
37. XL330 只作为 Sim-to-Real 架构参考，不绑定其协议。
38. 先实现 7 轴中的关节 1：MoveIt/Gazebo 动，真实 ID 0x01 / Master 0x11 / 4310P-2EC / MIT 也动；最初计划 USB PA11/PA12，并为 14 关节预留扩展。
39. 要求参考 `ros2_moveit2` 已跑通例程。
40. STM32 使用 RTOS 避免任务冲突。
41. 参考 ROS 官方 `forward_command_controller`。
42. 多次询问总代码行数。
43. 排查 `rosdep` 未初始化、命令粘连、`--symlink-install` 被误传给 rosdep。
44. 排查 GitHub/rosdep 连接超时、SSL EOF、USTC 镜像 404。
45. 讨论将 Codex 放入虚拟机直接跑命令，以及 VPN 无法穿透 VMware。
46. 查看 `ros_contral/picture` 中优信云界面，指导允许局域网、代理端口和 Windows 防火墙。
47. 确认虚拟机地址 `192.168.220.128`，主机代理 `192.168.220.1:7897` 曾超时。
48. Windows 防火墙中 `com.vortex.helper.exe` 存在公用网络 UDP 阻止规则和 TCP 阻止规则。
49. 最终 GitHub curl 得到 HTTP/2 200，网络基本连通。
50. 清华 TUNA rosdep 更新成功，ROS 依赖安装成功。
51. `/home/jojo/dm_arm_jazzy_ws` 中 6 个包成功 `colcon build`。
52. 开始实物连接；最初 PA11/PA12 USB 无法枚举。
53. 改用 USB 转 TTL 连接 STM32 UART7；Linux 出现 `/dev/ttyUSB0`，用户加入 dialout。
54. 原始串口读到合法 `AA 55 01 11` STATE 帧。
55. `ros2 control list_controllers` 在未启动 controller manager 时一直等待，解释必须先 launch。
56. 整理阶段工作文档到 RViz 关节滑块，然后继续 Gazebo。
57. Gazebo 仿真能按指令动，但实物不动。
58. 增加 `mirror_to_real` 启动和 `gazebo_to_real`，日志达到 ready/enabled/fresh。
59. 发现第一轴在约 0.254 rad 停止，检查并调整限位到正负 0.5235988 rad。
60. 电机已经正常启动，要求总结 ROS 和 STM32 工作。
61. 回到旧 `/home/jojo/ros2_ws` MoveIt 模型，希望 URDF 关节 1 对应真实电机并预留其他通道。
62. 旧工作区编译完整 `ros2_controllers` 时卡顿；发现内存 3.8 GiB、swap 3.8 GiB。
63. 在旧 `ros2_ws/src/ros2_controllers` 加 `COLCON_IGNORE`，避免重复源码控制器。
64. 用户最后确认真正的 URDF 是 `ros_contral/ros2/ros2_armrobot`，要求建立 MoveIt、Pose、末端最后关节不动、Gazebo 控制和实物反馈。
65. 本轮已完成新的 5 包 ROS 架构、6 轴规划、第一轴实物映射、Gazebo-to-real 和详细文档。
66. 用户在虚拟机启动时 Package not found，因为环境只加载旧 `ros2_ws` 和 `dm_arm_jazzy_ws`。
67. 用户在空的 `/home/jojo/armrobot_ws` 编译得到 0 packages。
68. 用户确认源码实际路径为 `/home/jojo/ros2_armrobot`。
69. 当前等待用户把 `/home/jojo/ros2_armrobot/src/.` 复制到 `/home/jojo/armrobot_ws/src/` 后重新编译。

## 15. 给新 Codex 的工作方式提示

- 用户希望直接修改真实文件并给出可复制命令，不希望只给理论方案。
- 修改前先检查真实目录，避免在旧副本工作。
- 用户有多个相似 STM32 和 ROS 工程，必须在回复中重复确认当前目标路径。
- 不要撤销用户已有改动，也不要清理不相关目录。
- 对电机实物控制保持保守：小角度、低速度、先仿真、再悬空实测。
- 用户经常逐条粘贴终端输出，应根据最新输出继续，不要让他重复已经成功的步骤。
- 出现 Package not found 时先查 `colcon list`、`install` 和 source 顺序。
- 出现 controller service unavailable 时先确认 launch 是否仍在运行。
- 出现网络问题时优先使用已经成功的 TUNA 源，不要轻易改回 USTC。
- 不要让 rosdep 与 colcon 命令出现在同一代码行。
- 软件版本和 API 若需要联网确认，只使用 ROS/ros-controls/MoveIt 官方资料或本地已成功代码。

## 16. 推荐新账号开场提示词

用户切换账号后，可以把下面这段发给新的 Codex：

```text
请先阅读：
G:\iwen-codex\codex-list\ros_contral\CODEX_ACCOUNT_HANDOFF_FULL_CONTEXT_2026-07-15.md
以及：
G:\iwen-codex\codex-list\ros_contral\ros2\ros2_armrobot\MOVEIT2_GAZEBO_REAL_GUIDE_CN.md

不要重新从零生成工程，也不要改旧的 my_robot 或 dm_arm 示例。
涉及实物前必须重点阅读交接文档第 4A 节，掌握 DM-J4310P-2EC 的 MIT 帧、反馈帧、CAN ID/Master ID、12.5/30/10 量程、上电相对零位和安全限制；不要套用手册的 12.5/45/18 通用示例。
当前真实源码在 Windows 的 ros_contral/ros2/ros2_armrobot，Ubuntu 副本在 /home/jojo/ros2_armrobot。
当前阻塞点是 /home/jojo/armrobot_ws/src 还没有复制源码，所以 colcon 显示 0 packages。
请从接力文档第 1 节继续，先确认 colcon list 出现 5 个 armrobot 包，再编译并根据实际终端输出修复。
```

## 17. 关键文件索引

```text
ros_contral/CODEX_ACCOUNT_HANDOFF_FULL_CONTEXT_2026-07-15.md
shuoming.doc
ros_contral/ros2/ros2_armrobot/MOVEIT2_GAZEBO_REAL_GUIDE_CN.md
ros_contral/ros2/ros2_armrobot/tools/validate_workspace.py
ros_contral/ros2/ros2_armrobot/src/armrobot_description/urdf/armrobot.urdf.xacro
ros_contral/ros2/ros2_armrobot/src/armrobot_description/urdf/arm.xacro
ros_contral/ros2/ros2_armrobot/src/armrobot_moveit_config/config/armrobot.srdf
ros_contral/ros2/ros2_armrobot/src/armrobot_moveit_config/config/dm_motor_mapping.yaml
ros_contral/ros2/ros2_armrobot/src/armrobot_moveit_config/config/ros2_controllers.yaml
ros_contral/ros2/ros2_armrobot/src/armrobot_moveit_config/launch/demo.launch.py
ros_contral/ros2/ros2_armrobot/src/armrobot_moveit_config/launch/gazebo_moveit.launch.py
ros_contral/ros2/ros2_armrobot/src/armrobot_moveit_config/launch/moveit_real_joint1.launch.py
ros_contral/ros2/ros2_armrobot/src/armrobot_dm_tools/armrobot_dm_tools/gazebo_to_real.py
ros_contral/ros2/ros2_armrobot/src/armrobot_dm_hardware/src/dm_serial_system.cpp
ros_contral/H7_arm8_v2_8/BSP/bsp_motor.h
ros_contral/H7_arm8_v2_8/BSP/bsp_motor.c
ros_contral/H7_arm8_v2_8/BSP/bsp_fdcan.h
ros_contral/H7_arm8_v2_8/BSP/bsp_fdcan.c
ros_contral/H7_arm8_v2_8/Task/CHASSIS_TASK.h
ros_contral/H7_arm8_v2_8/Task/CHASSIS_TASK.c
ros_contral/H7_arm8_v2_8/Core/Src/usart.c
```

## 18. 最终状态一句话

Windows 侧真实 armrobot 的 ROS 2/MoveIt/Gazebo/UART7 第一轴 Sim-to-Real 源码已完成并通过静态校验；Ubuntu 侧尚未首次编译，当前唯一直接阻塞是用户把源码放在 `/home/jojo/ros2_armrobot`，却在空的 `/home/jojo/armrobot_ws` 中编译，下一步是复制 `src`、确认 `colcon list` 有 5 个包、再开始真实构建与运行验证。
