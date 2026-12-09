#!/usr/bin/env python3
"""将 data_2 自采数据 (arm CSV + palm CSV + 三路拼接 MP4) 转为 LeRobot v3.0。

data_2 相对 pot14 的差异（实测）:
  - arm/: 14 路电位器，约 50Hz（左 7 + 右 7）
  - palm/: 4 路机械手，约 10Hz
  - video/: 1920x1080 @60fps 三路拼接 MP4（上=俯视，下左/下右）
    → 转换时 crop 为 observation.images.top/left/right 三路独立视频输入 VLA
  - 语言标签: 默认全部为「拿水杯」（--task-label）
  - 27 条 episode 中活动臂几乎全是右臂 → 默认强制右臂 7 维 + 手 4 维 = 11 维

对齐策略:
  - 以 arm 时间轴为主，手部取 palm 最近邻时刻
  - 输出统一 fps（默认 30）
  - 动作 = 下一帧状态（模仿学习标准写法）

用法:
  conda activate lingbotvla
  python scripts/convert_data2_to_lerobot.py --dry-run
  python scripts/convert_data2_to_lerobot.py --limit 1 --overwrite
  python scripts/convert_data2_to_lerobot.py --overwrite
"""

from __future__ import annotations

import argparse
import csv
import json
import re
import shutil
import sys
from collections import Counter
from pathlib import Path

import cv2
import numpy as np

ROOT = Path(__file__).resolve().parent.parent
DEFAULT_SRC = ROOT / "data" / "raw" / "data_2"
DEFAULT_OUT = ROOT / "data" / "processed" / "data2_right_arm_hand"

DEFAULT_TOP_RATIO = 0.5
DEFAULT_FPS = 30
IMAGE_HW = (240, 320)  # H, W
DEFAULT_TASK_LABEL = "拿水杯"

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
HAND_JOINTS = [
    "pot1_hand_joint_1_relative_rad",
    "pot2_hand_joint_2_relative_rad",
    "pot3_hand_joint_3_relative_rad",
    "pot4_hand_joint_4_relative_rad",
]

JOINT_NAMES = [
    "joint_1.pos",
    "joint_2.pos",
    "joint_3.pos",
    "joint_4.pos",
    "joint_5.pos",
    "joint_6.pos",
    "joint_7.pos",
    "hand_1.pos",
    "hand_2.pos",
    "hand_3.pos",
    "hand_4.pos",
]
STATE_DIM = len(JOINT_NAMES)  # 11


def parse_args() -> argparse.Namespace:
    p = argparse.ArgumentParser(description="Convert data_2 arm+palm+mp4 to LeRobot v3")
    p.add_argument("--src", type=Path, default=DEFAULT_SRC)
    p.add_argument("--out", type=Path, default=DEFAULT_OUT)
    p.add_argument("--repo-id", default="local/data2_right_arm_hand")
    p.add_argument("--fps", type=int, default=DEFAULT_FPS)
    p.add_argument("--top-ratio", type=float, default=DEFAULT_TOP_RATIO)
    p.add_argument("--limit", type=int, default=0, help="只转换前 N 条，0=全部")
    p.add_argument(
        "--exclude-episodes",
        type=int,
        nargs="*",
        default=None,
        help="不转换的 episode 编号，如 7 11 26",
    )
    p.add_argument(
        "--exclude-file",
        type=Path,
        default=None,
        help="JSON 剔除名单（含 exclude_episodes 字段），默认可读 data/raw/data_2/episode_filter.json",
    )
    p.add_argument("--dry-run", action="store_true")
    p.add_argument(
        "--force-side",
        choices=["auto", "left", "right"],
        default="right",
        help="活动臂选择；data_2 实测几乎全右臂，默认 right",
    )
    p.add_argument("--overwrite", action="store_true")
    p.add_argument(
        "--task-label",
        default=DEFAULT_TASK_LABEL,
        help="写入 LeRobot 的语言任务标签（默认：拿水杯）",
    )
    return p.parse_args()


