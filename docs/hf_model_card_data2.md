---
license: apache-2.0
library_name: transformers
tags:
  - robotics
  - vla
  - lingbot-vla
  - imitation-learning
---

# lingbot_data2

Lingbot-VLA 在自组装双臂+四自由度手上的 **data_2** 微调权重（`global_step_2048`）。

## 用途

- 输入：三路相机图像 + 关节状态
- 输出：11 维动作（右臂 6 + 末端 1 + 手 4）
- 任务示例：拿水杯等遥操作示教任务

## 文件

| 路径 | 说明 |
|------|------|
| 根目录权重文件 | HuggingFace 格式 `hf_ckpt` |
| `configs/data2_right_arm_hand.json` | 归一化统计 |
| `configs/robot_data2.yaml` | 机器人特征映射 |
| `configs/vla_data2.yaml` | 训练配置副本 |

## 快速部署

代码仓库：[coisini9293/lingbot](https://github.com/coisini9293/lingbot)

```bash
# 下载权重
huggingface-cli download coisini9293/lingbot_data2 \
  --local-dir models/finetuned/lingbot_data2

# 云端推理（仓库内）
python scripts/deploy.py \
  --model-path models/finetuned/lingbot_data2 \
  --port 6006
```

## 训练摘要

- 数据：27 组遥操作示教（约 42260 帧）
- 训练步数：2048
- 开环评估：全部 27 条轨迹各输出一张对比图（见仓库实验结果包）

## 关联

- 代码：https://github.com/coisini9293/lingbot
- 同类 pot14 权重：https://huggingface.co/coisini9293/lingbot_pot14
