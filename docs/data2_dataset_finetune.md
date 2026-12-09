# data_2 数据集微调说明（臂 + 手）

## 原始数据（已核对）

路径：`data/raw/data_2/`

| 子目录 | 内容 | 实测 |
|--------|------|------|
| `arm/` | `data_XXX.csv` + metadata | 14 维，约 50Hz；P0–P6 左，P7–P13 右 |
| `palm/` | `data_XXX.csv` + metadata | 4 维手，约 10Hz |
| `video/` | `N.mp4` | 1920×1080 @60fps，上/下左/下右三路拼接 |

- episode：**27** 条（arm/palm/video 一一对应）  
- 活动臂：几乎全是**右臂**（ep11 左臂有运动，转换默认仍 `--force-side right`）  
- 任务字段已统一为 `完成任务：拿水杯`（`--task-label 拿水杯`）

## 训练用动作空间

```text
observation.state / action : 11 维
  [0:6]  右臂 joint1..6  relative_rad
  [6]    右臂 joint7     relative_rad（effector）
  [7:11] 手   hand1..4   relative_rad
```

相机：裁剪为 `top` / `left` / `right`，缩放 240×320，输出数据集 fps=30。

## 命令

```bash
conda activate lingbotvla
cd /root/autodl-tmp

# 1) 数据质量（每 episode 一张轨迹图）
python scripts/eval_data2_data_quality.py
# → logs/data_quality_data2/ep_XXX_arm_hand.png + summary.json

# 1.5) 生成剔除名单（左臂主导/臂手不同步/手几乎不动等）
python scripts/filter_data2_episodes.py
# → data/raw/data_2/episode_filter.json

# 2) 转换
python scripts/convert_data2_to_lerobot.py --dry-run
python scripts/convert_data2_to_lerobot.py --overwrite --task-label 拿水杯
# 默认自动读取 episode_filter.json 剔除低质量 episode
# 拼接 MP4 会裁成 top/left/right 三路相机（见 robot_configs/data2.yaml）
# → data/processed/data2_right_arm_hand/

# 3) 归一化
python scripts/compute_norm.py --preset data2
# → lingbot-vla/assets/norm_stats/data2_right_arm_hand.json

# 4) 训练（max_steps=4096，早停；**不存中间 ckpt**，结束只留 1 份 hf_ckpt）
# 磁盘紧张时先删旧权重: rm -rf lingbot-vla/output/data2/checkpoints/global_step_*
python scripts/train.py --preset data2 --gpu 0
# → lingbot-vla/output/data2/checkpoints/
#      loss.jsonl
#      early_stop.json       # 最佳 loss / step、早停计数
#      global_step_<N>/hf_ckpt/   # 仅最终或早停 step 一份

# 5) Loss 曲线
python scripts/plot_training_loss.py \
  --loss-file lingbot-vla/output/data2/checkpoints/loss.jsonl \
  --output logs/data2_training_loss.png

# 6) 开环评估（默认全部轨迹，一实验一图 + metrics.json）
python scripts/open_loop_eval.py --preset data2 \
  --model-path lingbot-vla/output/data2/checkpoints/global_step_1284/hf_ckpt
# → logs/open_loop_eval_data2/traj_0.png ... traj_26.png（共 27 张）
# → logs/open_loop_eval_data2/metrics.json
# 如只需部分: --traj-ids 0 1 2
```

## 配置文件

| 文件 | 作用 |
|------|------|
| `lingbot-vla/configs/vla/data2.yaml` | 训练超参、关节维、保存间隔 |
| `lingbot-vla/configs/robot_configs/data2.yaml` | state/action 切分与相机映射 |
| `lingbot-vla/assets/norm_stats/data2_right_arm_hand.json` | 归一化（compute_norm 生成） |

## 训练产物一览

| 类型 | 路径 |
|------|------|
| 中间/最终权重 | `lingbot-vla/output/data2/checkpoints/global_step_*/` |
| HF 部署权重 | `.../global_step_*/hf_ckpt/` |
| Loss 日志 | `.../checkpoints/loss.jsonl` |
| Loss 图 | `logs/data2_training_loss.png` |
| 开环图 | `logs/open_loop_eval_data2/traj_<id>.png` |
| 开环指标 | `logs/open_loop_eval_data2/metrics.json` |
| 数据质量图 | `logs/data_quality_data2/` |

## 部署

见 **[data2_deploy_plan.md](data2_deploy_plan.md)**（遥操作 / 模型接管两套逻辑 + 串口↔云端推理）。