def list_episodes(src: Path) -> list[dict]:
    arm_dir = src / "arm"
    palm_dir = src / "palm"
    video_dir = src / "video"
    eps: list[dict] = []
    for csv_path in sorted(arm_dir.glob("data_*.csv")):
        m = re.match(r"data_(\d+)\.csv$", csv_path.name)
        if not m:
            continue
        idx = int(m.group(1))
        arm_meta = arm_dir / f"data_{idx:03d}_metadata.json"
        palm_csv = palm_dir / f"data_{idx:03d}.csv"
        palm_meta = palm_dir / f"data_{idx:03d}_metadata.json"
        # 优先 mp4，兼容旧 mkv 命名
        video = video_dir / f"{idx}.mp4"
        if not video.exists():
            video = video_dir / f"{idx}.mkv"
        missing = [
            name
            for name, path in [
                ("arm_meta", arm_meta),
                ("palm_csv", palm_csv),
                ("palm_meta", palm_meta),
                ("video", video),
            ]
            if not path.exists()
        ]
        if missing:
            print(f"[跳过] ep{idx:03d} 缺文件: {', '.join(missing)}")
            continue
        eps.append(
            {
                "index": idx,
                "arm_csv": csv_path,
                "arm_meta": arm_meta,
                "palm_csv": palm_csv,
                "palm_meta": palm_meta,
                "video": video,
            }
        )
    return eps


def _read_csv_rows(path: Path) -> list[dict[str, str]]:
    with open(path, encoding="utf-8-sig") as f:
        return list(csv.DictReader(f))


def load_arm_joints(csv_path: Path) -> tuple[np.ndarray, np.ndarray, np.ndarray]:
    rows = _read_csv_rows(csv_path)
    if not rows:
        raise ValueError(f"空 arm CSV: {csv_path}")
    cols = list(rows[0].keys())
    for c in LEFT_JOINTS + RIGHT_JOINTS:
        if c not in cols:
            raise KeyError(f"{csv_path.name} 缺少列 {c}")
    elapsed = np.array([float(r["elapsed_s"]) for r in rows], dtype=np.float64)
    left = np.array([[float(r[c]) for c in LEFT_JOINTS] for r in rows], dtype=np.float32)
    right = np.array([[float(r[c]) for c in RIGHT_JOINTS] for r in rows], dtype=np.float32)
    return elapsed, left, right


def load_hand_joints(csv_path: Path) -> tuple[np.ndarray, np.ndarray]:
    rows = _read_csv_rows(csv_path)
    if not rows:
        raise ValueError(f"空 palm CSV: {csv_path}")
    cols = list(rows[0].keys())
    for c in HAND_JOINTS:
        if c not in cols:
            raise KeyError(f"{csv_path.name} 缺少列 {c}")
    elapsed = np.array([float(r["elapsed_s"]) for r in rows], dtype=np.float64)
    hand = np.array([[float(r[c]) for c in HAND_JOINTS] for r in rows], dtype=np.float32)
    return elapsed, hand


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


def select_arm(
    left: np.ndarray,
    right: np.ndarray,
    force_side: str,
) -> tuple[np.ndarray, str, float, float]:
    detected, l_r, r_r = classify_side(left, right)
    if force_side == "left":
        return left, "left", l_r, r_r
    if force_side == "right":
        return right, "right", l_r, r_r
    if detected == "left":
        return left, "left", l_r, r_r
    if detected == "right":
        return right, "right", l_r, r_r
    if detected == "both":
        if r_r >= l_r:
            return right, "right(both)", l_r, r_r
        return left, "left(both)", l_r, r_r
    return right, "right(fallback)", l_r, r_r


def crop_views(frame: np.ndarray, top_ratio: float) -> dict[str, np.ndarray]:
    h, w = frame.shape[:2]
    y_split = int(h * top_ratio)
    x_mid = w // 2
    top = frame[0:y_split, :]
    left = frame[y_split:h, 0:x_mid]
    right = frame[y_split:h, x_mid:w]
    return {"top": top, "left": left, "right": right}


def resize_bgr(img: np.ndarray, hw: tuple[int, int] = IMAGE_HW) -> np.ndarray:
    out_h, out_w = hw
    return cv2.resize(img, (out_w, out_h), interpolation=cv2.INTER_AREA)


def build_features(hw: tuple[int, int] = IMAGE_HW) -> dict:
    h, w = hw
    img = {
        "dtype": "video",
        "shape": (h, w, 3),
        "names": ["height", "width", "channels"],
    }
    return {
        "observation.state": {
            "dtype": "float32",
            "shape": (STATE_DIM,),
            "names": JOINT_NAMES,
        },
        "action": {
            "dtype": "float32",
            "shape": (STATE_DIM,),
            "names": JOINT_NAMES,
        },
        "observation.images.top": dict(img),
        "observation.images.left": dict(img),
        "observation.images.right": dict(img),
    }


