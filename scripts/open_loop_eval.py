#!/usr/bin/env python3
"""开环评估包装器 — 支持 pot14 / data2 preset。

产物目录（默认 logs/open_loop_eval_<preset>/）:
  - traj_<id>.png   每条轨迹一张预测 vs 示范曲线
  - metrics.json    MSE/MAE 汇总

默认评估数据集中的全部轨迹（每条实验一张图）。
若只想评部分轨迹，可显式传入，例如: --traj-ids 0 1 2
"""

from __future__ import annotations

import argparse
import json
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from local_paths import (
    DATA2_DATASET_PATH,
    DATA2_NORM_STATS_FILE,
    LINGBOT_DIR,
    POT14_DATASET_PATH,
    POT14_NORM_STATS_FILE,
    QWEN_VL_MODEL,
    get_subprocess_env,
)


def _resolve_under_lingbot(raw: str | Path, project_root: Path) -> Path:
    path = Path(raw)
    if path.is_absolute():
        return path.resolve()
    from_root = (project_root / path).resolve()
    if from_root.exists():
        return from_root
    return (LINGBOT_DIR / path).resolve()


def _all_traj_ids(data_path: Path) -> list[int]:
    """从 LeRobot 数据集 meta 读取全部 episode 索引，禁止猜测。"""
    info_path = data_path / "meta" / "info.json"
    if not info_path.exists():
        raise FileNotFoundError(f"找不到数据集 meta: {info_path}")
    info = json.loads(info_path.read_text(encoding="utf-8"))
    if "total_episodes" not in info:
        raise KeyError(f"{info_path} 缺少 total_episodes")
    n = int(info["total_episodes"])
    if n <= 0:
        raise ValueError(f"数据集 episode 数为 0: {data_path}")
    return list(range(n))


def _latest_hf_ckpt(preset: str) -> Path | None:
    """优先读 run_artifacts.json，否则选最大 global_step_*/hf_ckpt。"""
    ckpt_root = LINGBOT_DIR / "output" / preset / "checkpoints"
    artifacts = ckpt_root / "run_artifacts.json"
    if artifacts.exists():
        data = json.loads(artifacts.read_text(encoding="utf-8"))
        hf = data.get("hf_ckpt")
        if hf:
            path = Path(hf)
            if path.exists():
                return path.resolve()
    candidates: list[tuple[int, Path]] = []
    if ckpt_root.exists():
        for d in ckpt_root.glob("global_step_*/hf_ckpt"):
            try:
                step = int(d.parent.name.split("_")[-1])
            except ValueError:
                continue
            candidates.append((step, d.resolve()))
    if not candidates:
        return None
    return max(candidates, key=lambda x: x[0])[1]


