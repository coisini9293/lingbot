# data_2 部署改造计划：遥操作 / 模型接管 两套逻辑

> 目标：训练完成后，模型输出**完全接管**机械臂+机械手；遥操作装置保留，可一键切回。  
> 硬件形态与 LeRobot 官方 SO-100 / Koch 不同，但**部署闭环逻辑一致**。

---

## 一、和 HuggingFace LeRobot 部署逻辑的对照

| 环节 | LeRobot 官方（SO-100 等） | 你的自组装装置 | 是否同一套逻辑 |
|------|---------------------------|----------------|----------------|
| 观测 | 多相机图像 + 关节状态 | 三路拼接相机 + 14 臂/4 手电位器转角 | ✅ 同：obs → policy |
| 策略 | ACT/π0/SmolVLA 等输出 action chunk | Lingbot-VLA 输出 11 维 action chunk | ✅ 同：chunk 控制 |
| 下发 | `robot.send_action()` 经 USB/串口写舵机 | PC 串口 → ESP32/STM32 → CAN/舵机 | ✅ 同：动作落地 |
| 形态学 | 官方机器人类封装 | 自研 ESP32 主从 + STM32 双臂 | ❌ 不同：只换**驱动层** |
| 遥操作 | `teleoperate.py` leader→follower | 电位器板 BT → 接收板 → 电机 | ✅ 同：采集/示教路径 |

**结论：**  
训练后部署的「感知 → 推理 → 动作 chunk → 下发」与 LeRobot **一样**。  
你要改的是：**机器人驱动与协议层**（ESP32/STM32/串口），不是换一套模型部署范式。  
云端没有物理串口，因此采用：

```text
装置传感器/相机
    ↓ USB/串口
本地电脑（桥接客户端）
    ↓ WebSocket/HTTP（上传 obs）
AutoDL 推理服务器（deploy.py）
    ↓ action chunk
本地电脑
    ↓ 串口协议
ESP32/STM32 → 臂 + 手
```

这与现有 `docs/pot14_full_guide.md` 第五节一致，data_2 只是把动作维从 7 扩到 **11（臂7+手4）**。

---

## 二、当前板子链路（实测代码结构）

| 模块 | 路径 | 现状 |
|------|------|------|
| 臂遥操作发送 | `02_ESP32_14路电位器/arm14_pot_sender` | 14 路 ADC → 蓝牙帧 |
| 臂遥操作接收 | `02_ESP32_14路电位器/arm14_pot_receiver` | BT → UART(115200) → STM32 |
| 手遥操作发送 | `03_ESP32_四自由度夹爪/*/esp32_4dof_gripper_sender` | 4 路 ADC → BT `POT,seq,...` |
| 手遥操作接收 | `03_ESP32_四自由度夹爪/*/esp32_4dof_gripper_receiver` | BT/USB 行协议 → 舵机 |
| 双臂主控 | `01_STM32_双臂主控` | UART7 + CAN1/CAN2 达妙电机 |
| 采集 | `09_训练数据采集*` | PC 记 CSV（与训练已对齐） |

**两套逻辑**要落在「接收侧」和「本地 PC 桥接」上，发送侧（遥操作杆）采集模式可不变。

---

## 三、两套运行模式（建议协议）

### 模式 A — TELEOP（现有行为）

```text
遥操作板 ADC → BT → 接收板 →（臂）STM32 /（手）舵机
```

- 接收板**只转发/映射**遥操作帧  
- PC 可不介入，或只做日志

### 模式 B — POLICY（模型接管）

```text
相机 + 关节反馈 → 本地 PC → 云端推理 → action(11) → PC 串口 → 接收板/STM32
```

- **忽略**遥操作 BT 输入（或遥操作仅作急停）  
- 接收板/STM32 只执行 `POLICY` 帧里的目标角/目标舵机位

### 模式切换（推荐）

在 **臂接收 ESP32** 与 **手接收 ESP32** 的 USB 串口（接 PC）增加文本命令：

```text
MODE,TELEOP\n
MODE,POLICY\n
MODE?\n          → 回 MODE,TELEOP 或 MODE,POLICY
```

规则：

1. 上电默认 `TELEOP`（安全）  
2. 进入 `POLICY` 后：丢弃 BT 电位器帧；只接受 `ACT,...` 策略帧  
3. `POLICY` 超时（如 >300ms 无新动作）→ 保持最后目标或缓停，并可选自动退回 `TELEOP`  
4. 急停：`ESTOP\n` 双模式都立刻力矩/速度清零

---

## 四、建议新增串口帧（PC → 装置）

与训练坐标系一致：`relative_rad`（相对标定零点）。  
11 维顺序与 `convert_data2_to_lerobot.py` / `robot_configs/data2.yaml` 相同：

```text
index 0..5  右臂 joint1..6 (rad)
index 6     右臂 joint7 / effector (rad)
index 7..10 手 hand1..4 (rad)  —— 下发前再映射成舵机 0..4095
```