def nearest_index(times: np.ndarray, t: float) -> int:
    if len(times) == 0:
        return 0
    idx = int(np.searchsorted(times, t))
    if idx <= 0:
        return 0
    if idx >= len(times):
        return len(times) - 1
    if abs(times[idx] - t) < abs(times[idx - 1] - t):
        return idx
    return idx - 1


def convert_one_episode(
    dataset,
    ep: dict,
    *,
    fps: int,
    top_ratio: float,
    force_side: str,
    task_label: str,
) -> dict:
    arm_meta = json.loads(ep["arm_meta"].read_text(encoding="utf-8"))
    palm_meta = json.loads(ep["palm_meta"].read_text(encoding="utf-8"))
    arm_elapsed, left, right = load_arm_joints(ep["arm_csv"])
    palm_elapsed, hand = load_hand_joints(ep["palm_csv"])
    arm_joints, side_used, l_range, r_range = select_arm(left, right, force_side)

    # 在 arm 时间轴上拼接手部 → (T, 11)
    hand_on_arm = np.zeros((len(arm_elapsed), 4), dtype=np.float32)
    for i, t in enumerate(arm_elapsed):
        hand_on_arm[i] = hand[nearest_index(palm_elapsed, float(t))]
    joints = np.concatenate([arm_joints, hand_on_arm], axis=1)

    cap = cv2.VideoCapture(str(ep["video"]))
    if not cap.isOpened():
        raise RuntimeError(f"无法打开视频: {ep['video']}")
    n_vid = int(cap.get(cv2.CAP_PROP_FRAME_COUNT))
    vid_fps = float(cap.get(cv2.CAP_PROP_FPS) or 60.0)
    duration = float(arm_elapsed[-1]) if len(arm_elapsed) else 0.0
    if duration <= 0:
        duration = max(0.0, (n_vid - 1) / vid_fps)

    n_out = max(1, int(duration * fps) + 1)
    task = task_label.strip() or DEFAULT_TASK_LABEL
    task_text = f"完成任务：{task}"

    needed_vid_idx: list[int] = []
    csv_idx_list: list[int] = []
    for i in range(n_out):
        t = i / fps
        csv_idx_list.append(nearest_index(arm_elapsed, t))
        needed_vid_idx.append(int(np.clip(round(t * vid_fps), 0, max(0, n_vid - 1))))

    frames_cache: dict[int, np.ndarray] = {}
    unique_needed = sorted(set(needed_vid_idx))
    u_set = set(unique_needed)
    cur = 0
    ok, frame = cap.read()
    while ok and cur <= unique_needed[-1]:
        if cur in u_set:
            frames_cache[cur] = frame
        cur += 1
        ok, frame = cap.read()
    cap.release()

    for i in range(n_out):
        j = csv_idx_list[i]
        state = joints[j]
        action = joints[min(j + 1, len(joints) - 1)]
        vidx = needed_vid_idx[i]
        if vidx not in frames_cache:
            nearest = (
                min(frames_cache.keys(), key=lambda k: abs(k - vidx)) if frames_cache else None
            )
            if nearest is None:
                raise RuntimeError(f"视频无可用帧: {ep['video']}")
            raw = frames_cache[nearest]
        else:
            raw = frames_cache[vidx]
        views = crop_views(raw, top_ratio)
        dataset.add_frame(
            {
                "observation.state": state.astype(np.float32),
                "action": action.astype(np.float32),
                "observation.images.top": resize_bgr(views["top"]),
                "observation.images.left": resize_bgr(views["left"]),
                "observation.images.right": resize_bgr(views["right"]),
                "task": task_text,
            }
        )

    dataset.save_episode()
    hand_range = float(np.ptp(hand, axis=0).sum())
    return {
        "episode_index": ep["index"],
        "task": task,
        "task_text": task_text,
        "side_used": side_used,
        "left_range": l_range,
        "right_range": r_range,
        "hand_range": hand_range,
        "arm_rows": int(len(arm_joints)),
        "palm_rows": int(len(hand)),
        "out_frames": n_out,
        "video_frames": n_vid,
        "video_fps": vid_fps,
        "state_dim": STATE_DIM,
        "video_path": str(ep["video"]),
    }


