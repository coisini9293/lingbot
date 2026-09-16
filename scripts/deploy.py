#!/usr/bin/env python3
"""部署脚本 - 使用本地 Qwen 基座，离线部署训练好的模型

默认监听 0.0.0.0:6006，便于 AutoDL 自定义服务端口映射。
本地客户端通过映射后的 wss://...:8443 连接。
"""

from __future__ import annotations

import argparse
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from local_paths import (
    DATA2_NORM_STATS_FILE,
    LINGBOT_DIR,
    PROJECT_ROOT,
    QWEN_VL_MODEL,
    get_subprocess_env,
)


def _resolve_model_path(raw: str) -> Path:
    """解析本地权重路径为绝对路径，避免被 huggingface 当成 repo id。

    支持：
    - 绝对路径
    - 相对项目根：lingbot-vla/output/.../hf_ckpt
    - 相对 lingbot-vla：output/.../hf_ckpt
    """
    path = Path(raw)
    if path.is_absolute():
        resolved = path.resolve()
    else:
        from_root = (PROJECT_ROOT / path).resolve()
        from_lingbot = (LINGBOT_DIR / path).resolve()
        if from_root.exists():
            resolved = from_root
        elif from_lingbot.exists():
            resolved = from_lingbot
        else:
            resolved = from_root
    if not resolved.exists():
        raise FileNotFoundError(
            f"模型路径不存在: {resolved}\n"
            f"原始参数: {raw}\n"
            "请确认 hf_ckpt 目录存在，并用绝对路径或相对 autodl-tmp/ 的路径。"
        )
    if not (resolved / "config.json").exists():
        raise FileNotFoundError(f"目录存在但缺少 config.json，可能不是有效 hf_ckpt: {resolved}")
    return resolved


def main() -> None:
    parser = argparse.ArgumentParser(description="部署训练好的 Lingbot VLA 模型（离线）")
    parser.add_argument(
        "--model-path",
        default="output/data2/checkpoints/global_step_2048/hf_ckpt",
        help="训练产出的 hf_ckpt 路径（绝对路径，或相对 autodl-tmp/ / lingbot-vla/）",
    )
    parser.add_argument(
        "--qwen-path",
        default=str(QWEN_VL_MODEL),
        help="本地 Qwen 基座路径（用于 tokenizer/processor）",
    )
    parser.add_argument(
        "--norm-path",
        default=str(DATA2_NORM_STATS_FILE),
        help="训练数据归一化统计文件",
    )
    parser.add_argument(
        "--port",
        type=int,
        default=6006,
        help="WebSocket 监听端口（默认 6006，匹配 AutoDL 映射）",
    )
    parser.add_argument(
        "--use-length",
        type=int,
        default=50,
        help="下发 action chunk 长度（每轮推理返回的动作步数，不是去噪步数）",
    )
    parser.add_argument(
        "--num-denoising-step",
        type=int,
        default=10,
        help="Flow Matching 去噪步数（越大越慢越稳；实时建议 5~10，勿与 use-length 混淆）",
    )
    parser.add_argument(
        "--no-compile",
        action="store_true",
        help="关闭 torch.compile（排错时用）",
    )
    parser.add_argument(
        "--log-dir",
        default=str(PROJECT_ROOT / "logs" / "deploy_runs"),
        help="服务器端推理日志目录（观测图/动作/终端）",
    )
    parser.add_argument(
        "--no-infer-log",
        action="store_true",
        help="关闭服务器端推理落盘",
    )
    parser.add_argument(
        "--no-save-images",
        action="store_true",
        help="推理日志不保存观测图（省磁盘）",
    )
    args = parser.parse_args()

    model_path = _resolve_model_path(args.model_path)
    qwen_path = Path(args.qwen_path).resolve()
    norm_path = Path(args.norm_path).resolve()
    if not qwen_path.exists():
        raise FileNotFoundError(f"Qwen 基座不存在: {qwen_path}")
    if not norm_path.exists():
        raise FileNotFoundError(f"归一化文件不存在: {norm_path}")

    env = get_subprocess_env()
    env["QWEN25_PATH"] = str(qwen_path)

    print("=== 部署模型（离线模式） ===")
    print(f"微调模型: {model_path}")
    print(f"Qwen 基座: {qwen_path}")
    print(f"归一化:   {norm_path}")
    print(f"监听端口: 0.0.0.0:{args.port}")
    print(f"去噪步数: {args.num_denoising_step}")
    print(f"动作长度: {args.use_length}")
    print(f"健康检查: GET http://127.0.0.1:{args.port}/healthz")
    print(f"推理日志: {args.log_dir}" + (" (已关闭)" if args.no_infer_log else ""))
    print("AutoDL 映射后请用 wss://你的域名:8443 连接（HTTP 映射协议）")

    cmd = [
        sys.executable,
        "-m",
        "deploy.lingbot_vla_policy",
        "--model_path",
        str(model_path),
        "--norm_path",
        str(norm_path),
        "--use_length",
        str(args.use_length),
        "--num_denoising_step",
        str(args.num_denoising_step),
        "--port",
        str(args.port),
        "--log_dir",
        str(args.log_dir),
    ]
    if not args.no_compile:
        cmd.append("--use_compile")
    if args.no_infer_log:
        cmd.append("--no_infer_log")
    if args.no_save_images:
        cmd.append("--no_save_images")

    subprocess.run(cmd, cwd=LINGBOT_DIR, env=env, check=True)


if __name__ == "__main__":
    main()
