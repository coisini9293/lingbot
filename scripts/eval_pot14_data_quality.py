#!/usr/bin/env python3
"""评测 pot14 自采 CSV(+MKV) 数据质量，并画出关节轨迹图。

检查项（每条 episode）:
  - 文件是否齐全（csv / metadata / mkv）
  - 时长、采样率、缺帧/负 dt
  - NaN / 超大跳变 / 几乎不动
  - 左/右臂运动幅度与主臂判定

输出:
  - logs/data_quality_pot14/report.json
  - logs/data_quality_pot14/summary.png      （各 episode 质量总览）
  - logs/data_quality_pot14/traj_XXX.png    （左右臂 7 维轨迹）

用法:
  conda activate lingbotvla
  cd /root/autodl-tmp
  python scripts/eval_pot14_data_quality.py
  python scripts/eval_pot14_data_quality.py --episodes 1 2 3
"""

from __future__ import annotations

import argparse
import csv
import json
import re
import sys
from dataclasses import asdict, dataclass, field
from pathlib import Path

import numpy as np

ROOT = Path(__file__).resolve().parent.parent
DEFAULT_SRC = ROOT / "data" / "data"
DEFAULT_OUT = ROOT / "logs" / "data_quality_pot14"

LEFT_JOINTS = [
    "p0_left_joint_1_relative_rad",
    "p1_left_joint_2_relative_rad",
    "p2_left_joint_3_relative_rad",
    "p3_left_joint_4_relative_rad",
    "p4_left_joint_5_relative_rad",
    "p5_left_joint_6_relative_rad",
    "p6_left_joint_7_relative_rad",
]
RIGHT_JOINTS = [
    "p7_right_joint_1_relative_rad",
    "p8_right_joint_2_relative_rad",
    "p9_right_joint_3_relative_rad",
    "p10_right_joint_4_relative_rad",
    "p11_right_joint_5_relative_rad",
    "p12_right_joint_6_relative_rad",
    "p13_right_joint_7_relative_rad",
]
JOINT_LABELS = [f"j{i}" for i in range(1, 8)]

# 质量阈值（可按需要调）
TARGET_HZ = 50.0
HZ_TOL = 5.0
MAX_JUMP_RAD = 0.5  # 相邻帧单关节突变阈值
MIN_ACTIVE_RANGE = 0.5  # 主臂总行程过小则判「几乎不动」
STUCK_RATIO = 0.95  # 某关节 |delta|≈0 的帧占比过高


@dataclass
class EpisodeReport:
    index: int
    csv: str
    task: str = ""
    n_rows: int = 0
    duration_s: float = 0.0
    mean_hz: float = 0.0
    side: str = "unknown"
    left_range: float = 0.0
    right_range: float = 0.0
    nan_count: int = 0
    negative_dt: int = 0
    jump_count: int = 0
    max_jump_rad: float = 0.0
    stuck_joints: list[str] = field(default_factory=list)
    has_mkv: bool = False
    has_meta: bool = False
    issues: list[str] = field(default_factory=list)
    score: float = 100.0


def parse_args() -> argparse.Namespace:
    p = argparse.ArgumentParser(description="评测 pot14 数据质量并画轨迹图")
    p.add_argument("--src", type=Path, default=DEFAULT_SRC)
    p.add_argument("--out", type=Path, default=DEFAULT_OUT)
    p.add_argument(
        "--episodes",
        type=int,
        nargs="+",
        default=None,
        help="只评测指定编号，如 --episodes 1 2 5；默认全部",
    )
    p.add_argument(
        "--max-jump",
        type=float,
        default=MAX_JUMP_RAD,
        help="相邻帧单关节跳变告警阈值（rad）",
    )
    return p.parse_args()


