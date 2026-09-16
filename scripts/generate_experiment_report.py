#!/usr/bin/env python3
"""根据仓库内真实训练日志/图表，生成《模型训练实验总结》Word 文档。"""

from __future__ import annotations

import json
from pathlib import Path

from docx import Document
from docx.enum.text import WD_ALIGN_PARAGRAPH
from docx.oxml.ns import qn
from docx.shared import Cm, Inches, Pt, RGBColor


ROOT = Path("/root/autodl-tmp")
ASSETS = ROOT / "docs" / "experiment_report_assets"
OUT = ROOT / "docs" / "模型训练实验总结.docx"
OPENLOOP_METRICS = ROOT / "logs" / "open_loop_eval_data2" / "metrics.json"


def set_run_font(run, name: str = "宋体", size: int = 12, bold: bool = False) -> None:
    run.bold = bold
    run.font.size = Pt(size)
    run.font.name = name
    run._element.rPr.rFonts.set(qn("w:eastAsia"), name)


def add_heading_cn(doc: Document, text: str, level: int) -> None:
    h = doc.add_heading(text, level=level)
    for run in h.runs:
        run.font.color.rgb = RGBColor(0x1F, 0x1F, 0x1F)
        run.font.name = "黑体"
        run._element.rPr.rFonts.set(qn("w:eastAsia"), "黑体")


def add_para(doc: Document, text: str, size: int = 12, bold: bool = False, first_line: bool = True) -> None:
    p = doc.add_paragraph()
    if first_line:
        p.paragraph_format.first_line_indent = Cm(0.74)
    p.paragraph_format.line_spacing = 1.5
    p.paragraph_format.space_after = Pt(6)
    run = p.add_run(text)
    set_run_font(run, size=size, bold=bold)


def add_caption(doc: Document, text: str) -> None:
    p = doc.add_paragraph()
    p.alignment = WD_ALIGN_PARAGRAPH.CENTER
    p.paragraph_format.space_before = Pt(4)
    p.paragraph_format.space_after = Pt(10)
    run = p.add_run(text)
    set_run_font(run, name="楷体", size=10)


def add_image(doc: Document, path: Path, width_inches: float = 5.8, caption: str = "") -> None:
    if not path.exists():
        add_para(doc, f"[缺失图片: {path}]", first_line=False)
        return
    p = doc.add_paragraph()
    p.alignment = WD_ALIGN_PARAGRAPH.CENTER
    run = p.add_run()
    run.add_picture(str(path), width=Inches(width_inches))
    if caption:
        add_caption(doc, caption)


def set_cell_text(cell, text: str, bold: bool = False, size: int = 10) -> None:
    cell.text = ""
    p = cell.paragraphs[0]
    p.alignment = WD_ALIGN_PARAGRAPH.CENTER
    run = p.add_run(text)
    set_run_font(run, size=size, bold=bold)


def add_table(doc: Document, headers: list[str], rows: list[list[str]]) -> None:
    table = doc.add_table(rows=1 + len(rows), cols=len(headers))
    table.style = "Table Grid"
    for i, h in enumerate(headers):
        set_cell_text(table.rows[0].cells[i], h, bold=True, size=10)
    for r_i, row in enumerate(rows):
        for c_i, val in enumerate(row):
            set_cell_text(table.rows[r_i + 1].cells[c_i], val, size=10)
    doc.add_paragraph()


