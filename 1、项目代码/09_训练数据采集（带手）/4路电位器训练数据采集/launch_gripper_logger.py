#!/usr/bin/env python3
"""Interactive one-click launcher used by the Windows BAT file."""

from __future__ import annotations

import sys
from pathlib import Path

from collect_gripper_training_data import main as collect_main


def prompt_text(prompt: str, default: str) -> str:
    value = input(f"{prompt} [{default}]: ").strip()
    return value or default


def choose_serial_port() -> str:
    try:
        from serial.tools import list_ports  # type: ignore
    except ImportError as exc:
        raise RuntimeError("pyserial is not installed") from exc

    ports = sorted(list(list_ports.comports()), key=lambda item: item.device)
    if not ports:
        raise RuntimeError(
            "没有发现串口。请检查 ESP32 USB 连接，以及 VMware 是否占用了该 USB 设备。"
        )

    print("检测到以下串口：")
    for index, port in enumerate(ports, start=1):
        description = port.description or "未知设备"
        print(f"  {index}. {port.device:<8} {description}")

    if len(ports) == 1:
        selected = ports[0].device
        print(f"只有一个串口，自动选择：{selected}")
        return selected

    while True:
        raw = input("请输入手掌遥操作发送端 ESP32 对应的序号 [1]: ").strip() or "1"
        try:
            selection = int(raw)
        except ValueError:
            print("请输入列表中的数字序号。")
            continue
        if 1 <= selection <= len(ports):
            return ports[selection - 1].device
        print(f"请输入 1 到 {len(ports)} 之间的数字。")


def main() -> int:
    print("\n--- 手掌训练数据采集参数 ---")
    try:
        port = choose_serial_port()
    except RuntimeError as exc:
        print(f"[错误] {exc}", file=sys.stderr)
        return 2

    operator = prompt_text("操作者名称", "jojo")
    task_name = prompt_text("动作任务名称", "free_motion")
    label = prompt_text("本段数据标签", "normal")

    while True:
        duration_text = prompt_text("采集时长（秒，0 表示按 Ctrl+C 结束）", "0")
        try:
            duration = float(duration_text)
        except ValueError:
            print("采集时长必须是数字。")
            continue
        if duration >= 0.0:
            break
        print("采集时长不能小于 0。")

    print("\n即将开始：")
    print(f"  串口：{port}")
    print(f"  操作者：{operator}")
    print(f"  任务：{task_name}")
    print(f"  标签：{label}")
    print(f"  时长：{'直到 Ctrl+C' if duration == 0.0 else f'{duration:g} 秒'}")
    print("  采样率：约 10 Hz（发送端 PRINT_INTERVAL_MS=100）")
    input("\n请让遥操作手掌保持静止，然后按 Enter 开始...")

    arguments = [
        "--port",
        port,
        "--baud",
        "115200",
        "--hz",
        "10",
        "--preview-hz",
        "2",
        "--calibration-samples",
        "30",
        "--operator",
        operator,
        "--task",
        task_name,
        "--label",
        label,
        "--output-dir",
        str(Path(__file__).resolve().parent / "data"),
    ]
    if duration > 0.0:
        arguments.extend(["--duration", str(duration)])
    return collect_main(arguments)


if __name__ == "__main__":
    raise SystemExit(main())