def list_episodes(src: Path, only: set[int] | None) -> list[dict]:
    eps: list[dict] = []
    for csv_path in sorted(src.glob("data_*.csv")):
        m = re.match(r"data_(\d+)\.csv$", csv_path.name)
        if not m:
            continue
        idx = int(m.group(1))
        if only is not None and idx not in only:
            continue
        eps.append(
            {
                "index": idx,
                "csv": csv_path,
                "meta": src / f"data_{idx:03d}_metadata.json",
                "mkv": src / f"{idx}.mkv",
            }
        )
    return eps


def load_episode(
    csv_path: Path,
) -> tuple[np.ndarray, np.ndarray, np.ndarray, np.ndarray, str]:
    with open(csv_path, encoding="utf-8-sig") as f:
        rows = list(csv.DictReader(f))
    if not rows:
        raise ValueError(f"空 CSV: {csv_path}")
    for c in LEFT_JOINTS + RIGHT_JOINTS + ["elapsed_s", "dt_s"]:
        if c not in rows[0]:
            raise KeyError(f"{csv_path.name} 缺少列 {c}")
    elapsed = np.array([float(r["elapsed_s"]) for r in rows], dtype=np.float64)
    dt = np.array([float(r["dt_s"]) for r in rows], dtype=np.float64)
    left = np.array([[float(r[c]) for c in LEFT_JOINTS] for r in rows], dtype=np.float64)
    right = np.array([[float(r[c]) for c in RIGHT_JOINTS] for r in rows], dtype=np.float64)
    task = str(rows[0].get("task") or "")
    return elapsed, dt, left, right, task


def classify_side(left: np.ndarray, right: np.ndarray) -> tuple[str, float, float]:
    left_range = float(np.ptp(left, axis=0).sum())
    right_range = float(np.ptp(right, axis=0).sum())
    if right_range < 0.05 and left_range < 0.05:
        side = "none"
    elif right_range > left_range * 5:
        side = "right"
    elif left_range > right_range * 5:
        side = "left"
    else:
        side = "both"
    return side, left_range, right_range


def find_stuck_joints(arm: np.ndarray, labels: list[str]) -> list[str]:
    if len(arm) < 2:
        return []
    deltas = np.abs(np.diff(arm, axis=0))
    stuck: list[str] = []
    for j, name in enumerate(labels):
        ratio = float(np.mean(deltas[:, j] < 1e-6))
        if ratio >= STUCK_RATIO and float(np.ptp(arm[:, j])) < 0.02:
            stuck.append(name)
    return stuck


def score_episode(rep: EpisodeReport) -> float:
    score = 100.0
    for issue in rep.issues:
        if issue.startswith("CRITICAL"):
            score -= 30
        elif issue.startswith("WARN"):
            score -= 10
        else:
            score -= 5
    return float(max(0.0, min(100.0, score)))


