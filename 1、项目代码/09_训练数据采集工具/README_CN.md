# 14 路电位器训练数据采集器

## 作用

本工具从**遥操作手臂发送端 ESP32 的 USB 串口**读取现有输出：

```text
RAW_ADC,P0=1234,P1=2345,...,P13=3456
```

然后按实际控制周期保存 CSV。当前控制周期为 `20 ms`，因此目标采集频率为 `50 Hz`。它只读串口，不给 ESP32、STM32 或电机发送任何控制命令。

当前发送端文件：

```text
G:\iwen-codex\codex-list\two_robot\robot_esp32_body\arm14_pot_sender\arm14_pot_sender.ino
```

> 修改采集频率后，必须用Arduino IDE把上面的发送端程序重新上传到发送端ESP32。
> 如果仍运行旧固件，USB只会每秒输出一次 `RAW_ADC`，电脑采集器无法凭空补出50 Hz真实数据。

正确新版启动信息应包含：

```text
Firmware: 2026-08-15-raw-adc-v8-nonblocking-bt
```

新版把可能阻塞数秒的蓝牙连接过程放入独立FreeRTOS任务。即使接收端ESP32关机或蓝牙暂时连接失败，ADC采样和USB `RAW_ADC` 仍会保持50 Hz运行。

该程序已经设置：

- 蓝牙原始 ADC 发送：50 Hz；
- USB 串口 `RAW_ADC`：50 Hz，与蓝牙控制帧同步；
- USB 串口 `VOLT` 和状态监测：1 Hz；
- 串口波特率：115200；
- P0-P6：CAN1 左臂关节 1-7；
- P7-P13：CAN2 右臂关节 1-7。

## 与 STM32 一致的角度换算

记录器参考 `robot_stm32/Task/CHASSIS_TASK.c`：

- 4096 个 ADC 计数对应 `2*pi` 弧度；
- 采用环形差值处理 0/4095 跨界；
- 上电初始位置作为相对 0 位；
- 使用 20 计数死区；
- P3、P4、P12、P13 方向取反。

因此 CSV 中的 `relative_rad` 与 STM32 生成关节位置偏移时使用的含义一致。

## 安装

### 推荐：Windows 一键启动

直接双击：

```text
一键启动_14路电位器训练数据采集.bat
```

中文文件现在只是一个纯 ASCII 跳转入口，实际执行的是
`start_pot_training_logger.bat`。这样可以避免 Windows 10 的 `cmd.exe`
把 UTF-8 中文批处理内容错误解析成命令。两个文件都可以双击启动。

第一次运行时，批处理会自动：

1. 在当前文件夹建立独立的 `.venv` Python 环境；
2. 安装 `pyserial`；
3. 列出电脑上的串口；
4. 让你选择发送端 ESP32；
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
py collect_pot_training_data.py --list-ports
```

Windows 通常显示为 `COM7`、`COM8` 等。Linux 通常是 `/dev/ttyUSB0` 或 `/dev/ttyACM0`。

不要同时打开 Arduino Serial Monitor，因为同一个串口通常只能被一个程序占用。

如果出现 `PermissionError(13)`、`拒绝访问` 或 `could not open port COMx`：

1. 关闭Arduino IDE的串口监视器和串口绘图器；
2. 关闭其他正在运行的数据采集窗口；
3. 必要时完全退出Arduino IDE；
4. 拔下发送端ESP32的USB，等待3秒后重新插入；
5. 重新运行一键采集程序。

## 开始记录

先把遥操作手臂保持在本次训练的初始姿态，然后执行：

```powershell
cd G:\iwen-codex\codex-list\two_robot\pot_training_data_logger
py collect_pot_training_data.py --port COM7 --operator jojo --task reach --label normal
```

把 `COM7` 替换为实际发送端 ESP32 的串口。

程序默认先收集150帧建立相对零位，50 Hz下约为3秒。校准期间不要移动遥操作手臂。看到 `Baseline ready` 后再开始动作。按 `Ctrl+C` 正常结束。

CSV会保存每一个有效的 `RAW_ADC` 帧。为了避免终端打印阻塞采集，屏幕只按5 Hz显示一次预览；屏幕显示频率不等于CSV记录频率。

限制记录 60 秒：

```powershell
py collect_pot_training_data.py --port COM7 --duration 60 --task pick_place --label good
```

Linux 示例：

```bash
python3 collect_pot_training_data.py \
  --port /dev/ttyUSB0 \
  --duration 60 \
  --operator jojo \
  --task reach \
  --label normal
```

## 输出文件

数据默认保存在：

```text
pot_training_data_logger/data/
```

每次记录生成两个文件：

- `pot14_日期_时间.csv`：用于训练的50 Hz逐帧数据；
- `pot14_日期_时间_metadata.json`：零位、关节范围、累计运动量、最大速度和任务标签。

每个关节包含：

- `raw_adc`：未经角度换算的 ADC 值；
- `voltage_v`：估算电压；
- `relative_counts`：相对上电零位的环形差值，已应用 20 计数死区；
- `relative_rad` / `relative_deg`：当前相对关节角；
- `delta_rad`：与上一帧相比的运动量；
- `speed_rad_s`：按实际时间间隔计算的平均角速度；
- `abs_move_rad`：本帧绝对运动量；
- `total_motion_rad`：从本次记录开始累计的绝对运动量；
- `wrap_crossed`：本秒是否跨过 0/4095 边界。

## 用于训练时的建议

只有电位器输入数据通常只能学习“操作者想怎么动”，不能直接判断实物机械臂是否跟上。要训练手臂运动改善模型，建议后续把同一时间戳下的电机反馈位置、速度、力矩和故障状态也加入数据集，并设置清晰标签，例如：

- `normal`：动作平稳且成功；
- `overshoot`：超调；
- `lag`：实物跟随滞后；
- `jitter`：抖动；
- `collision_risk`：接近干涉或限位；
- `failed`：动作失败。

不同任务、速度、负载和操作者应分开记录 session，训练集与验证集也应按 session 划分，避免同一段连续动作同时出现在训练集和验证集中。
