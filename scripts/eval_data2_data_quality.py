#!/usr/bin/env python3
"""评测 data_2 原始数据质量，并按 episode 画关节轨迹图。

输出:
  logs/data_quality_data2/
    summary.json
    ep_XXX_arm_hand.png   # 每条 episode 一张图（臂+手）
"""

from __future__ import annotations

import argparse
import csv
import json
from pathlib import Path

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt
import numpy as np

ROOT = Path(__file__).resolve().parent.parent
DEFAULT_SRC = ROOT / "data" / "raw" / "data_2"
DEFAULT_OUT = ROOT / "logs" / "data_quality_data2"

LEFT = [f"p{i}_left_joint_{i+1}_relative_rad" for i in range(7)]
RIGHT = [f"p{i+7}_right_joint_{i+1}_relative_rad" for i in range(7)]
HAND = [f"pot{i}_hand_joint_{i}_relative_rad" for i in range(1, 5)]


def _load(path: Path, cols: list[str]) -> tuple[np.ndarray, np.ndarray]:
    with open(path, encoding="utf-8-sig") as f:
        rows = list(csv.DictReader(f))
    t = np.array([float(r["elapsed_s"]) for r in rows], dtype=np.float64)
    x = np.array([[float(r[c]) for c in cols] for r in rows], dtype=np.float64)
    return t, x


def main() -> int:
    p = argparse.ArgumentParser()
    p.add_argument("--src", type=Path, default=DEFAULT_SRC)
    p.add_argument("--out", type=Path, default=DEFAULT_OUT)
    p.add_argument("--limit", type=int, default=0)
    args = p.parse_args()

    args.out.mkdir(parents=True, exist_ok=True)
    arm_dir = args.src / "arm"
    palm_dir = args.src / "palm"
    video_dir = args.src / "video"

    summaries = []
    csvs = sorted(arm_dir.glob("data_*.csv"))
    if args.limit > 0:
        csvs = csvs[: args.limit]

    for arm_csv in csvs:
        idx = int(arm_csv.stem.split("_")[1])
        palm_csv = palm_dir / f"data_{idx:03d}.csv"
        video = video_dir / f"{idx}.mp4"
        if not palm_csv.exists():
            print(f"[跳过] ep{idx:03d} 无 palm")
            continue

        t_arm, left = _load(arm_csv, LEFT)
        _, right = _load(arm_csv, RIGHT)
        t_hand, hand = _load(palm_csv, HAND)
        l_mot = float(np.abs(np.diff(left, axis=0)).sum()) if len(left) > 1 else 0.0
        r_mot = float(np.abs(np.diff(right, axis=0)).sum()) if len(right) > 1 else 0.0
        h_mot = float(np.abs(np.diff(hand, axis=0)).sum()) if len(hand) > 1 else 0.0
        side = "right" if r_mot >= l_mot else "left"

        fig, axes = plt.subplots(3, 1, figsize=(12, 10), sharex=False)
        for j in range(7):
            axes[0].plot(t_arm, left[:, j], label=f"L{j+1}", alpha=0.8)
        axes[0].set_title(f"ep{idx:03d} left arm (motion={l_mot:.2f})")
        axes[0].legend(ncol=7, fontsize=7)
        axes[0].grid(True, alpha=0.3)

        for j in range(7):
            axes[1].plot(t_arm, right[:, j], label=f"R{j+1}", alpha=0.8)
        axes[1].set_title(f"right arm (motion={r_mot:.2f}) active={side}")
        axes[1].legend(ncol=7, fontsize=7)
        axes[1].grid(True, alpha=0.3)

        for j in range(4):
            axes[2].plot(t_hand, hand[:, j], label=f"H{j+1}", alpha=0.8)
        axes[2].set_title(f"hand (motion={h_mot:.2f})")
        axes[2].legend(ncol=4, fontsize=8)
        axes[2].set_xlabel("elapsed_s")
        axes[2].grid(True, alpha=0.3)

        fig.tight_layout()
        plot_path = args.out / f"ep_{idx:03d}_arm_hand.png"
        fig.savefig(plot_path, dpi=120)
        plt.close(fig)

        item = {
            "episode": idx,
            "arm_rows": int(len(t_arm)),
            "palm_rows": int(len(t_hand)),
            "arm_duration_s": float(t_arm[-1]) if len(t_arm) else 0.0,
            "palm_duration_s": float(t_hand[-1]) if len(t_hand) else 0.0,
            "left_motion": l_mot,
            "right_motion": r_mot,
            "hand_motion": h_mot,
            "active_side": side,
            "video_exists": video.exists(),
            "plot": str(plot_path),
        }
        summaries.append(item)
        print(
            f"ep{idx:03d}: side={side} L={l_mot:.1f} R={r_mot:.1f} H={h_mot:.1f} "
            f"arm={item['arm_rows']} palm={item['palm_rows']} video={video.exists()}"
        )

    summary = {
        "n_episodes": len(summaries),
        "active_side_counts": {
            "left": sum(1 for s in summaries if s["active_side"] == "left"),
            "right": sum(1 for s in summaries if s["active_side"] == "right"),
        },
        "episodes": summaries,
    }
    out_json = args.out / "summary.json"
    out_json.write_text(json.dumps(summary, ensure_ascii=False, indent=2), encoding="utf-8")
    print(f"汇总: {out_json}")
    print(f"图目录: {args.out} （每 episode 一张）")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
