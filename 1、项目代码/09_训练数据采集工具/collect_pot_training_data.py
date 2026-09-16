#!/usr/bin/env python3
"""Record the 14-pot teleoperation arm data as a 50 Hz training CSV.

The ESP32 sender prints one line for each 20 ms control frame in this format:

    RAW_ADC,P0=1234,P1=2345,...,P13=3456

This program only listens to that USB serial output. It does not send commands
to the ESP32, Bluetooth receiver, STM32, or motors.
"""

from __future__ import annotations

import argparse
import csv
import json
import math
import re
import sys
import time
from dataclasses import dataclass
from datetime import datetime, timedelta
from pathlib import Path
from statistics import median
from typing import Iterable, Iterator, Sequence, TextIO


POT_COUNT = 14
ADC_MAX = 4095
ADC_COUNTS = 4096
ADC_SUPPLY_V = 3.3
FULL_SCALE_RAD = 2.0 * math.pi
CONTROL_DEADZONE_COUNTS = 20
DEFAULT_SOURCE_HZ = 50.0
DEFAULT_PREVIEW_HZ = 5.0


class SerialSourceError(RuntimeError):
    """Raised when the selected serial source cannot be opened or read."""

# Keep this synchronized with robot_stm32/Task/CHASSIS_TASK.c.
# P0..P6 are CAN1 left arm; P7..P13 are CAN2 right arm.
JOINT_DIRECTIONS = (
    1.0, 1.0, 1.0, -1.0, -1.0, 1.0, 1.0,
    1.0, 1.0, 1.0, 1.0, 1.0, -1.0, -1.0,
)

JOINT_NAMES = tuple(
    [f"left_joint_{index}" for index in range(1, 8)]
    + [f"right_joint_{index}" for index in range(1, 8)]
)

RAW_LINE_RE = re.compile(
    r"^RAW_ADC," + ",".join(rf"P{index}=(\d{{1,4}})" for index in range(POT_COUNT)) + r"$"
)


