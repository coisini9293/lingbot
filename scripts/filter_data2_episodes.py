#!/usr/bin/env python3
"""根据 data_2 原始 CSV 质量规则，生成训练用 episode 剔除名单。

输出默认: data/raw/data_2/episode_filter.json

规则（保守，面向「右臂+手」拿取任务）:
  - 左臂主导（与右臂训练不一致）→ 剔除
  - 臂/手时长差 > 15s → 剔除
  - 臂录制 < 35s 或 右臂运动量过低 → 剔除
  - 手部总运动量过低 → 剔除
  - 手部长时间静止、只在末尾动一下 → 剔除

用法:
  python scripts/filter_data2_episodes.py
  python scripts/filter_data2_episodes.py --write-default
"""

from __future__ import annotations

import argparse
import csv
import json
from pathlib import Path

import numpy as np

ROOT = Path(__file__).resolve().parent.parent
DEFAULT_SRC = ROOT / "data/raw/data_2"
DEFAULT_OUT = DEFAULT_SRC / "episode_filter.json"

LEFT = [f"p{i}_left_joint_{i+1}_relative_rad" for i in range(7)]
RIGHT = [f"p{i+7}_right_joint_{i+1}_relative_rad" for i in range(7)]
HAND = [f"pot{i}_hand_joint_{i}_relative_rad" for i in range(1, 5)]


def _load(path: Path, cols: list[str]) -> tuple[np.ndarray, np.ndarray]:
    with open(path, encoding="utf-8-sig") as f:
        rows = list(csv.DictReader(f))
    t = np.array([float(r["elapsed_s"]) for r in rows], dtype=np.float64)
    x = np.array([[float(r[c]) for c in cols] for r in rows], dtype=np.float64)
    return t, x


def _motion(x: np.ndarray) -> float:
    if len(x) < 2:
        return 0.0
    return float(np.abs(np.diff(x, axis=0)).sum())


def _hand_late_only(hand: np.ndarray) -> bool:
    if len(hand) < 4:
        return True
    v = np.abs(np.diff(hand, axis=0)).sum(axis=1)
    if v.sum() <= 1e-9:
        return True
    mid = len(v) // 2
    return float(v[mid:].sum() / v.sum()) > 0.88 and float((v[:mid] < 0.002).mean()) > 0.85


def evaluate_episode(src: Path, episode: int) -> dict:
    arm_csv = src / "arm" / f"data_{episode:03d}.csv"
    palm_csv = src / "palm" / f"data_{episode:03d}.csv"
    video_mp4 = src / "video" / f"{episode}.mp4"
    video_mkv = src / "video" / f"{episode}.mkv"
    t_arm, left = _load(arm_csv, LEFT)
    _, right = _load(arm_csv, RIGHT)
    t_hand, hand = _load(palm_csv, HAND)

    l_mot = _motion(left)
    r_mot = _motion(right)
    h_mot = _motion(hand)
    side = "right" if r_mot >= l_mot else "left"
    arm_dur = float(t_arm[-1]) if len(t_arm) else 0.0
    palm_dur = float(t_hand[-1]) if len(t_hand) else 0.0
    dur_diff = abs(arm_dur - palm_dur)

    flags: list[str] = []
    if side == "left":
        flags.append("left_active")
    if dur_diff > 15.0:
        flags.append("arm_palm_desync")
    if arm_dur < 35.0:
        flags.append("short_arm")
    if r_mot < 26.0:
        flags.append("low_right_motion")
    if h_mot < 4.5:
        flags.append("low_hand_motion")
    if _hand_late_only(hand):
        flags.append("hand_motion_only_late")

    # 任一硬规则即剔除（宁可少训，也不掺垃圾示范）
    hard = {
        "left_active",
        "arm_palm_desync",
        "short_arm",
        "low_right_motion",
        "low_hand_motion",
    }
    exclude = any(f in hard for f in flags) or (
        "hand_motion_only_late" in flags and "low_hand_motion" in flags
    )

    return {
        "episode": episode,
        "exclude": exclude,
        "flags": flags,
        "active_side": side,
        "left_motion": l_mot,
        "right_motion": r_mot,
        "hand_motion": h_mot,
        "arm_duration_s": arm_dur,
        "palm_duration_s": palm_dur,
        "duration_diff_s": dur_diff,
        "video_exists": video_mp4.exists() or video_mkv.exists(),
    }


def build_filter(src: Path) -> dict:
    arm_dir = src / "arm"
    episodes = sorted(int(p.stem.split("_")[1]) for p in arm_dir.glob("data_*.csv"))
    items = [evaluate_episode(src, ep) for ep in episodes]
    excluded = [x["episode"] for x in items if x["exclude"]]
    kept = [x["episode"] for x in items if not x["exclude"]]
    return {
        "version": 1,
        "src": str(src),
        "n_total": len(items),
        "exclude_episodes": excluded,
        "keep_episodes": kept,
        "episodes": items,
        "note": (
            "训练前请用 convert_data2_to_lerobot.py --exclude-file 本文件。"
            "开环里 traj_id = episode-1。"
        ),
    }


def main() -> int:
    parser = argparse.ArgumentParser(description="生成 data_2 episode 剔除名单")
    parser.add_argument("--src", type=Path, default=DEFAULT_SRC)
    parser.add_argument("--out", type=Path, default=DEFAULT_OUT)
    parser.add_argument("--write-default", action="store_true", help="写入默认 JSON")
    args = parser.parse_args()

    data = build_filter(args.src)
    if args.write_default or True:
        args.out.parent.mkdir(parents=True, exist_ok=True)
        args.out.write_text(json.dumps(data, ensure_ascii=False, indent=2), encoding="utf-8")
        print(f"写入: {args.out}")
    print(f"总计 {data['n_total']} 条，保留 {len(data['keep_episodes'])}，剔除 {len(data['exclude_episodes'])}")
    print("剔除:", data["exclude_episodes"])
    print("保留:", data["keep_episodes"])
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
