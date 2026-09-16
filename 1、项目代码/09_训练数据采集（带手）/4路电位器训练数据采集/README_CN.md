# 4 自由度手掌训练数据采集器

## 作用

本工具从**遥操作手掌（四自由度夹爪）发送端 ESP32 的 USB 串口**读取现有输出：

```text
[BT-TX] POT,seq,raw1,raw2,raw3,raw4
[BT-OFFLINE] POT,seq,raw1,raw2,raw3,raw4
```

四个 raw 值是发送端**已加偏移校准**的 ADC 值，与蓝牙接收端 `parsePotPacket()` 实际使用的数值完全一致。然后按实际控制周期保存 CSV。当前发送端 `PRINT_INTERVAL_MS = 100`，因此目标采集频率为 `10 Hz`。它只读串口，不给 ESP32、接收端、舵机总线或电机发送任何控制命令。

对应发送端文件：

```text
1、项目代码/03_ESP32_四自由度夹爪/right/esp32_4dof_gripper_sender/esp32_4dof_gripper_sender.ino
1、项目代码/03_ESP32_四自由度夹爪/right/esp32_4dof_gripper_sender_median5/esp32_4dof_gripper_sender_median5.ino
```

> 如果修改了发送端的 `PRINT_INTERVAL_MS`，必须用 Arduino IDE 把发送端程序重新上传到发送端 ESP32，并把本工具的 `--hz` 改成新的采样率。

发送端已设置：

- 蓝牙 `POT,seq,raw1,raw2,raw3,raw4`：10 Hz；
- USB 串口同样以 10 Hz 输出该数据包（带 `[BT-TX]` 或 `[BT-OFFLINE]` 前缀）；
- USB 串口 `[VOLTAGE]`、`[POT-RAW]`、`[POT-CAL]`、`[ADC]` 诊断：10 Hz；
- 串口波特率：115200；
- POT1-POT3：舵机 ID1-ID3，方向正向；
- POT4：舵机 ID4，方向反向。

## 与接收端一致的角度换算

记录器参考 `1、项目代码/03_ESP32_四自由度夹爪/right/esp32_4dof_gripper_receiver/esp32_4dof_gripper_receiver.ino`：

- 电位器为**线性**映射（非环形），`relative_counts = raw - baseline`；
- 采用 3 计数死区（接收端 `SERVO_DEADBAND = 3`）；
- 上电初始位置作为相对 0 位；
- POT4（ID4）方向取反；
- 舵机目标位置：`baseline_servo + direction * relative_counts`，限幅 0..4095；
- 角度估算：HLSCL 舵机通常 0..4095 对应 0..240 度，可用 `--full-scale-deg` 覆盖。

因此 CSV 中的 `servo_target` 与接收端 `rawToServoPosition()` 生成的目标位置含义一致；`relative_rad` 是按满量程角度换算的估算关节角，实际角度范围取决于具体舵机配置。

## 安装

### 推荐：Windows 一键启动

直接双击：

```text
一键启动_手掌训练数据采集.bat
```

中文文件只是一个纯 ASCII 跳转入口，实际执行的是 `start_gripper_training_logger.bat`，避免 Windows 10 的 `cmd.exe` 把 UTF-8 中文批处理内容错误解析成命令。两个文件都可以双击启动。

第一次运行时，批处理会自动：

1. 在当前文件夹建立独立的 `.venv` Python 环境；
2. 安装 `pyserial`；
3. 列出电脑上的串口；
4. 让你选择手掌发送端 ESP32；
5. 输入操作者、动作任务、数据标签和采集时长；
6. 启动采集并把结果保存到 `data` 文件夹。

以后再次双击时会直接复用已经建立的环境，不会重复安装。

### 手动启动

Windows PowerShell：

```powershell
py -m pip install pyserial
```

Ubuntu：

```bash
python3 -m pip install pyserial
```

## 查找串口

```powershell
py collect_gripper_training_data.py --list-ports
```

Windows 通常显示为 `COM7`、`COM8` 等。Linux 通常是 `/dev/ttyUSB0` 或 `/dev/ttyACM0`。

不要同时打开 Arduino Serial Monitor，因为同一个串口通常只能被一个程序占用。

如果出现 `PermissionError(13)`、`拒绝访问` 或 `could not open port COMx`：