def circular_delta(current: int, reference: int) -> int:
    """Return current-reference on a 4096-count circular ADC domain."""
    delta = int(current) - int(reference)
    if delta > ADC_COUNTS // 2:
        delta -= ADC_COUNTS
    elif delta < -(ADC_COUNTS // 2):
        delta += ADC_COUNTS
    return delta


def wrap_adc(value: int) -> int:
    return int(value) % ADC_COUNTS


def apply_control_deadzone(delta: int) -> int:
    """Match arm_delta_to_offset() in STM32 CHASSIS_TASK.c."""
    if -CONTROL_DEADZONE_COUNTS <= delta <= CONTROL_DEADZONE_COUNTS:
        return 0
    if delta > 0:
        return delta - CONTROL_DEADZONE_COUNTS
    return delta + CONTROL_DEADZONE_COUNTS


def counts_to_rad(index: int, counts: int) -> float:
    return JOINT_DIRECTIONS[index] * counts * FULL_SCALE_RAD / ADC_COUNTS


def parse_raw_adc_line(line: str) -> tuple[int, ...] | None:
    match = RAW_LINE_RE.fullmatch(line.strip())
    if match is None:
        return None
    values = tuple(int(value) for value in match.groups())
    if any(value < 0 or value > ADC_MAX for value in values):
        return None
    return values


def circular_baseline(samples: Sequence[Sequence[int]]) -> tuple[int, ...]:
    """Find a wrap-safe per-channel median around the first sample."""
    if not samples:
        raise ValueError("at least one calibration sample is required")
    baseline: list[int] = []
    for index in range(POT_COUNT):
        reference = int(samples[0][index])
        deltas = [circular_delta(int(sample[index]), reference) for sample in samples]
        baseline.append(wrap_adc(reference + int(round(median(deltas)))))
    return tuple(baseline)


def csv_header() -> list[str]:
    header = [
        "session_id",
        "sample_index",
        "timestamp_iso",
        "elapsed_s",
        "dt_s",
        "operator",
        "task",
        "label",
    ]
    for index, name in enumerate(JOINT_NAMES):
        prefix = f"p{index}_{name}"
        header.extend(
            [
                f"{prefix}_raw_adc",
                f"{prefix}_voltage_v",
                f"{prefix}_relative_counts",
                f"{prefix}_relative_rad",
                f"{prefix}_relative_deg",
                f"{prefix}_delta_rad",
                f"{prefix}_speed_rad_s",
                f"{prefix}_abs_move_rad",
                f"{prefix}_total_motion_rad",
                f"{prefix}_wrap_crossed",
            ]
        )
    return header


@dataclass
class JointStatistics:
    minimum_rad: float = math.inf
    maximum_rad: float = -math.inf
    total_motion_rad: float = 0.0
    maximum_speed_rad_s: float = 0.0

    def update(self, position_rad: float, delta_rad: float, speed_rad_s: float) -> None:
        self.minimum_rad = min(self.minimum_rad, position_rad)
        self.maximum_rad = max(self.maximum_rad, position_rad)
        self.total_motion_rad += abs(delta_rad)
        self.maximum_speed_rad_s = max(self.maximum_speed_rad_s, abs(speed_rad_s))


class SessionRecorder:
    def __init__(
        self,
        csv_file: TextIO,
        baseline: Sequence[int],
        session_id: str,
        operator: str,
        task_name: str,
        label: str,
    ) -> None:
        self.writer = csv.writer(csv_file)
        self.writer.writerow(csv_header())
        csv_file.flush()
        self.csv_file = csv_file
        self.baseline = tuple(int(value) for value in baseline)
        self.session_id = session_id
        self.operator = operator
        self.task_name = task_name
        self.label = label
        self.sample_index = 0
        self.start_monotonic: float | None = None
        self.last_monotonic: float | None = None
        self.last_raw: tuple[int, ...] | None = None
        self.total_motion = [0.0] * POT_COUNT
        self.stats = [JointStatistics() for _ in range(POT_COUNT)]

    def record(self, raw: Sequence[int], timestamp: datetime, monotonic_s: float) -> list[float]:
        raw_tuple = tuple(int(value) for value in raw)
        if self.start_monotonic is None:
            self.start_monotonic = monotonic_s
        if self.last_monotonic is None:
            dt_s = 0.0
        else:
            dt_s = max(monotonic_s - self.last_monotonic, 1.0e-9)

        elapsed_s = monotonic_s - self.start_monotonic
        row: list[object] = [
            self.session_id,
            self.sample_index,
            timestamp.astimezone().isoformat(timespec="milliseconds"),
            f"{elapsed_s:.6f}",
            f"{dt_s:.6f}",
            self.operator,
            self.task_name,
            self.label,
        ]
        positions: list[float] = []

        for index in range(POT_COUNT):
            relative_counts_raw = circular_delta(raw_tuple[index], self.baseline[index])
            relative_counts = apply_control_deadzone(relative_counts_raw)
            relative_rad = counts_to_rad(index, relative_counts)
            relative_deg = math.degrees(relative_rad)

            if self.last_raw is None:
                step_counts = 0
                wrap_crossed = 0
            else:
                step_counts = circular_delta(raw_tuple[index], self.last_raw[index])
                wrap_crossed = int(abs(raw_tuple[index] - self.last_raw[index]) > ADC_COUNTS // 2)
            delta_rad = counts_to_rad(index, step_counts)
            speed_rad_s = delta_rad / dt_s if dt_s > 0.0 else 0.0
            abs_move_rad = abs(delta_rad)
            self.total_motion[index] += abs_move_rad
            self.stats[index].update(relative_rad, delta_rad, speed_rad_s)
            voltage = raw_tuple[index] * ADC_SUPPLY_V / ADC_MAX

            row.extend(
                [
                    raw_tuple[index],
                    f"{voltage:.6f}",
                    relative_counts,
                    f"{relative_rad:.8f}",
                    f"{relative_deg:.6f}",
                    f"{delta_rad:.8f}",
                    f"{speed_rad_s:.8f}",
                    f"{abs_move_rad:.8f}",
                    f"{self.total_motion[index]:.8f}",
                    wrap_crossed,
                ]
            )
            positions.append(relative_rad)

        self.writer.writerow(row)
        self.csv_file.flush()
        self.last_raw = raw_tuple
        self.last_monotonic = monotonic_s
        self.sample_index += 1
        return positions


def serial_lines(port: str, baud: int) -> Iterator[str]:
    try:
        import serial  # type: ignore
    except ImportError as exc:
        raise SystemExit(
            "pyserial is not installed. Run: python -m pip install pyserial"
        ) from exc

    try:
        with serial.Serial(port, baudrate=baud, timeout=1.2) as serial_port:
            # Opening an ESP32 serial port can reset the board. Ignore boot text,
            # but keep every valid RAW_ADC line that follows it.
            while True:
                data = serial_port.readline()
                if not data:
                    continue
                yield data.decode("utf-8", errors="replace").strip()
    except serial.SerialException as exc:
        raise SerialSourceError(
            f"Cannot open or read {port}: {exc}\n"
            "Close Arduino Serial Monitor/Plotter and every other program using "
            "this COM port, reconnect the ESP32, and try again."
        ) from exc


def file_lines(path: Path) -> Iterator[str]:
    with path.open("r", encoding="utf-8") as source:
        for line in source:
            yield line.strip()


def list_serial_ports() -> int:
    try:
        from serial.tools import list_ports  # type: ignore
    except ImportError:
        print("pyserial is not installed. Run: python -m pip install pyserial", file=sys.stderr)
        return 2
    ports = list(list_ports.comports())
    if not ports:
        print("No serial ports found.")
        return 1
    for port in ports:
        print(f"{port.device}\t{port.description}\t{port.hwid}")
    return 0


def build_summary(
    recorder: SessionRecorder,
    csv_path: Path,
    baseline: Sequence[int],
    args: argparse.Namespace,
) -> dict[str, object]:
    joints: list[dict[str, object]] = []
    for index, stats in enumerate(recorder.stats):
        minimum = 0.0 if math.isinf(stats.minimum_rad) else stats.minimum_rad
        maximum = 0.0 if math.isinf(stats.maximum_rad) else stats.maximum_rad
        joints.append(
            {
                "pot": f"P{index}",
                "joint": JOINT_NAMES[index],
                "direction": JOINT_DIRECTIONS[index],
                "baseline_adc": int(baseline[index]),
                "minimum_rad": minimum,
                "maximum_rad": maximum,
                "range_rad": maximum - minimum,
                "total_motion_rad": stats.total_motion_rad,
                "maximum_abs_speed_rad_s": stats.maximum_speed_rad_s,
            }
        )
    return {
        "session_id": recorder.session_id,
        "csv": str(csv_path),
        "source_hz_expected": args.hz,
        "console_preview_hz": args.preview_hz,
        "samples_recorded": recorder.sample_index,
        "operator": args.operator,
        "task": args.task,
        "label": args.label,
        "calibration_samples": args.calibration_samples,
        "baseline_adc": list(map(int, baseline)),
        "mapping": {
            "P0-P6": "CAN1 left arm joint1-joint7",
            "P7-P13": "CAN2 right arm joint1-joint7",
            "reversed": ["P3", "P4", "P12", "P13"],
        },
        "conversion": {
            "adc_counts_per_turn": ADC_COUNTS,
            "full_scale_rad": FULL_SCALE_RAD,
            "control_deadzone_counts": CONTROL_DEADZONE_COUNTS,
        },
        "joints": joints,
    }


def parse_args(argv: Sequence[str] | None = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Record every ESP32 14-pot 50 Hz telemetry frame to a training CSV."
    )
    source = parser.add_mutually_exclusive_group()
    source.add_argument("--port", help="ESP32 USB serial port, e.g. COM7 or /dev/ttyUSB0")
    source.add_argument("--input-file", type=Path, help="Replay a saved serial text file")
    parser.add_argument("--list-ports", action="store_true", help="List serial ports and exit")
    parser.add_argument("--baud", type=int, default=115200)
    parser.add_argument(
        "--hz",
        type=float,
        default=DEFAULT_SOURCE_HZ,
        help="Expected source frame rate; used to timestamp replay data",
    )
    parser.add_argument(
        "--preview-hz",
        type=float,
        default=DEFAULT_PREVIEW_HZ,
        help="Maximum terminal preview rate; CSV still records every valid frame",
    )
    parser.add_argument("--calibration-samples", type=int, default=150)
    parser.add_argument("--duration", type=float, default=0.0, help="Seconds after calibration; 0 means until Ctrl+C")
    parser.add_argument("--output-dir", type=Path, default=Path(__file__).resolve().parent / "data")
    parser.add_argument("--operator", default="")
    parser.add_argument("--task", default="free_motion")
    parser.add_argument("--label", default="unlabeled")
    return parser.parse_args(argv)


def main(argv: Sequence[str] | None = None) -> int:
    args = parse_args(argv)
    if args.list_ports:
        return list_serial_ports()
    if args.hz <= 0.0:
        raise SystemExit("--hz must be greater than 0")
    if args.preview_hz <= 0.0:
        raise SystemExit("--preview-hz must be greater than 0")
    if args.calibration_samples < 1:
        raise SystemExit("--calibration-samples must be at least 1")
    if not args.port and args.input_file is None:
        raise SystemExit("Specify --port, use --input-file for replay, or run --list-ports")

    session_start = datetime.now().astimezone()
    session_id = session_start.strftime("pot14_%Y%m%d_%H%M%S")
    args.output_dir.mkdir(parents=True, exist_ok=True)
    csv_path = args.output_dir / f"{session_id}.csv"
    metadata_path = args.output_dir / f"{session_id}_metadata.json"

    lines: Iterable[str]
    replay = args.input_file is not None
    if replay:
        lines = file_lines(args.input_file)
        print(f"Replay source: {args.input_file}")
    else:
        lines = serial_lines(args.port, args.baud)
        print(f"Serial source: {args.port} @ {args.baud}")

    calibration: list[tuple[int, ...]] = []
    calibration_first_monotonic: float | None = None
    low_rate_warning_printed = False
    reported_firmware: str | None = None
    baseline: tuple[int, ...] | None = None
    recorder: SessionRecorder | None = None
    replay_monotonic = time.monotonic()
    replay_valid_sample_index = 0
    minimum_interval = 1.0 / args.hz
    calibration_progress_stride = max(1, int(round(args.hz / 2.0)))
    preview_stride = max(1, int(round(args.hz / args.preview_hz)))

    print(
        "Keep the teleoperation arm still for "
        f"{args.calibration_samples} valid samples "
        f"(about {args.calibration_samples / args.hz:.1f} s at {args.hz:g} Hz)."
    )
    try:
        with csv_path.open("w", encoding="utf-8-sig", newline="") as csv_file:
            for line in lines:
                firmware: str | None = None
                if line.startswith("Firmware:"):
                    firmware = line.partition(":")[2].strip()
                elif line.startswith("STATUS,FW="):
                    firmware = line.partition("STATUS,FW=")[2].split(",", 1)[0]
                if firmware and firmware != reported_firmware:
                    reported_firmware = firmware
                    print(f"[ESP32 FIRMWARE] {firmware}")

                raw = parse_raw_adc_line(line)
                if raw is None:
                    continue

                if replay:
                    now_monotonic = replay_monotonic
                    replay_monotonic += minimum_interval
                    now_datetime = session_start + timedelta(
                        seconds=replay_valid_sample_index * minimum_interval
                    )
                    replay_valid_sample_index += 1
                else:
                    now_monotonic = time.monotonic()
                    now_datetime = datetime.now().astimezone()

                if baseline is None:
                    if calibration_first_monotonic is None:
                        calibration_first_monotonic = now_monotonic
                    calibration.append(raw)
                    calibration_count = len(calibration)
                    calibration_elapsed = max(
                        now_monotonic - calibration_first_monotonic, 0.0
                    )
                    observed_hz = (
                        (calibration_count - 1) / calibration_elapsed
                        if calibration_elapsed > 0.0
                        else 0.0
                    )
                    if (
                        calibration_count == 1
                        or calibration_count % calibration_progress_stride == 0
                        or calibration_count == args.calibration_samples
                    ):
                        print(
                            f"Calibration {calibration_count}/"
                            f"{args.calibration_samples}, observed={observed_hz:.1f} Hz"
                        )
                    if (
                        not replay
                        and not low_rate_warning_printed
                        and calibration_count >= 3
                        and calibration_elapsed >= 2.0
                        and observed_hz < args.hz * 0.75
                    ):
                        print(
                            "[RATE WARNING] RAW_ADC is arriving at only "
                            f"{observed_hz:.1f} Hz; expected about {args.hz:g} Hz. "
                            "Confirm the v8 nonblocking-BT sender firmware and "
                            "check whether Bluetooth reconnect is blocking an old build.",
                            file=sys.stderr,
                        )
                        low_rate_warning_printed = True
                    if len(calibration) < args.calibration_samples:
                        continue
                    baseline = circular_baseline(calibration)
                    recorder = SessionRecorder(
                        csv_file,
                        baseline,
                        session_id,
                        args.operator,
                        args.task,
                        args.label,
                    )
                    print(f"Baseline ready: {baseline}")
                    print(f"Writing: {csv_path}")

                assert recorder is not None
                positions = recorder.record(raw, now_datetime, now_monotonic)
                recorded_index = recorder.sample_index - 1
                if recorded_index == 0 or recorded_index % preview_stride == 0:
                    compact = ", ".join(
                        f"P{index}={positions[index]:+.3f}rad"
                        for index in range(POT_COUNT)
                    )
                    print(f"sample={recorded_index:06d}  {compact}")

                if args.duration > 0.0 and recorder.start_monotonic is not None:
                    if now_monotonic - recorder.start_monotonic >= args.duration:
                        break
    except SerialSourceError as exc:
        if csv_path.exists():
            csv_path.unlink()
        print(f"\n[SERIAL ERROR] {exc}", file=sys.stderr)
        return 2
    except KeyboardInterrupt:
        print("\nStopped by user.")

    if baseline is None or recorder is None:
        if csv_path.exists():
            csv_path.unlink()
        print("No CSV was created because calibration did not complete.", file=sys.stderr)
        return 1

    summary = build_summary(recorder, csv_path, baseline, args)
    metadata_path.write_text(
        json.dumps(summary, ensure_ascii=False, indent=2), encoding="utf-8"
    )
    print(f"CSV saved: {csv_path}")
    print(f"Metadata saved: {metadata_path}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
