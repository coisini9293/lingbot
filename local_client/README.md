# Lingbot 本地控制客户端

把本目录 `local_client/` 拷到你的电脑（有摄像头、串口的那台）。

## 你要达到的效果

1. 浏览器看到摄像头画面  
2. 可拖拽划分 **上 / 左 / 右** 三个区域（与训练裁剪一致）  
3. 输入「拿水杯」这类指令 → 云端模型推理 → 装置动作  

## 架构（不要搞反）

```text
本机浏览器摄像头 + 网页
        ↓
本机 web_app.py（串口也在本机）
        ↓ WebSocket (wss)
AutoDL 上的 deploy.py（只推理，没有串口）
        ↓ action
本机串口 → ESP32/STM32 → 臂 + 手
```

## 一、AutoDL 上启动推理（云端）

在 AutoDL 终端：

```bash
conda activate lingbotvla
cd /root/autodl-tmp
python scripts/deploy.py \
  --model-path lingbot-vla/output/data2/checkpoints/global_step_2048/hf_ckpt \
  --port 6006
```

- 默认监听 `0.0.0.0:6006`  
- 健康检查：浏览器或 curl 访问实例内 `http://127.0.0.1:6006/healthz` 应返回 `OK`  
- AutoDL 若已自动映射 6006，会给出类似：

  `https://u687639-g1l8-bae333a9.westd.seetacloud.com:8443`

  **本地配置时把 `https` 改成 `wss`：**

  `wss://u687639-g1l8-bae333a9.westd.seetacloud.com:8443`

> 截图里的 6008 是另一个端口；本项目推理默认用 **6006**。若你想用 6008，启动时加 `--port 6008`，并填对应映射 URL。

## 二、本机安装与配置

```bash
cd local_client
python -m venv .venv

# Windows
.venv\Scripts\activate
# macOS / Linux
source .venv/bin/activate

pip install -r requirements.txt
copy config.example.yaml config.yaml   # Windows
# cp config.example.yaml config.yaml   # macOS/Linux
```

编辑 `config.yaml`：

| 项 | 填什么 |
|----|--------|
| `server.url` | AutoDL 映射地址，**wss://...:8443** |
| `serial.arm_port` / `hand_port` | 你电脑上的串口号 |
| `serial.dry_run` | **联调必须 `false` + 正确 COM 口**；无硬件才 `true` |

> **干跑警告：** `dry_run: true` 时串口报文只打印、**不会真发**，臂不会动。真机联调务必改成 `false`。

## 臂不动？先查这几条

1. `serial.dry_run` 是否已是 `false`，COM 口是否写对  
2. 固件是否烧了 POLICY 版，并已发 `MODE,POLICY`  
3. AutoDL 上 `deploy.py` 是否在跑、本机 `wss` 已连上  
4. 用串口助手手动发一条 `FWD,...` 冒烟，确认臂能动

## 三、启动本地网页（推荐）

```bash
python web_app.py --config config.yaml
```

浏览器打开：**http://127.0.0.1:8787**

## 与训练对齐（重要）

| 项 | 设定 |
|----|------|
| `robo_name` | `data2` → `configs/robot_configs/data2.yaml` + `data2_right_arm_hand` norm |
| 任务 | 默认 `force_task: 完成任务：free_motion`（与训练集一致） |
| 画面 | 拼接图裁剪 `top_ratio=0.5`，`mid_x=0.5` 时与训练一样用 `w//2` |
| state | 11 维 relative_rad；`state_source: auto` 优先读板子 `STATE?`，否则用上一目标/标定零位 |
| action | 绝对角 → 右臂写 14 路 `FWD`（左臂钉在 baseline）+ 手 `ACT,HAND` |

固件需支持（已改工程内接收端）：

- 臂：`STATE?` → `STATE,ARM_ADC,...` 或 `STATE,ARM_ADC,NONE`
- 手：`STATE?` → `STATE,HAND_SERVO,s1,s2,s3,s4`

请重新烧录：

- `1、项目代码/02_ESP32_14路电位器/arm14_pot_receiver/`
- `1、项目代码/03_ESP32_四自由度夹爪/right/esp32_4dof_gripper_receiver/`

### 小白操作顺序

1. 点 **开启摄像头**，允许浏览器使用摄像头  
2. 分区尽量保持 **0.50 / 0.50**（与训练裁剪一致）  
3. 看右上角状态灯：本地服务应亮；AutoDL 推理连上后亮  
4. 输入任意指令发送（实际固定发 `完成任务：free_motion`）  
5. 系统会 **多轮闭环**：每轮抓图 → AutoDL → 执行；看本机日志 `state_origin=`  
6. AutoDL 终端应持续出现 `[TASK] round=k/...`  
7. 出问题立刻点 **急停 ESTOP**

`config.yaml` 可调：

```yaml
control:
  force_task: "完成任务：free_motion"
  state_source: "auto"   # auto | serial | tracked | zero
  max_rounds: 30
  max_task_sec: 180
```