def _load_exclude_set(args: argparse.Namespace) -> set[int]:
    excluded: set[int] = set()
    if args.exclude_episodes:
        excluded.update(args.exclude_episodes)
    exclude_file = args.exclude_file
    if exclude_file is None:
        default_filter = args.src / "episode_filter.json"
        if default_filter.exists():
            exclude_file = default_filter
    if exclude_file is not None and exclude_file.exists():
        payload = json.loads(exclude_file.read_text(encoding="utf-8"))
        excluded.update(int(x) for x in payload.get("exclude_episodes", []))
    return excluded


def main() -> int:
    args = parse_args()
    eps = list_episodes(args.src)
    if not eps:
        print(f"未找到 episode: {args.src}")
        return 1
    excluded = _load_exclude_set(args)
    if excluded:
        before = len(eps)
        eps = [ep for ep in eps if ep["index"] not in excluded]
        print(f"已剔除 episode {sorted(excluded)} → 剩余 {len(eps)}/{before} 条")
    if args.limit > 0:
        eps = eps[: args.limit]

    report = []
    print(f"发现 {len(list_episodes(args.src))} 条，本次处理 {len(eps)} 条")
    print(f"语言任务标签: {args.task_label!r} → 完成任务：{args.task_label}")
    print("相机: 拼接 MP4 裁剪为 top / left / right 三路写入 LeRobot")
    print(f"{'ep':>3} {'side':<14} {'L':>8} {'R':>8} {'Hand':>8} task")
    for ep in eps:
        arm_elapsed, left, right = load_arm_joints(ep["arm_csv"])
        palm_elapsed, hand = load_hand_joints(ep["palm_csv"])
        arm_meta = json.loads(ep["arm_meta"].read_text(encoding="utf-8"))
        joints, side, l_r, r_r = select_arm(left, right, args.force_side)
        h_r = float(np.ptp(hand, axis=0).sum())
        print(
            f"{ep['index']:3d} {side:<14} {l_r:8.4f} {r_r:8.4f} {h_r:8.4f} "
            f"{arm_meta.get('task')}"
        )
        report.append(
            {
                "episode_index": ep["index"],
                "detected_or_forced_side": side,
                "left_range": l_r,
                "right_range": r_r,
                "hand_range": h_r,
                "task": arm_meta.get("task"),
                "arm_rows": len(joints),
                "palm_rows": len(hand),
                "arm_duration_s": float(arm_elapsed[-1]) if len(arm_elapsed) else 0.0,
                "palm_duration_s": float(palm_elapsed[-1]) if len(palm_elapsed) else 0.0,
            }
        )

    sides = Counter(r["detected_or_forced_side"].split("(")[0] for r in report)
    print("侧别统计:", dict(sides))
    print(f"状态/动作维度: {STATE_DIM} = 臂7 + 手4")

    report_path = args.out.parent / "data2_arm_hand_side_report.json"
    args.out.parent.mkdir(parents=True, exist_ok=True)
    report_path.write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
    print(f"侧别报告: {report_path}")

    if args.dry_run:
        print("dry-run 结束，未写入 LeRobot 数据集")
        return 0

    if args.out.exists():
        if not args.overwrite:
            print(f"输出已存在: {args.out} （加 --overwrite 可重建）")
            return 1
        shutil.rmtree(args.out)

    from lerobot.datasets.lerobot_dataset import LeRobotDataset

    dataset = LeRobotDataset.create(
        repo_id=args.repo_id,
        fps=args.fps,
        features=build_features(IMAGE_HW),
        root=args.out,
        robot_type="data2_right_arm_hand",
        use_videos=True,
        image_writer_threads=4,
        image_writer_processes=0,
    )

    convert_report = []
    for ep in eps:
        print(f"\n=== 转换 episode {ep['index']} ===", flush=True)
        info = convert_one_episode(
            dataset,
            ep,
            fps=args.fps,
            top_ratio=args.top_ratio,
            force_side=args.force_side,
            task_label=args.task_label,
        )
        convert_report.append(info)
        print(
            f"完成 ep{info['episode_index']}: side={info['side_used']} "
            f"frames={info['out_frames']} hand_range={info['hand_range']:.3f} "
            f"task={info['task']}",
            flush=True,
        )

    dataset.finalize()
    out_report = args.out / "conversion_report.json"
    out_report.write_text(json.dumps(convert_report, ensure_ascii=False, indent=2), encoding="utf-8")
    print(f"\n转换完成: {args.out}")
    print(f"报告: {out_report}")
    print("下一步:")
    print("  python scripts/compute_norm.py --preset data2")
    print("  python scripts/train.py --preset data2 --gpu 0")
    return 0


if __name__ == "__main__":
    sys.exit(main())
