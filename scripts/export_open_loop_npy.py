#!/usr/bin/env python3
"""Export a processed data2 trajectory as open-loop replay actions.npy + meta.json.

Matches the Windows local_client/replay_samples/full_grab layout:
  actions.npy  float32 [N, 11]  (right arm 7 + hand 4, relative_rad)
  meta.json    provenance for the sample

Source of truth: LeRobot processed parquet under data/processed/data2_right_arm_hand/
(same actions written by convert_data2_to_lerobot.py). No GPU required.

Examples:
  python scripts/export_open_loop_npy.py --traj-id 4
  python scripts/export_open_loop_npy.py --raw-episode 13
  python scripts/export_open_loop_npy.py --raw-episode 18 --out-name full_grab
"""

from __future__ import annotations

import argparse
import json
from pathlib import Path

import numpy as np
import pyarrow.parquet as pq

ROOT = Path(__file__).resolve().parent.parent
DEFAULT_DATA = ROOT / "data/processed/data2_right_arm_hand"
DEFAULT_OUT_ROOT = ROOT / "local_client/replay_samples"

ACTION_NAMES = [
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


def _load_conversion_map(data_path: Path) -> list[dict]:
    report = data_path / "conversion_report.json"
    if not report.exists():
        return []
    return json.loads(report.read_text(encoding="utf-8"))


def _traj_id_for_raw(conversion: list[dict], raw_episode: int) -> int:
    for i, item in enumerate(conversion):
        if int(item["episode_index"]) == int(raw_episode):
            return i
    raise SystemExit(
        f"raw episode {raw_episode} not in conversion_report.json "
        f"(kept={[x['episode_index'] for x in conversion]})"
    )


def export_one(
    data_path: Path,
    traj_id: int,
    out_dir: Path,
) -> dict:
    ep_meta = pq.read_table(
        data_path / "meta/episodes/chunk-000/file-000.parquet"
    ).to_pandas()
    rows = ep_meta[ep_meta["episode_index"] == traj_id]
    if rows.empty:
        raise SystemExit(f"traj_id={traj_id} not found in episode meta")
    row = rows.iloc[0]
    length = int(row["length"])
    tasks = row["tasks"]
    if hasattr(tasks, "tolist"):
        tasks = tasks.tolist()
    task_text = tasks[0] if isinstance(tasks, (list, tuple)) and tasks else str(tasks)

    info = json.loads((data_path / "meta/info.json").read_text(encoding="utf-8"))
    fps = float(info.get("fps", 30))

    data = pq.read_table(
        data_path / "data/chunk-000/file-000.parquet",
        columns=["episode_index", "action", "observation.state"],
    ).to_pandas()
    sub = data[data["episode_index"] == traj_id]
    if len(sub) != length:
        raise SystemExit(
            f"frame count mismatch traj={traj_id}: meta length={length}, parquet={len(sub)}"
        )
    actions = np.stack([np.asarray(x, dtype=np.float32) for x in sub["action"]])
    if actions.ndim != 2 or actions.shape[1] != 11:
        raise SystemExit(f"unexpected action shape {actions.shape}, want [N, 11]")

    conversion = _load_conversion_map(data_path)
    raw_ep = None
    conv_item = None
    if 0 <= traj_id < len(conversion):
        conv_item = conversion[traj_id]
        raw_ep = int(conv_item["episode_index"])

    out_dir.mkdir(parents=True, exist_ok=True)
    npy_path = out_dir / "actions.npy"
    np.save(npy_path, actions)

    meta = {
        "name": out_dir.name,
        "format": "open_loop_actions_v1",
        "actions_file": "actions.npy",
        "shape": list(actions.shape),
        "dtype": str(actions.dtype),
        "action_dim": 11,
        "action_names": ACTION_NAMES,
        "fps": fps,
        "n_frames": int(actions.shape[0]),
        "task": task_text,
        "traj_id": int(traj_id),
        "raw_episode": raw_ep,
        "dataset": str(data_path.resolve()),
        "source": "processed_parquet_action",
        "note": (
            "actions = LeRobot 'action' column (next-state relative_rad), "
            "right arm 7 + hand 4; same space as policy / convert_data2_to_lerobot"
        ),
    }
    if conv_item is not None:
        meta["conversion"] = {
            "out_frames": conv_item.get("out_frames"),
            "arm_rows": conv_item.get("arm_rows"),
            "palm_rows": conv_item.get("palm_rows"),
            "video_path": conv_item.get("video_path"),
            "side_used": conv_item.get("side_used"),
            "task_text": conv_item.get("task_text"),
        }

    meta_path = out_dir / "meta.json"
    meta_path.write_text(
        json.dumps(meta, ensure_ascii=False, indent=2) + "\n", encoding="utf-8"
    )
    return meta


def main() -> None:
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--data-path", type=Path, default=DEFAULT_DATA)
    g = p.add_mutually_exclusive_group(required=True)
    g.add_argument("--traj-id", type=int, help="Processed episode_index (0-based)")
    g.add_argument("--raw-episode", type=int, help="Raw data_2 episode number (e.g. 13)")
    p.add_argument(
        "--out-root",
        type=Path,
        default=DEFAULT_OUT_ROOT,
        help="Parent of the sample folder",
    )
    p.add_argument(
        "--out-name",
        type=str,
        default=None,
        help="Sample folder name under out-root (default: full_grab_ep{raw})",
    )
    args = p.parse_args()

    conversion = _load_conversion_map(args.data_path)
    if args.traj_id is not None:
        traj_id = int(args.traj_id)
        raw_ep = (
            int(conversion[traj_id]["episode_index"])
            if 0 <= traj_id < len(conversion)
            else None
        )
    else:
        raw_ep = int(args.raw_episode)
        traj_id = _traj_id_for_raw(conversion, raw_ep)

    out_name = args.out_name
    if not out_name:
        out_name = f"full_grab_ep{raw_ep}" if raw_ep is not None else f"traj_{traj_id}"

    out_dir = args.out_root / out_name
    meta = export_one(args.data_path, traj_id, out_dir)
    print(f"wrote {out_dir / 'actions.npy'} shape={meta['shape']}")
    print(f"wrote {out_dir / 'meta.json'}")
    print(json.dumps(meta, ensure_ascii=False, indent=2))


if __name__ == "__main__":
    main()