> 模型没有单独的「任务成功检测」，「做完」= 跑满轮数 / 超时 / 急停。

### 如何验证

| 检查 | 正常现象 |
|------|----------|
| 摄像头 | 页面里有实时画面 |
| 分区 | 彩色半透明上/左/右区域随拖拽变化 |
| AutoDL | 状态「AutoDL 推理」绿灯；失败时日志有原因 |
| 指令 | dry_run 时终端打印 `FWD,...` / `ACT,HAND,...`；真机则臂手动作 |

## 四、终端版（可选）

```bash
python chat_control.py --config config.yaml
```

提示 `>` 后输入指令回车。`estop` 急停，`quit` 退出。

## 五、实机测试日志（全部中间结果）

以前没有完整落盘，所以云端/仓库里看不到你本机实机测试过程。  
现在 **`web_app.py` / `chat_control.py` 默认都会保存**，目录在本机：

```text
local_client/runs/<UTC时间戳>/
  session.json          # 本次启动配置摘要
  console.log           # 终端 + logging 全文
  events.jsonl          # 任务开始/急停/推理完成等事件
  steps/
    0001/
      meta.json         # 用户输入、task、推理耗时、action shape
      obs_summary.json  # 发给模型的 state + 图像尺寸
      obs_state.npy
      images/top.jpg|left.jpg|right.jpg   # 模型输入图
      action_chunk.npy  # 合并后的动作块
      action_*.npy      # 按 key 拆开的模型原始输出
      serial_tx.jsonl   # 本步发出的 FWD / ACT,HAND 等
    0002/
      ...
```

启动时终端会打印：`本次运行日志目录: .../runs/YYYYMMDD_HHMMSS`

配置（`config.yaml`）：

```yaml
logging:
  enabled: true
  root: "runs"
  save_images: true
  tee_console: true
```

> 日志写在**跑客户端的那台电脑**上，不会自动上传到 AutoDL。把整个 `runs/<时间戳>/` 文件夹拷过来即可复盘。
>
> **服务器端另有一份推理日志**：AutoDL 上 `logs/deploy_runs/<时间戳>/`（`deploy.py` 启动时打印路径），含模型收到的图/state 与输出动作。PC 日志偏串口与执行，服务器日志偏模型 I/O。

## API 一览（本机网页服务）

| 方法 | 路径 | 作用 |
|------|------|------|
| GET | `/` | 控制页面 |
| GET | `/api/health` | 健康检查 |
| GET | `/api/status` | 推理/串口/分区状态 |
| PUT | `/api/regions` | 保存 top_ratio / mid_x |
| POST | `/api/command` | 指令 + 画面 → 推理并执行 |
| POST | `/api/estop` | 急停 |
| POST | `/api/reconnect` | 重连 AutoDL |

浏览器只访问本机 `8787`，由本机再连 AutoDL，**避免跨域**；本机服务已开启 CORS 以便调试。

## 文件说明

| 文件 | 作用 |
|------|------|
| `web_app.py` | **网页控制后端**（推荐） |
| `static/index.html` | 摄像头 + 分区 + 对话页 |
| `chat_control.py` | 终端对话控制 |
| `policy_ws.py` | WebSocket 推理客户端（支持 wss） |
| `serial_device.py` | 臂/手串口 |
| `cameras.py` | 相机与分区裁剪 |
| `action_utils.py` | 11 维动作 ↔ ADC/舵机 |
| `run_logger.py` | 实机会话日志（观测/动作/串口/终端） |
| `config.example.yaml` | 配置模板 |
| `requirements.txt` | 依赖 |
| `runs/` | 每次启动自动生成的中间结果（勿手改） |

## 固件

接收板需支持 `MODE,POLICY` / `FWD,...` / `ACT,HAND,...` / `ESTOP`。  
工程内已改：

- `../1、项目代码/02_ESP32_14路电位器/arm14_pot_receiver/`
- `../1、项目代码/03_ESP32_四自由度夹爪/right/esp32_4dof_gripper_receiver/`

## 常见问题

1. **连不上 AutoDL**  
   - 确认云端 `deploy.py` 已在跑，端口与映射一致  
   - URL 必须是 `wss://` 不是 `https://`  
   - 页面点「刷新状态」，或 `POST /api/reconnect`

2. **摄像头黑屏**  
   - 用 `http://127.0.0.1` 打开（不要用 file://）  
   - 浏览器允许摄像头权限  

3. **有推理无动作 / 臂不动**  
   - 见上方「臂不动？先查这几条」  
   - `dry_run: false` 且串口号正确  
   - 板子已烧 POLICY 固件并切到 POLICY 模式  

4. **指令与训练任务不一致**  
   - 训练语料多为 `完成任务：xxx`；网页会自动加前缀  
   - 若效果差，尽量用与采集时相同的任务说法  