def main() -> None:
    parser = argparse.ArgumentParser(description="开环评估（Open-loop eval）")
    parser.add_argument("--preset", choices=["pot14", "data2"], default=None)
    parser.add_argument(
        "--model-path",
        default="output/pot14/checkpoints/global_step_1024/hf_ckpt",
    )
    parser.add_argument("--robo-name", default=None)
    parser.add_argument("--norm-path", default=None)
    parser.add_argument("--data-path", default=None)
    parser.add_argument(
        "--traj-ids",
        nargs="+",
        default=["all"],
        help="轨迹 ID 列表；默认 all=数据集全部 episode，每条各出一张图",
    )
    parser.add_argument("--use-length", type=int, default=50)
    parser.add_argument("--save-plot-path", default=None)
    parser.add_argument("--use-compile", action="store_true")
    parser.add_argument("--gpu", default="0")
    args = parser.parse_args()

    project_root = Path(__file__).resolve().parent.parent

    if args.preset == "data2":
        args.robo_name = args.robo_name or "data2"
        args.norm_path = args.norm_path or str(DATA2_NORM_STATS_FILE)
        args.data_path = args.data_path or str(DATA2_DATASET_PATH)
        args.save_plot_path = args.save_plot_path or str(
            project_root / "logs" / "open_loop_eval_data2"
        )
        # 早停步数不固定，勿写死 2048；默认用最新 hf_ckpt
        if args.model_path.endswith("pot14/checkpoints/global_step_1024/hf_ckpt"):
            latest = _latest_hf_ckpt("data2")
            if latest is None:
                raise FileNotFoundError(
                    "找不到 data2 的 hf_ckpt，请先训练或用 --model-path 指定"
                )
            args.model_path = str(latest)
    elif args.preset == "pot14":
        args.robo_name = args.robo_name or "pot14"
        args.norm_path = args.norm_path or str(POT14_NORM_STATS_FILE)
        args.data_path = args.data_path or str(POT14_DATASET_PATH)
        args.save_plot_path = args.save_plot_path or str(
            project_root / "logs" / "open_loop_eval_pot14"
        )
    else:
        args.robo_name = args.robo_name or "pot14"
        args.norm_path = args.norm_path or str(POT14_NORM_STATS_FILE)
        args.data_path = args.data_path or str(POT14_DATASET_PATH)
        args.save_plot_path = args.save_plot_path or str(
            project_root / "logs" / "open_loop_eval_pot14"
        )

    model_path = _resolve_under_lingbot(args.model_path, project_root)
    norm_path = _resolve_under_lingbot(args.norm_path, project_root)
    data_path = Path(args.data_path)
    data_path = data_path if data_path.is_absolute() else (project_root / data_path)
    data_path = data_path.resolve()
    plot_path = Path(args.save_plot_path)
    plot_path = plot_path if plot_path.is_absolute() else (project_root / plot_path)
    plot_path = plot_path.resolve()
    plot_path.mkdir(parents=True, exist_ok=True)

    if not model_path.exists():
        raise FileNotFoundError(f"模型路径不存在: {model_path}")
    if not norm_path.exists():
        raise FileNotFoundError(f"归一化文件不存在: {norm_path}")
    if not data_path.exists():
        raise FileNotFoundError(f"数据集路径不存在: {data_path}")

    raw_ids = [str(x).strip().lower() for x in args.traj_ids]
    if raw_ids == ["all"] or (len(raw_ids) == 1 and raw_ids[0] == "all"):
        traj_ids = _all_traj_ids(data_path)
    else:
        try:
            traj_ids = [int(x) for x in raw_ids]
        except ValueError as exc:
            raise ValueError(
                f"--traj-ids 只能是整数或 all，收到: {args.traj_ids}"
            ) from exc

    env = get_subprocess_env(gpu=args.gpu)
    env["QWEN25_PATH"] = str(QWEN_VL_MODEL)

    cmd = [
        sys.executable,
        str(LINGBOT_DIR / "scripts/open_loop_eval.py"),
        "--model_path",
        str(model_path),
        "--robo_name",
        args.robo_name,
        "--norm_path",
        str(norm_path),
        "--data_path",
        str(data_path),
        "--traj_ids",
        *[str(t) for t in traj_ids],
        "--use_length",
        str(args.use_length),
        "--save_plot_path",
        str(plot_path),
    ]
    if args.use_compile:
        cmd.append("--use_compile")

    print("=== 开环评估 ===")
    print(f"preset:   {args.preset}")
    print(f"模型:     {model_path}")
    print(f"数据:     {data_path}")
    print(f"轨迹数:   {len(traj_ids)} → {traj_ids}")
    print(f"输出图:   {plot_path}/traj_<id>.png  （每条实验一张）")
    print(f"指标:     {plot_path}/metrics.json")

    subprocess.run(cmd, cwd=LINGBOT_DIR, env=env, check=True)
    print("=== 评估完成 ===")
    print(f"共生成 {len(traj_ids)} 张图 → {plot_path}/traj_*.png")


if __name__ == "__main__":
    main()
