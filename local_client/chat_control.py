#!/usr/bin/env python3
"""Local chat-style controller: type in terminal → device executes policy action."""

from __future__ import annotations

import argparse
import logging
import sys
import time
from pathlib import Path
from typing import Any

import numpy as np
import yaml

from action_utils import (
    Calibration,
    apply_action_to_state,
    merge_action_chunk,
)
from cameras import CameraRig
from policy_ws import PolicyClient, build_policy_uri
from run_logger import RunLogger
from serial_device import DeviceSerial

logging.basicConfig(
    level=logging.INFO,
    format="%(asctime)s %(levelname)s %(message)s",
)
logger = logging.getLogger("chat_control")


def load_config(path: Path) -> dict[str, Any]:
    with path.open(encoding="utf-8") as f:
        return yaml.safe_load(f)


def format_task(text: str, prefix: str) -> str:
    text = text.strip()
    if not text:
        raise ValueError("empty task")
    if text.startswith("完成任务") or text.startswith(prefix):
        return text
    return f"{prefix}{text}"


def resolve_task_for_model(
    user_text: str,
    *,
    default_task: str,
    task_prefix: str,
    force_task: str | None,
) -> str:
    """If force_task is set, always send that string to the model."""
    if force_task:
        return force_task.strip()
    if not user_text.strip():
        return default_task
    return format_task(user_text, task_prefix)


def build_observation(
    images: dict[str, np.ndarray],
    state: np.ndarray,
    task: str,
) -> dict[str, Any]:
    return {
        "observation.images.top": images["top"],
        "observation.images.left": images["left"],
        "observation.images.right": images["right"],
        "observation.state": np.asarray(state, dtype=np.float32),
        "task": task,
    }


def execute_chunk(
    *,
    device: DeviceSerial,
    cal: Calibration,
    state: np.ndarray,
    action_chunk: np.ndarray,
    hz: float,
) -> np.ndarray:
    dt = 1.0 / max(hz, 1e-3)
    cur = np.asarray(state, dtype=np.float32)
    for step in action_chunk:
        # unapply 后 action 已是绝对角；apply_action_to_state 直接作为目标 state
        cur = apply_action_to_state(cur, step)
        right = cur[0:7]
        hand = cur[7:11]
        adc = cal.rad_to_arm_adc(right)
        servo = cal.rad_to_hand_servo(hand)
        device.send_arm_adc(adc)
        device.send_hand_servo(servo)
        time.sleep(dt)
    return cur


def run_once(
    *,
    policy: PolicyClient,
    cameras: CameraRig,
    device: DeviceSerial,
    cal: Calibration,
    state: np.ndarray,
    task: str,
    use_length: int,
    hz: float,
    run_log: RunLogger | None = None,
    user_text: str = "",
) -> np.ndarray:
    step_dir = None
    if run_log is not None:
        step_dir = run_log.begin_step(user_text=user_text, task=task)
    images = cameras.read()
    obs = build_observation(images, state, task)
    if run_log is not None and step_dir is not None:
        run_log.save_observation(step_dir, obs)
    device.clear_tx_log()
    t0 = time.time()
    result = policy.infer(obs)
    infer_s = time.time() - t0
    chunk = merge_action_chunk(result)
    if chunk.ndim != 2:
        raise RuntimeError(f"unexpected action shape {chunk.shape}")
    chunk = chunk[:use_length]
    logger.info("action chunk shape=%s task=%s infer=%.2fs", chunk.shape, task, infer_s)
    if run_log is not None and step_dir is not None:
        run_log.save_action(step_dir, result, chunk, infer_sec=infer_s)
    new_state = execute_chunk(
        device=device, cal=cal, state=state, action_chunk=chunk, hz=hz
    )
    if run_log is not None and step_dir is not None:
        run_log.save_serial_tx(step_dir, device.pop_tx_log())
        run_log.end_step(
            step_dir,
            ok=True,
            state_after=new_state.tolist(),
        )
    return new_state


def main() -> int:
    parser = argparse.ArgumentParser(description="Serial chat controller")
    parser.add_argument(
        "--config",
        type=Path,
        default=Path(__file__).resolve().parent / "config.yaml",
    )
    args = parser.parse_args()
    if not args.config.exists():
        example = args.config.with_name("config.example.yaml")
        print(f"缺少 {args.config}，请先复制 {example} 为 config.yaml 并修改串口/服务器")
        return 1

    cfg = load_config(args.config)
    default_task = str(cfg["control"].get("task", "完成任务：free_motion"))
    task_prefix = str(cfg["control"].get("task_prefix", "完成任务："))
    force_task = cfg["control"].get("force_task")
    if force_task is not None:
        force_task = str(force_task).strip() or None
    hz = float(cfg["control"].get("hz", 20))
    use_length = int(cfg["control"].get("use_length", 16))
    robo_name = str(cfg["server"].get("robo_name", "data2"))

    cal = Calibration(cfg["calibration"])
    cameras = CameraRig(cfg["camera"])
    device = DeviceSerial(cfg["serial"])
    uri = build_policy_uri(cfg["server"])
    policy = PolicyClient.from_uri(uri)

    log_cfg = cfg.get("logging", {}) or {}
    raw_root = log_cfg.get("root", "runs")
    run_root = Path(raw_root)
    if not run_root.is_absolute():
        run_root = Path(__file__).resolve().parent / run_root
    run_log = RunLogger(
        run_root,
        enabled=bool(log_cfg.get("enabled", True)),
        save_images=bool(log_cfg.get("save_images", True)),
        tee_console=bool(log_cfg.get("tee_console", True)),
    )
    run_log.write_session(
        {
            "mode": "chat_control",
            "server": cfg.get("server"),
            "serial_dry_run": bool(cfg.get("serial", {}).get("dry_run")),
            "force_task": force_task,
            "default_task": default_task,
            "run_dir": str(run_log.dir) if run_log.enabled else None,
        }
    )
    if run_log.enabled:
        print(f"本次运行日志目录: {run_log.dir}")

    state = np.zeros(11, dtype=np.float32)
    try:
        policy.reset(robo_name)
        device.set_policy_mode()
        print(f"已连接 {uri}")
        print("输入任意内容回车即触发；estop 急停；quit 退出。")
        if force_task:
            print(f"发给模型的任务固定为: {force_task}")
        else:
            print(f"默认任务: {default_task}")
        while True:
            try:
                line = input("> ").strip()
            except (EOFError, KeyboardInterrupt):
                print()
                break
            low = line.lower()
            if low in {"quit", "exit", "q"}:
                break
            if low in {"estop", "stop"}:
                device.estop()
                run_log.log_event("estop")
                print("ESTOP")
                continue
            task = resolve_task_for_model(
                line,
                default_task=default_task,
                task_prefix=task_prefix,
                force_task=force_task,
            )
            try:
                state = run_once(
                    policy=policy,
                    cameras=cameras,
                    device=device,
                    cal=cal,
                    state=state,
                    task=task,
                    use_length=use_length,
                    hz=hz,
                    run_log=run_log,
                    user_text=line,
                )
                print(f"ok  task={task}")
            except Exception as exc:
                logger.exception("run failed: %s", exc)
                run_log.log_event("error", error=str(exc), user_text=line, task=task)
                print(f"error: {exc}")
    finally:
        try:
            device.estop()
        except Exception:
            pass
        device.close()
        cameras.close()
        policy.close()
        run_log.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