### 4.1 臂（经 ESP32 RX → STM32）

```text
FWD,<adc0>,...,<adc13>\n
```

- 实现为 14 路 ADC 目标（见 `local_client/serial_device.py`），不是 `ACT,ARM`  
- ESP32 在 `POLICY` 下把它转成现有 UART 二进制/文本帧转给 STM32（**复用现有 CAN 目标角通路**，不要另起一套电机协议）

### 4.2 手（经夹爪接收板 USB）

训练存的是 `relative_rad`；舵机要 position。映射与采集脚本一致：

```text
servo = baseline_servo + direction * rad_to_counts(relative_rad)
```

帧示例：

```text
ACT,HAND,<seq>,s1,s2,s3,s4\n
```

或直接发弧度由固件换算：

```text
ACT,HAND_RAD,<seq>,r1,r2,r3,r4\n
```

### 4.3 状态回读（装置 → PC，供下一帧 obs）

```text
STATE,ARM,<seq>,j1..j7\n
STATE,HAND,<seq>,r1..r4\n
```

PC 拼成 `observation.state` shape `(11,)` 再送推理。

---

## 五、本地 PC 桥接客户端（新建，不进板子）

建议新脚本：`scripts/policy_serial_bridge.py`（后续实现），职责：

1. 打开串口：臂 RX ESP32、手 RX ESP32（或 STM32 USB）  
2. 读三路相机（与训练相同裁剪：1920×1080 → top/left/right）  
3. 读 `STATE,*` 拼 11 维状态  
4. WebSocket 连 AutoDL `deploy.py`（msgpack，与 `lingbot-vla/deploy/` 一致）  
5. 收到 action chunk（默认 `use_length=16`）后，按控制频率拆步写 `FWD,...` / `ACT,HAND`  
6. 提供 CLI：`--mode teleop|policy`，向板子发 `MODE,*`

**注意：** AutoDL 只跑模型；串口必须在现场电脑。

---

## 六、固件改造清单（按优先级）

### P0 — 可跑通闭环

1. **臂接收 ESP32**（`arm14_pot_receiver.ino`）  
   - 增加 `MODE` / `FWD` / `ESTOP` USB 解析  
   - `TELEOP`：保持现有 BT→STM32  
   - `POLICY`：BT 输入丢弃，USB `FWD` → STM32  

2. **手接收 ESP32**（左右夹爪 `esp32_4dof_gripper_receiver.ino`）  
   - 同样 `MODE` / `ACT,HAND`  
   - `POLICY` 下写舵机目标，忽略 BT `POT,...`  

3. **PC 桥接客户端**  
   - 11 维 obs/action 与 `data2` norm / robot yaml 对齐  

### P1 — 安全与对齐

4. 标定表与训练 `baseline_adc` / `direction` / `reversed` 同源（从 metadata JSON 加载）  
5. 动作限速、关节软限位、超时保持  
6. 相机内参/裁剪参数写成配置文件，转换脚本与桥接共用  

### P2 — 体验

7. 本地也可切「仅回放示范」调试串口，不连云端  
8. 日志：每帧 seq、RTT、丢包计数写入 `logs/deploy_*.jsonl`  

---

## 七、与训练产物的对齐检查表

上真机前必须满足：

| 项 | 训练侧 | 部署侧 |
|----|--------|--------|
| 状态维 | 11 | 串口拼 11 |
| 单位 | `relative_rad` | 同一零点与方向 |
| 活动臂 | 默认右臂 | 只控右臂 CAN2 |
| 相机 | top/left/right 裁剪 | 同 `top_ratio=0.5` |
| 任务文本 | `完成任务：{task}` | 推理 obs 带相同 task |
| 归一化 | `assets/norm_stats/data2_right_arm_hand.json` | deploy 加载同一文件 |
| chunk | `use_length=16` | 客户端按块执行 |

---

## 八、实施顺序（建议）

1. 完成 data_2 转换 → norm → 训练 → 开环评估（本仓库脚本已就绪）  
2. 先在 PC 上用**录好的一帧 obs**打 deploy WebSocket，确认返回 11 维  
3. 改手接收板 `MODE/ACT`（自由度少，易验证）  
4. 改臂接收板 `MODE/ACT` → STM32  
5. 写 `policy_serial_bridge.py` 联调  
6. 小范围桌面任务闭环，再加大动作幅度  

---

## 九、明确不做的事

- 不把 LeRobot 的 `SO100Follower` 类硬套到你的机型上  
- 不在 AutoDL 上直接打开 `/dev/ttyUSB*`  
- 不在未切 `POLICY` 时让模型与遥操作同时写电机（避免抢控）  

---

*相关代码入口：*  
`scripts/convert_data2_to_lerobot.py` · `configs/robot_configs/data2.yaml` · `scripts/deploy.py` · `lingbot-vla/deploy/` · `1、项目代码/02_*` · `1、项目代码/03_*`