def build() -> Path:
    doc = Document()
    section = doc.sections[0]
    section.top_margin = Cm(2.5)
    section.bottom_margin = Cm(2.5)
    section.left_margin = Cm(2.5)
    section.right_margin = Cm(2.5)

    style = doc.styles["Normal"]
    style.font.name = "宋体"
    style.font.size = Pt(12)
    style._element.rPr.rFonts.set(qn("w:eastAsia"), "宋体")

    # ========== 1 实验概述 ==========
    openloop = (
        json.loads(OPENLOOP_METRICS.read_text(encoding="utf-8"))
        if OPENLOOP_METRICS.exists()
        else None
    )
    if openloop and openloop.get("average_mse") is not None:
        openloop_summary = (
            f"{openloop['average_mse']:.5f} / {openloop['average_mae']:.5f}"
            f"（{len(openloop.get('per_trajectory') or [])} 条轨迹）"
        )
    else:
        openloop_summary = "待评估"

    add_heading_cn(doc, "1 实验概述", 1)
    add_para(
        doc,
        "本实验基于 Lingbot-VLA 视觉-语言-动作（VLA）模型，对自组装双臂+四自由度手台架上采集的"
        "27 组遥操作示教数据进行微调。模型输入为三路相机图像与当前关节状态，输出可执行的动作序列，"
        "用于完成拿水杯等操作。本文说明数据集、模型准备、训练策略、训练过程与开环评估结果。",
    )
    add_table(
        doc,
        ["项目", "内容"],
        [
            ["数据", "27 组遥操作示教"],
            ["动作空间", "11 维（右臂 6 + 末端 1 + 手 4）"],
            ["总帧数", "42260（对齐后 30 fps）"],
            ["相机", "俯视 / 左腕 / 右腕，分辨率 240×320"],
            ["预训练底座", "lingbot-vla-4b + Qwen2.5-VL-3B-Instruct"],
            ["训练步数", "2048（约 2 个 epoch）"],
            ["最终 Loss", "0.1672"],
            ["开环平均 MSE / MAE", openloop_summary],
        ],
    )

    # ========== 2 数据集 ==========
    add_heading_cn(doc, "2 数据集准备", 1)

    add_heading_cn(doc, "2.1 采集内容", 2)
    add_para(
        doc,
        "共采集 27 组遥操作数据。每组包含：臂关节 CSV（约 50Hz，左右臂共 14 维）、"
        "四自由度手 CSV（约 10Hz，4 维）、三路拼接视频（1920×1080@60fps）。"
        "角度统一使用相对标定零点的 relative_rad。统计上 26 组为右臂主运动，1 组为左臂主运动；"
        "转换时统一映射为右臂+手的 11 维动作空间。单组臂时长约 26.4–87.8 秒，均值约 52.2 秒。",
    )

    add_heading_cn(doc, "2.2 转换与动作空间", 2)
    add_para(
        doc,
        "原始数据转为 LeRobot v3.0 格式后用于训练：拼接视频裁成俯视 / 左腕 / 右腕三路并缩放到 240×320；"
        "按 30fps 对齐关节与视频；observation.state 为当前绝对角，action 为下一帧绝对角"
        "（训练时臂与手启用相对状态差分）。处理后共 27 个 episode、42260 帧。",
    )
    add_para(doc, "11 维动作定义：", first_line=False)
    add_table(
        doc,
        ["维度", "含义", "说明"],
        [
            ["[0:6]", "右臂 joint1..6", "relative_rad；训练时相对状态差分"],
            ["[6]", "右臂 joint7（末端）", "relative_rad；不做差分"],
            ["[7:11]", "手 hand1..4", "relative_rad；训练时相对状态差分"],
        ],
    )

    add_heading_cn(doc, "2.3 相机观测样例", 2)
    add_para(doc, "下图为裁剪后的三路观测样例，操作对象为桌上水杯。", first_line=False)
    add_image(doc, ASSETS / "cam_top.jpg", 4.5, "图 2-1 俯视相机样例")
    add_image(doc, ASSETS / "cam_left.jpg", 4.0, "图 2-2 左腕相机样例")
    add_image(doc, ASSETS / "cam_right.jpg", 4.0, "图 2-3 右腕相机样例")

    add_heading_cn(doc, "2.4 数据质量", 2)
    add_para(
        doc,
        "对 27 组遥操作数据逐条绘制臂与手关节轨迹。多数样本左臂静止、右臂与手部有明显运动；"
        "下图给出代表性样本。",
    )
    add_image(
        doc,
        ASSETS / "data2_ep001.png",
        5.5,
        "图 2-4 第 1 组：左臂静止，右臂活跃，手部后半段动作",
    )
    add_image(
        doc,
        ASSETS / "data2_ep013.png",
        5.5,
        "图 2-5 第 13 组：右臂与手部运动较充分",
    )

    # ========== 3 服务器环境配置 ==========
    add_heading_cn(doc, "3 服务器环境配置", 1)
    add_para(
        doc,
        "训练在 AutoDL 云端 GPU 实例上完成，工作目录为 /root/autodl-tmp，"
        "使用 conda 环境 lingbotvla（Python 3.12）。主要软件版本如下。",
    )
    add_table(
        doc,
        ["组件", "版本 / 说明"],
        [
            ["操作系统 / 平台", "Linux（AutoDL）"],
            ["Python", "3.12（conda: lingbotvla）"],
            ["PyTorch", "2.7.1 + CUDA 12.8"],
            ["torchcodec", "0.5（配合 FFmpeg 7）"],
            ["flash-attn", "2.8.3"],
            ["transformers", "4.51.3"],
            ["numpy", "1.26.4"],
            ["训练框架", "Lingbot-VLA + LeRobot v3.0"],
        ],
    )
    add_para(
        doc,
        "训练前执行 python scripts/verify_env.py 做环境自检，全部通过后再开训。",
        first_line=False,
    )

    # ========== 4 模型准备 ==========
    add_heading_cn(doc, "4 模型准备", 1)
    add_para(
        doc,
        "底座为 lingbot-vla-4b，视觉-语言骨干为 Qwen2.5-VL-3B-Instruct。"
        "训练前对 27 组转换后的数据计算 meanstd 归一化统计，并配置三路相机与 11 维关节切分"
        "（臂 6 维、末端 1 维、手 4 维）。",
    )
    add_table(
        doc,
        ["组件", "说明"],
        [
            ["VLA 底座", "lingbot-vla-4b"],
            ["视觉语言骨干", "Qwen2.5-VL-3B-Instruct"],
            ["数据格式", "LeRobot v3.0，27 episode / 42260 frame"],
            ["归一化", "meanstd"],
            ["关节切分", "arm.position×6 + effector×1 + hand.position×4"],
            ["相机", "camera_top / camera_wrist_left / camera_wrist_right"],
        ],
    )

    # ========== 5 训练策略 ==========
    add_heading_cn(doc, "5 训练策略", 1)
    add_para(
        doc,
        "在 27 组遥操作数据上做全量微调，不冻结视觉编码器；采用 FSDP2 分片与 torch.compile；"
        "恒定学习率，小 micro-batch 配合较大梯度累积以适配显存。",
    )
    add_table(
        doc,
        ["超参数", "取值"],
        [
            ["学习率", "5.0e-5（constant）"],
            ["micro_batch_size", "2"],
            ["gradient_accumulation_steps", "16"],
            ["有效 batch（约）", "32"],
            ["max_steps", "2048"],
            ["freeze_vision_encoder", "false"],
            ["data_parallel_mode", "fsdp2"],
            ["video_backend", "torchcodec"],
            ["tokenizer_max_length", "72"],
        ],
    )

    # ========== 6 训练过程 ==========
    add_heading_cn(doc, "6 训练过程", 1)
    add_para(
        doc,
        "共训练 2048 步。第 1 步 Loss=0.9142，第 2048 步 Loss=0.1672；全程最小 0.1001，最大 2.5004。"
        "按 step_time 累加约 2.67 小时，平均约 4.70 秒/步。约覆盖 2 个 epoch"
        "（第 1 个 epoch 约 1320 步，第 2 个约 728 步）。末 100 步平均 Loss≈0.2037。"
        "训练初期 Loss 快速下降，随后在约 0.1–0.4 区间波动，偶有尖峰，整体收敛。",
    )
    add_image(
        doc,
        ASSETS / "data2_loss.png",
        5.8,
        "图 6-1 训练 Loss 曲线（global step 1–2048）",
    )
    add_table(
        doc,
        ["指标", "数值"],
        [
            ["训练步数", "2048"],
            ["起始 / 结束 Loss", "0.9142 / 0.1672"],
            ["最小 Loss", "0.1001"],
            ["末 100 步均值", "0.2037"],
            ["总时长（step_time 累加）", "≈2.67 h"],
            ["平均 step 耗时", "≈4.70 s"],
        ],
    )

    # ========== 7 训练结果 ==========
    metrics = openloop
    per_traj = (metrics or {}).get("per_trajectory") or []
    avg_mse = (metrics or {}).get("average_mse")
    avg_mae = (metrics or {}).get("average_mae")
    n_eval = len(per_traj) if per_traj else 0

    add_heading_cn(doc, "7 训练结果", 1)
    if n_eval > 0 and avg_mse is not None and avg_mae is not None:
        add_para(
            doc,
            f"对训练完成的权重在全部 {n_eval} 条轨迹上做开环评估"
            f"（预测动作与真值对比，chunk_size={metrics.get('chunk_size', 50)}）。"
            "每条实验单独输出一张曲线图，汇总如下：",
        )
        rows = [
            [f"轨迹 {item['traj_id']}", f"{item['mse']:.5f}", f"{item['mae']:.5f}"]
            for item in per_traj
        ]
        rows.append(["平均", f"{avg_mse:.5f}", f"{avg_mae:.5f}"])
        add_table(doc, ["轨迹", "MSE", "MAE"], rows)
        best = min(per_traj, key=lambda x: x["mse"])
        worst = max(per_traj, key=lambda x: x["mse"])
        add_para(
            doc,
            "主要臂关节（Action 0–4）与真值走势基本一致；部分低幅度维度存在噪声与尖峰。"
            f"误差最低为轨迹 {best['traj_id']}（MSE={best['mse']:.5f}），"
            f"相对最大为轨迹 {worst['traj_id']}（MSE={worst['mse']:.5f}）。",
        )
        for i, item in enumerate(per_traj, start=1):
            plot = Path(item["plot"])
            # 优先用评估目录原图；若报告资产目录有副本也可用
            asset_copy = ASSETS / f"data2_openloop_{item['traj_id']}.png"
            img = plot if plot.exists() else asset_copy
            add_image(
                doc,
                img,
                5.5,
                f"图 7-{i} 开环评估：轨迹 {item['traj_id']}（MSE={item['mse']:.4f}）",
            )
        mse_txt, mae_txt = f"{avg_mse:.3f}", f"{avg_mae:.3f}"
    else:
        add_para(
            doc,
            "尚未找到开环评估结果（logs/open_loop_eval_data2/metrics.json）。"
            "请先运行：python scripts/open_loop_eval.py --preset data2",
            first_line=False,
        )
        mse_txt, mae_txt = "—", "—"

    # ========== 8 结论 ==========
    add_heading_cn(doc, "8 结论", 1)
    add_para(
        doc,
        "基于 27 组遥操作数据完成了 Lingbot-VLA 微调：2048 步后 Loss 降至 0.1672，"
        f"开环平均 MSE≈{mse_txt}、MAE≈{mae_txt}，主关节跟踪可用。后续可增加手部动作多样性、"
        "写清具体任务指令，并在真机闭环中进一步验证。",
    )

    doc.save(str(OUT))
    return OUT


if __name__ == "__main__":
    path = build()
    print(f"Wrote: {path} ({path.stat().st_size} bytes)")
