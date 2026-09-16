# 升降零点校准会话记录

## 当前功能状态

- 升降机构保留两类 Flash 数据：
- `0x001000`：运行中的总角度，用于普通掉电恢复。
- `0x002000`：机械零点对应的编码器原始角，用于拆装后重新标定。

- 当前版本的零点校准不是上电限定，任意时刻都可以通过 `KEY8` 档位序列进入。

## 当前校准逻辑

- 默认 `KEY8` 在 `MID`。
- 进入零点校准模式的触发序列：
- `MID -> MAX -> MID`

- 保存并退出零点校准模式的触发序列：
- `MID -> MIN -> MID`

- 如果 `KEY8` 到 `MAX` 后没有回到 `MID`，不会进入校准模式。
- 如果 `KEY8` 到 `MIN` 后没有回到 `MID`，不会保存退出。

## 校准模式下的控制方式

- 正常模式下：
- `R_Y` 控制底盘前后运动。

- 校准模式下：
- 底盘速度输出清零。
- `R_Y` 不再控制底盘，而是控制升降零点调整。
- `R_Y` 有死区，防止中位抖动误触。
- `R_Y` 超出死区后，按偏离中位的幅度计算 `spd`。
- 程序按 `target += spd * dt` 连续更新升降目标角。
- 电机命令使用 `motor_angle_set(target, 1.0f)`，其中 `1.0f` 是到目标角的移动速度。
- `R_Y` 回到中位死区后，`spd = 0`，目标角不再变化，电机停在当前位置。

## 方向与参数

- 校准方向宏在：
- `Task/CONTROL_TASK.c`
- `#define LIFT_CALIB_DIR 1.0f`

- 如果实际方向相反，把它改为：
- `#define LIFT_CALIB_DIR -1.0f`

- 校准最大速度系数在：
- `Task/CONTROL_TASK.c`
- `#define LIFT_CALIB_SPEED_MAX 1.0f`

- 校准死区在：
- `Task/CONTROL_TASK.c`
- `#define LIFT_CALIB_DEAD_ZONE 80`

## USB 调试输出

- 当前 `USB_TASK` 会通过虚拟串口周期发送：

```text
dbg,key8=...,ry=...,act=...,done=...,spd=...,pos=...,total=...
```

- 字段含义：
- `key8`：`KEY8` 当前原始值
- `ry`：`R_Y` 当前原始值
- `act`：是否已进入校准模式，`1` 表示已进入
- `done`：保留状态位
- `spd`：当前校准速度
- `pos`：升降电机当前位置原始反馈
- `total`：当前恢复后的总角度

## 本次改动涉及文件

- `Task/CONTROL_TASK.c`
- `Task/CONTROL_TASK.h`
- `Task/CHASSIS_TASK.c`
- `Task/USB_TASK.c`
- `Task/USB_TASK.h`

## 下次接续建议

- 如果下次需要继续处理这个功能，先让我阅读本文件：
- `SESSION_NOTES_ZERO_CALIBRATION.md`

- 如果你说“先读会话记录文件”，默认就是读这个文件。
