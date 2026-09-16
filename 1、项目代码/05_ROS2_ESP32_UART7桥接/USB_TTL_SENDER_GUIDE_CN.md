# ROS 2 外置 USB 转 TTL 发送端说明

## 结论

当前 VMware 日志中的 CH341 `-110` 是 USB 控制传输超时，发生在 Linux 与发送端板载 CH340 之间。蓝牙字节转发链路曾通过 16 字节回环测试，因此可以改用以前验证成功的外置 USB 转 TTL。

本方案保留原来的板载 USB-UART0 发送端程序，新增：

```text
esp32_ros_binary_sender_usb_ttl/esp32_ros_binary_sender_usb_ttl.ino
```

该版本使用发送端 ESP32 的 UART2 接收和返回 ROS 二进制数据，UART0 只打印诊断信息。

## 发送端接线

```text
外置 USB-TTL TXD  ----> 发送端 ESP32 GPIO16（UART2_RX）
外置 USB-TTL RXD  <---- 发送端 ESP32 GPIO17（UART2_TX）
外置 USB-TTL GND  ----- 发送端 ESP32 GND
外置 USB-TTL VCC        不连接
```

- TX 和 RX 必须交叉连接。
- USB-TTL 必须是 3.3 V TTL 电平，不能向 GPIO16/17 输入 5 V。
- 发送端 ESP32 继续通过板载 USB 或独立稳定 5 V 电源供电，不要同时用 USB-TTL 的 VCC 供电。
- 外置 USB-TTL 参数为 115200、8N1、无流控。
- 发送端板载 UART0 可以接 Windows Arduino 串口监视器查看诊断；ROS 不能使用这个诊断端口。

接收端与 STM32 的已有接线不变：

```text
接收端 ESP32 GPIO17 TX  ----> STM32 PE7 UART7_RX
接收端 ESP32 GPIO16 RX  <---- STM32 PE8 UART7_TX
接收端 ESP32 GND        ----- STM32 GND
```

## 烧录和 Linux 操作

1. 将新草图烧录到 MAC 为 `68:09:47:52:D9:5A` 的发送端。
2. 接收端继续使用原来的 v3 接收程序，MAC 为 `68:09:47:52:D2:D6`。
3. 将外置 USB-TTL 分配给 Ubuntu 虚拟机。
4. 在 Linux 中查找它的串口：

```bash
ls -l /dev/ttyUSB* /dev/ttyACM* 2>/dev/null
ls -l /dev/serial/by-id/ 2>/dev/null
```

5. 使用实际识别出的端口进行只读链路测试：

```bash
python3 /home/jojo/ros2_esp32_armrobot/tools/check_ros_binary_link.py \
  --port /dev/ttyUSB0 \
  --timeout 30
```

6. 测试成功后启动 MoveIt 2：

```bash
source /opt/ros/jazzy/setup.bash
source /home/jojo/ros2_esp32_armrobot/install/setup.bash
ros2 launch armrobot_esp32_moveit_config moveit_esp32_joint1.launch.py \
  serial_port:=/dev/ttyUSB0 \
  joint_sliders:=true
```

端口号不是固定值。如果出现多个 `/dev/ttyUSB*`，优先使用 `/dev/serial/by-id/` 中对应外置 USB-TTL 的稳定路径。

## 正常诊断表现

发送端 UART0 串口监视器应显示：

```text
[BT] Receiver connected
BT=ON, ROS_TO_BT=..., BT_TO_ROS=..., ROS_DROP=0, RETURN_DROP=0
```

接收端 UART0 应显示：

```text
BT=ON, PC_TO_STM32=..., STM32_TO_PC=...
```

运行 ROS 后，`ROS_TO_BT` 和 `PC_TO_STM32` 应持续增长；STM32 返回状态后，`STM32_TO_PC` 和 `BT_TO_ROS` 也应增长。任何 `DROP` 持续增加都表示链路吞吐或连接仍不稳定。