def analyze_one(ep: dict, max_jump: float) -> tuple[EpisodeReport, dict]:
    idx = ep["index"]
    csv_path: Path = ep["csv"]
    rep = EpisodeReport(
        index=idx,
        csv=str(csv_path),
        has_mkv=ep["mkv"].exists(),
        has_meta=ep["meta"].exists(),
    )
    arrays: dict = {}

    if not rep.has_meta:
        rep.issues.append("WARN: 缺少 metadata.json")
    if not rep.has_mkv:
        rep.issues.append("CRITICAL: 缺少视频 mkv")

    try:
        elapsed, dt, left, right, task = load_episode(csv_path)
    except Exception as exc:  # noqa: BLE001
        rep.issues.append(f"CRITICAL: 读 CSV 失败: {exc}")
        rep.score = score_episode(rep)
        return rep, arrays

    rep.task = task
    rep.n_rows = int(len(elapsed))
    rep.duration_s = float(elapsed[-1] - elapsed[0]) if len(elapsed) > 1 else 0.0
    positive_dt = dt[1:] if len(dt) > 1 else dt
    positive_dt = positive_dt[positive_dt > 0]
    rep.mean_hz = float(1.0 / np.mean(positive_dt)) if len(positive_dt) else 0.0
    rep.negative_dt = int(np.sum(dt[1:] < 0)) if len(dt) > 1 else 0
    rep.nan_count = int(np.isnan(left).sum() + np.isnan(right).sum())

    side, l_r, r_r = classify_side(left, right)
    rep.side = side
    rep.left_range = l_r
    rep.right_range = r_r

    active = right if side.startswith("right") or (side == "both" and r_r >= l_r) else left
    active_name = "right" if active is right else "left"
    d_active = np.abs(np.diff(active, axis=0)) if len(active) > 1 else np.zeros((0, 7))
    if len(d_active):
        rep.max_jump_rad = float(d_active.max())
        rep.jump_count = int(np.sum(d_active > max_jump))
    rep.stuck_joints = [
        f"{active_name}_{j}" for j in find_stuck_joints(active, JOINT_LABELS)
    ]

    if rep.n_rows < 50:
        rep.issues.append("CRITICAL: 帧数过少 (<50)")
    if rep.duration_s < 1.0:
        rep.issues.append("CRITICAL: 时长过短 (<1s)")
    if abs(rep.mean_hz - TARGET_HZ) > HZ_TOL:
        rep.issues.append(f"WARN: 采样率异常 mean_hz={rep.mean_hz:.1f} (期望~{TARGET_HZ})")
    if rep.negative_dt:
        rep.issues.append(f"WARN: 存在负 dt x{rep.negative_dt}")
    if rep.nan_count:
        rep.issues.append(f"CRITICAL: 存在 NaN x{rep.nan_count}")
    if rep.jump_count:
        rep.issues.append(
            f"WARN: 大跳变 {rep.jump_count} 次 (max={rep.max_jump_rad:.3f} rad)"
        )
    if side == "none":
        rep.issues.append("CRITICAL: 双臂几乎无运动")
    elif max(l_r, r_r) < MIN_ACTIVE_RANGE:
        rep.issues.append(
            f"WARN: 主臂总行程偏小 ({max(l_r, r_r):.3f} < {MIN_ACTIVE_RANGE})"
        )
    if rep.stuck_joints:
        rep.issues.append(f"INFO: 疑似卡死关节 {rep.stuck_joints}")

    rep.score = score_episode(rep)
    arrays = {"elapsed": elapsed, "left": left, "right": right}
    return rep, arrays


def plot_trajectory(
    elapsed: np.ndarray,
    left: np.ndarray,
    right: np.ndarray,
    rep: EpisodeReport,
    out_path: Path,
) -> None:
    import matplotlib.pyplot as plt

    fig, axes = plt.subplots(2, 1, figsize=(12, 7), sharex=True)
    for ax, data, title in (
        (axes[0], left, "Left arm (relative_rad)"),
        (axes[1], right, "Right arm (relative_rad)"),
    ):
        for j in range(7):
            ax.plot(elapsed, data[:, j], label=JOINT_LABELS[j], linewidth=1.2)
        ax.set_ylabel("rad")
        ax.set_title(title)
        ax.grid(True, alpha=0.3)
        ax.legend(ncol=7, fontsize=8, loc="upper right")
    axes[1].set_xlabel("time (s)")
    # 标题避免中文（默认字体缺 CJK 字形）
    task_ascii = (rep.task or "-").encode("ascii", "replace").decode("ascii")
    fig.suptitle(
        f"Episode {rep.index:03d} | side={rep.side} | "
        f"score={rep.score:.0f} | task={task_ascii}",
        fontsize=12,
    )
    fig.tight_layout()
    out_path.parent.mkdir(parents=True, exist_ok=True)
    fig.savefig(out_path, dpi=120)
    plt.close(fig)


