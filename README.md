# Lingbot-VLA 自组装双臂+手 训练部署指南

基于 [芯电厂教程](https://hexchip.com/archives/lingbotvla-so100-train-deploy) 的工作流，已扩展支持 **data_2（右臂7 + 四自由度手4）**。

## 项目结构

```
autodl-tmp/
├── lerobot/                    # LeRobot（数据格式 / 参考部署范式）
├── lingbot-vla/                # 训练环境（configs/、deploy/）
├── data/raw/data_2/            # 新采集：arm/ + palm/ + video/
├── data/processed/             # 转换后的 LeRobot 数据集
├── 1、项目代码/                 # ESP32/STM32 板端与采集工具
├── scripts/                    # 全部 Python 脚本
├── logs/                       # 训练曲线、开环图、数据质量图
└── docs/                       # 文档
```

## 和 LeRobot 部署逻辑的关系（先看这个）

**训练后部署闭环与 LeRobot 相同**：多相机观测 + 关节状态 → 策略输出 action chunk → 下发执行。  
你的机型不同，只替换「机器人驱动层」（ESP32 主从 + STM32 CAN/舵机），不换模型服务范式。  
云端无串口时：本地 PC 串口收发，经 WebSocket 把 obs 上传服务器推理，再把动作穿回串口。  

详细改造步骤见：**[docs/data2_deploy_plan.md](docs/data2_deploy_plan.md)**（TELEOP / POLICY 两套逻辑）。

## data_2 快速开训（推荐）

```bash
conda activate lingbotvla
cd /root/autodl-tmp

python scripts/eval_data2_data_quality.py          # 每 episode 一张轨迹图
python scripts/filter_data2_episodes.py            # 生成低质量剔除名单
python scripts/convert_data2_to_lerobot.py --dry-run
python scripts/convert_data2_to_lerobot.py --overwrite --task-label 拿水杯
python scripts/compute_norm.py --preset data2
python scripts/train.py --preset data2 --gpu 0
# data2 默认 max_steps=4096 + early_stop，不存中间 ckpt（见 configs/vla/data2.yaml）

# 开环评估：默认评估全部轨迹，每条实验各出一张图 + metrics.json
python scripts/open_loop_eval.py --preset data2 \
  --model-path lingbot-vla/output/data2/checkpoints/global_step_1284/hf_ckpt
# 如只需部分轨迹: --traj-ids 0 1 2
```

> **当前最终权重**：`lingbot-vla/output/data2/checkpoints/global_step_1284/hf_ckpt/`  
> **部署（网页控制）**：见下方「部署到真机」与 **[local_client/README.md](local_client/README.md)**

说明文档：[docs/data2_dataset_finetune.md](docs/data2_dataset_finetune.md)

## 部署到真机（AutoDL 推理 + 本地网页）

### 架构

```text
本机浏览器（摄像头画面 + 上/左/右分区 +「拿水杯」指令）
    → 本机 web_app.py（串口驱动装置）
    → AutoDL WebSocket 推理（scripts/deploy.py，端口 6006）
```

云端**没有**机械臂串口；串口必须在现场电脑。

### 1）AutoDL 启动推理

```bash
conda activate lingbotvla
cd /root/autodl-tmp
python scripts/deploy.py \
  --model-path lingbot-vla/output/data2/checkpoints/global_step_1284/hf_ckpt \
  --port 6006 \
  --use-length 50 \
  --num-denoising-step 50
```

| 参数 | 说明 |
|------|------|
| `--port` | 默认 `6006`，与 AutoDL 自定义服务映射一致 |
| `--use-length` | 推理时使用的动作序列长度，默认见脚本；当前推荐 `50` |
| `--num-denoising-step` | Flow Matching 去噪步数，默认 `10`；当前推荐 `50` |
| 健康检查 | `http://127.0.0.1:6006/healthz` → `OK` |
| 推理日志 | 默认写入 `logs/deploy_runs/<时间戳>/`（观测图、state、动作、终端） |
| `--no-infer-log` | 关闭服务器落盘 |
| `--no-save-images` | 只记数值、不存图（省磁盘） |

AutoDL 映射弹窗示例（你的截图）：

- 6006 → `https://u687639-g1l8-bae333a9.westd.seetacloud.com:8443`
- 本地 `config.yaml` 里写成 **`wss://`** 开头（https → wss）

### 2）本机打开网页

```bash
# 把 local_client/ 拷到电脑后
cd local_client
pip install -r requirements.txt
cp config.example.yaml config.yaml   # Windows 用 copy
# 编辑 config.yaml：server.url = wss://你的映射地址:8443
python web_app.py --config config.yaml
```

浏览器打开 **http://127.0.0.1:8787** → 开摄像头 → 拖分区 → 输入「拿水杯」。

无硬件时保持 `serial.dry_run: true`，可先验证画面与推理连通。

完整小白步骤、API、故障排查：**[local_client/README.md](local_client/README.md)**

### 训练产物（全部按 global step）

| 产物 | 路径 |
|------|------|
| 中间/最终权重 | `lingbot-vla/output/data2/checkpoints/global_step_*/` |
| HF 部署权重 | `.../hf_ckpt/` |
| Loss 日志 | `.../checkpoints/loss.jsonl` |
| 产物索引 | `.../checkpoints/run_artifacts.json` |
| Loss 曲线 | `logs/data2_training_loss_step*.png` |
| 开环图 | `logs/open_loop_eval_data2/traj_<id>.png`（全部 episode，一实验一图） |
| 开环指标 | `logs/open_loop_eval_data2/metrics.json` |

`data2.yaml` 默认每 **256 step** 存一份中间 checkpoint（`max_checkpoints_to_keep: 8`）。

## 配置文件

| 文件 | 说明 |
|------|------|
| `lingbot-vla/configs/vla/data2.yaml` | data_2 训练（11 维） |
| `lingbot-vla/configs/robot_configs/data2.yaml` | 臂/手/相机映射 |
| `lingbot-vla/configs/vla/pot14.yaml` | 旧 pot14 仅臂 |
| `lingbot-vla/configs/vla/so100.yaml` | SO-100 参考 |

## 自采 pot14（仅臂，历史流程）

见 [docs/pot14_full_guide.md](docs/pot14_full_guide.md)、[docs/pot14_dataset_finetune.md](docs/pot14_dataset_finetune.md)。

```bash
python scripts/convert_pot14_to_lerobot.py --overwrite
python scripts/compute_norm.py --preset pot14
python scripts/train.py --preset pot14 --gpu 0
```

## 新服务器开训

见 [docs/new_server_bootstrap.md](docs/new_server_bootstrap.md)。

```bash
export HF_ENDPOINT=https://hf-mirror.com
bash scripts/bootstrap_new_server.sh
python scripts/verify_env.py
```

## 脚本说明

| 脚本 | 用途 |
|------|------|
| `scripts/convert_data2_to_lerobot.py` | **data_2 arm+palm+mp4 → LeRobot** |
| `scripts/eval_data2_data_quality.py` | **data_2 质量+每集轨迹图** |
| `scripts/compute_norm.py` | 归一化（`--preset data2/pot14/so100`） |
| `scripts/train.py` | 微调（同上 preset） |
| `scripts/open_loop_eval.py` | 开环评估（一轨迹一图） |
| `scripts/plot_training_loss.py` | Loss 曲线 |
| `scripts/deploy.py` | 云端推理 WebSocket 服务（默认端口 6006） |
| `logs/deploy_runs/` | **服务器端**每次推理的输入/输出/终端日志 |
| `local_client/web_app.py` | **本机网页控制**（摄像头+分区+指令） |
| `local_client/chat_control.py` | 本机终端对话控制 |
| `scripts/convert_pot14_to_lerobot.py` | 旧 pot14 转换 |
| `scripts/verify_env.py` | 训练前环境自检 |

## 文档

| 文档 | 说明 |
|------|------|
| **[docs/模型训练实验总结.docx](docs/模型训练实验总结.docx)** | **训练实验总结 Word（数据集/策略/过程/结果+插图）** |
| **[docs/data2_deploy_plan.md](docs/data2_deploy_plan.md)** | **部署改造：两套逻辑 + 串口云端** |
| **[docs/data2_dataset_finetune.md](docs/data2_dataset_finetune.md)** | **data_2 转换与训练** |
| [docs/pot14_full_guide.md](docs/pot14_full_guide.md) | pot14 HF/训练/串口 |
| [docs/full_workflow_summary.md](docs/full_workflow_summary.md) | SO-100 全流程对照 |
| [docs/environment_setup.md](docs/environment_setup.md) | 环境与 step/epoch |

重新生成实验总结 Word：

```bash
python scripts/generate_experiment_report.py
# → docs/模型训练实验总结.docx
```

## 注意事项

1. 所有脚本均为 Python；YAML 作为**位置参数**，不要用 `--config` 误传  
2. data_2 视频是 **1920×1080**，与旧 pot14 的 1280×720 不同，转换脚本已按实测分辨率裁剪  
3. 动作空间 **11 维**；部署客户端与板端协议必须同一维序与 `relative_rad` 零点  
4. 训练前跑 `python scripts/verify_env.py`
5. **开环评估默认跑全部 episode**（data2=27 条），每条输出 `traj_<id>.png`；只需抽样时再加 `--traj-ids 0 1 2`





部署骨架已经接好了，你按下面三步就能跑通。

## 你要的效果怎么对应

| 你的需求 | 怎么用 |
|---------|--------|
| AutoDL 端口映射 | 云端推理开在 **6006**，用弹窗里的地址（你截图那种） |
| 看摄像头 | 本机网页里点「开启摄像头」（用的是**你电脑**的摄像头） |
| 自己选左中右 | 页面上拖分区线（实际是上 / 左 / 右，和训练裁剪一致） |
| 对话「拿水杯」→ 装置动 | 输入框发指令 → 云端推理 → 本机串口执行 |

## 按顺序做

**1. AutoDL 上开推理**

```bash
conda activate lingbotvla
cd /root/autodl-tmp
# 推荐：动作 50 步 + 去噪 10（实时更快）
python scripts/deploy.py \
  --model-path lingbot-vla/output/data2/checkpoints/global_step_1284/hf_ckpt \
  --port 6006 \
  --use-length 50 \
  --num-denoising-step 50
```

python scripts/deploy.py --port 6006 --num-denoising-step 50

记下映射地址，例如：`https://u687639-g1l8-bae333a9.westd.seetacloud.com:8443`

**2. 把 `autodl-tmp/local_client/` 拷到自己电脑**，改 `config.yaml`：

```yaml
server:
  url: "wss://u687639-g1l8-bae333a9.westd.seetacloud.com:8443"  # https 改成 wss
serial:
  dry_run: true   # 先试通，真机再改 false 并填串口
```

**3. 本机启动并打开网页**

```bash
pip install -r requirements.txt
python web_app.py --config config.yaml
```

浏览器打开：**http://127.0.0.1:8787** → 开摄像头 → 拖分区 → 输入「拿水杯」。

每次启动会在本机 `local_client/runs/<时间戳>/` 保存终端输出、观测图、模型动作、串口 TX（详见 `local_client/README.md` 第五节）。

更细的说明在 `autodl-tmp/local_client/README.md`。实例重启后映射地址可能变，以 AutoDL 最新弹窗为准。