1. 关闭 Arduino IDE 的串口监视器和串口绘图器；
2. 关闭其他正在运行的数据采集窗口；
3. 必要时完全退出 Arduino IDE；
4. 拔下发送端 ESP32 的 USB，等待 3 秒后重新插入；
5. 重新运行一键采集程序。

## 开始记录

先把遥操作手掌保持在本次训练的初始姿态，然后执行：

```powershell
py collect_gripper_training_data.py --port COM7 --operator jojo --task grasp --label normal
```

把 `COM7` 替换为实际发送端 ESP32 的串口。

程序默认先收集 30 帧建立相对零位，10 Hz 下约为 3 秒。校准期间不要移动遥操作手掌。看到 `Baseline ready` 后再开始动作。按 `Ctrl+C` 正常结束。

CSV 会保存每一个有效的 `POT` 帧。为了避免终端打印阻塞采集，屏幕只按 2 Hz 显示一次预览；屏幕显示频率不等于 CSV 记录频率。

限制记录 60 秒：

```powershell
py collect_gripper_training_data.py --port COM7 --duration 60 --task pinch --label good
```

### 离线回放（不需要硬件）

用仓库自带的示例输入验证采集流程：

```powershell
py collect_gripper_training_data.py --input-file sample_serial_input.txt --hz 10
```

Linux 示例：

```bash
python3 collect_gripper_training_data.py \
  --port /dev/ttyUSB0 \
  --duration 60 \
  --operator jojo \
  --task grasp \
  --label normal
```

## 输出文件

数据默认保存在：

```text
12_手掌训练数据采集工具/data/
```

每次记录生成两个文件：

- `gripper4_日期_时间.csv`：用于训练的 10 Hz 逐帧数据；
- `gripper4_日期_时间_metadata.json`：零位、舵机目标范围、累计运动量、最大速度、丢包数和任务标签。

每个关节（POT1-POT4 / hand_joint_1-4）包含：

- `raw_adc`：经发送端校准的 ADC 值（与接收端一致）；
- `voltage_v`：估算电压；
- `relative_counts`：相对上电零位的线性差值，已应用 3 计数死区；
- `relative_rad` / `relative_deg`：按满量程角度换算的当前相对关节角；
- `servo_target`：按接收端逻辑推算的舵机目标位置（0..4095）；
- `delta_rad`：与上一帧相比的运动量；
- `speed_rad_s`：按实际时间间隔计算的平均角速度；
- `abs_move_rad`：本帧绝对运动量；
- `total_motion_rad`：从本次记录开始累计的绝对运动量。

每行还记录发送端 `seq`，用于离线分析丢包或延迟。

## 与 14 路手臂采集器的差异

| 项 | 09_训练数据采集工具（手臂） | 12_手掌训练数据采集工具（手掌） |
| --- | --- | --- |
| 通道数 | 14 路（左右臂各 7） | 4 路（4 个手指/关节） |
| 采样率 | 50 Hz | 10 Hz |
| 数据格式 | `RAW_ADC,P0=..,P13=..` | `POT,seq,raw1,raw2,raw3,raw4` |
| 电位器模型 | 环形（0/4095 跨界） | 线性（不跨界） |
| 死区 | 20 计数 | 3 计数（接收端 `SERVO_DEADBAND`） |
| 方向取反 | P3、P4、P12、P13 | POT4（ID4） |
| 角度满量程 | 4096 计数 = 2π rad | 4096 计数 = 240°（可 `--full-scale-deg` 覆盖） |
| 舵机目标 | 不记录 | 记录 `servo_target`（与接收端一致） |

## 用于训练时的建议

只有电位器输入数据通常只能学习“操作者想怎么动”，不能直接判断实物夹爪是否跟上。要训练手掌运动改善模型，建议后续把同一时间戳下的舵机反馈位置、电流、温度和故障状态也加入数据集，并设置清晰标签，例如：

- `normal`：动作平稳且成功；
- `overshoot`：超调；
- `lag`：实物跟随滞后；
- `jitter`：抖动；
- `slip`：抓取打滑；
- `collision_risk`：接近干涉或限位；
- `failed`：动作失败。

不同任务、速度、负载和操作者应分开记录 session，训练集与验证集也应按 session 划分，避免同一段连续动作同时出现在训练集和验证集中。