def plot_summary(reports: list[EpisodeReport], out_path: Path) -> None:
    import matplotlib.pyplot as plt

    ids = [r.index for r in reports]
    scores = [r.score for r in reports]
    durations = [r.duration_s for r in reports]
    left_r = [r.left_range for r in reports]
    right_r = [r.right_range for r in reports]

    fig, axes = plt.subplots(3, 1, figsize=(12, 9), sharex=True)
    colors = ["#2ca02c" if s >= 80 else "#ff7f0e" if s >= 50 else "#d62728" for s in scores]
    axes[0].bar(ids, scores, color=colors)
    axes[0].axhline(80, color="gray", linestyle="--", linewidth=1)
    axes[0].set_ylabel("quality score")
    axes[0].set_ylim(0, 105)
    axes[0].set_title("Episode quality score (green>=80, orange>=50, red<50)")
    axes[0].grid(True, axis="y", alpha=0.3)

    axes[1].bar(ids, durations, color="#1f77b4")
    axes[1].set_ylabel("duration (s)")
    axes[1].set_title("Episode duration")
    axes[1].grid(True, axis="y", alpha=0.3)

    x = np.arange(len(ids))
    w = 0.35
    axes[2].bar(x - w / 2, left_r, width=w, label="left range sum", color="#9467bd")
    axes[2].bar(x + w / 2, right_r, width=w, label="right range sum", color="#8c564b")
    axes[2].set_xticks(x)
    axes[2].set_xticklabels([str(i) for i in ids])
    axes[2].set_xlabel("episode id")
    axes[2].set_ylabel("sum of joint ranges (rad)")
    axes[2].set_title("Left vs right motion range")
    axes[2].legend()
    axes[2].grid(True, axis="y", alpha=0.3)

    fig.tight_layout()
    out_path.parent.mkdir(parents=True, exist_ok=True)
    fig.savefig(out_path, dpi=120)
    plt.close(fig)


def main() -> None:
    args = parse_args()
    src: Path = args.src
    out: Path = args.out
    if not src.exists():
        raise SystemExit(f"数据目录不存在: {src}")

    only = set(args.episodes) if args.episodes else None
    episodes = list_episodes(src, only)
    if not episodes:
        raise SystemExit(f"未找到 data_*.csv: {src}")

    out.mkdir(parents=True, exist_ok=True)
    reports: list[EpisodeReport] = []

    print(f"=== pot14 数据质量评测 ===\n源: {src}\n输出: {out}\n")
    for ep in episodes:
        rep, arrays = analyze_one(ep, max_jump=args.max_jump)
        reports.append(rep)
        status = "OK" if rep.score >= 80 else "WARN" if rep.score >= 50 else "BAD"
        print(
            f"[{status}] ep={rep.index:03d} score={rep.score:5.1f} "
            f"rows={rep.n_rows:5d} dur={rep.duration_s:6.1f}s "
            f"hz={rep.mean_hz:5.1f} side={rep.side:5s} "
            f"L={rep.left_range:5.2f} R={rep.right_range:5.2f}"
        )
        for issue in rep.issues:
            print(f"         - {issue}")
        if arrays:
            plot_trajectory(
                arrays["elapsed"],
                arrays["left"],
                arrays["right"],
                rep,
                out / f"traj_{rep.index:03d}.png",
            )

    plot_summary(reports, out / "summary.png")
    report_path = out / "report.json"
    payload = {
        "src": str(src),
        "n_episodes": len(reports),
        "mean_score": float(np.mean([r.score for r in reports])) if reports else 0.0,
        "episodes": [asdict(r) for r in reports],
    }
    report_path.write_text(json.dumps(payload, ensure_ascii=False, indent=2), encoding="utf-8")

    print("\n=== 完成 ===")
    print(f"平均分: {payload['mean_score']:.1f}")
    print(f"总览图: {out / 'summary.png'}")
    print(f"轨迹图: {out / 'traj_XXX.png'}")
    print(f"报告:   {report_path}")


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        sys.exit(130)
