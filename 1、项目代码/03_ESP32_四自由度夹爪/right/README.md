# ESP32 四自由度夹爪遥操作

本目录整理自原工程：

```text
G:\iwen-codex\codex-list\teleoperation_contral_esp32
```

原工程没有被修改。本目录包含一套发送端和接收端 Arduino 草图。

## 文件

```text
esp32_4dof_gripper_sender/esp32_4dof_gripper_sender.ino
esp32_4dof_gripper_receiver/esp32_4dof_gripper_receiver.ino
esp32_4dof_gripper_bus_diagnostic/esp32_4dof_gripper_bus_diagnostic.ino
esp32_servo_uart1_loopback/esp32_servo_uart1_loopback.ino
esp32_4dof_gripper_startup_2000_to_1800_test/esp32_4dof_gripper_startup_2000_to_1800_test.ino
```

Arduino IDE 要求草图文件名与所在文件夹同名，请分别打开以上草图。

总线诊断草图只对 ID 1 到 ID 4 执行 `Ping`，读取位置、工作模式和电压，不发送使能或运动命令。接收端出现 `ERR_NO_REPLY` 时，应先运行诊断草图，不要继续运行遥操作接收端。`mode=0` 才是位置模式；其他模式会被正式接收端拒绝。

如果 ID 1 到 ID 4 全部为 `ERR_NO_REPLY`，先断开舵机转接板和舵机电源，用一根跳线短接 ESP32 的 GPIO17 与 GPIO18，再运行 `esp32_servo_uart1_loopback`。持续输出 `PASS` 表示 ESP32 UART1 和两个引脚正常，问题在转接板、接线、舵机供电/共地、ID 或总线波特率；输出 `FAIL` 表示应先解决 ESP32 引脚或开发板配置问题。

`esp32_4dof_gripper_startup_2000_to_1800_test` 是一次性写通道测试：上电等待 3 秒，四个舵机先回到中位 `2000`，随后 ID1 到 ID4 依次移动到 `1800` 并保持。它不会循环，也不会使用蓝牙。由于当前总线无反馈，该草图只能证明写命令是否到达舵机，不能证明真实位置；测试时必须抬空机构并准备断电。

## 功能

- 发送端读取四路电位器，100 ms 采样并通过经典蓝牙 SPP 发送。
- 数据格式：`POT,seq,raw1,raw2,raw3,raw4`。
- 接收端控制 HLSCL 总线舵机 ID 1、2、3、4。
- 第 4 路电位器到 ID 4 的映射方向相反。
- 接收端先确认四个舵机反馈和位置模式，再把 ID 1 到 ID 4 写入安全中位 `2000`。
- 第一帧电位器数据只建立相对零位，不驱动舵机。
- 四个舵机的 Ping 和位置反馈全部成功后才允许运动。
- 蓝牙断开或超过 1 秒没有数据时保持位置；恢复后的第一帧只重新建立零位。
- 舵机速度由旧版的 `1000` 降为 `60`，加速度由 `60` 降为 `50`。

## 发送端接线

适用于支持经典蓝牙 `BluetoothSerial` 的 ESP32 Dev Module：

| 电位器 | ESP32 ADC |
| --- | --- |
| POT1 中间脚 | GPIO32 |
| POT2 中间脚 | GPIO33 |
| POT3 中间脚 | GPIO34 |
| POT4 中间脚 | GPIO35 |

每个电位器另外两脚分别接 `3V3` 和 `GND`。ADC 输入不得超过 3.3 V。

## 接收端接线

| ESP32 | 舵机总线转接板 |
| --- | --- |
| GPIO17 / Serial1 TX | RX 或信号输入 |
| GPIO18 / Serial1 RX | TX 或信号输出 |
| GND | GND |

舵机必须使用独立电源，并让舵机电源地、转接板地和 ESP32 地共地。

## 依赖与参数

- Arduino ESP32 开发板支持包。
- `BluetoothSerial`，由经典 ESP32 开发板支持包提供。
- `SCServo` 库，接收端使用其中的 `HLSCL`。
- USB 串口监视器：115200 baud。
- 舵机总线：Serial1，1000000 baud，RX=GPIO18，TX=GPIO17。
- 舵机位置范围：0 到 4095；上电初始化位置：2000。
- 蓝牙 PIN：`1234`。

## 旧板蓝牙配置

发送端当前保存的接收端 MAC：

```text
E8:6B:EA:C5:CB:F6
```

原工程记录的板卡地址为：

```text
Sender  : 10:97:BD:33:D9:96
Receiver: E8:6B:EA:C5:CB:F6
```

更换 ESP32 后，需要修改发送端的 `RECEIVER_BT_MAC`。

## 安全提示

本目录的接收端会在反馈检查通过后，把 ID 1 到 ID 4 移动到机构安全中位 `2000`。首次测试仍应抬空夹爪并准备断电；确认舵机 ID、方向和机械限位正确后再安装负载。
