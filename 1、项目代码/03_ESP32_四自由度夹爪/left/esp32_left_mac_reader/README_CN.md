# 左手 ESP32 蓝牙 MAC 查询程序

草图：`esp32_left_mac_reader.ino`

## 使用方法

1. Arduino IDE 开发板选择 `ESP32 Dev Module`。
2. 保持原有接线即可；本程序不会读取电位器，也不会向舵机发送命令。
3. 建议测试时先断开舵机动力电源，只保留 ESP32 的 USB 连接。
4. 上传程序，打开串口监视器并选择 `115200 baud`。
5. 记录下面一行中的地址：

```text
Bluetooth local MAC (use in peer program): XX:XX:XX:XX:XX:XX
```

程序上电时打印一次，之后每 3 秒打印一次。这个 Bluetooth Classic MAC 才是后续
填写到另一块 ESP32 发送端或接收端程序中的地址。

## 已确认的左手板卡

```text
左手发送端：68:09:47:52:CB:96
左手接收端：68:09:47:52:E5:AE
```
