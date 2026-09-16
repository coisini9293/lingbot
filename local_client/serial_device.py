"""Serial links to arm / hand ESP32 receivers (POLICY + STATE?)."""

from __future__ import annotations

import logging
import time
from typing import Any

import numpy as np

logger = logging.getLogger(__name__)


class _NullPort:
    def __init__(self) -> None:
        self._buf = b""

    def write(self, data: bytes) -> int:
        logger.info("DRY serial TX: %s", data.decode("utf-8", errors="replace").rstrip())
        return len(data)

    def close(self) -> None:
        return None

    @property
    def in_waiting(self) -> int:
        return 0

    def read(self, size: int = 1) -> bytes:
        return b""

    def reset_input_buffer(self) -> None:
        return None


class DeviceSerial:
    def __init__(self, cfg: dict[str, Any]) -> None:
        self.dry_run = bool(cfg.get("dry_run", False))
        self.baud = int(cfg.get("baudrate", 115200))
        self._seq = 0
        self.arm = None
        self.hand = None
        self.tx_log: list[str] = []
        # 最近一次下发，供 dry_run / 无 STATE 回读时反推
        self.last_arm_adc = np.zeros(14, dtype=np.int32)
        self.last_hand_servo = np.array([2000, 2000, 2000, 2000], dtype=np.int32)
        if self.dry_run:
            self.arm = _NullPort()
            self.hand = _NullPort()
            logger.warning("serial dry_run=true")
            return
        import serial

        self.arm = serial.Serial(cfg["arm_port"], self.baud, timeout=0.05)
        self.hand = serial.Serial(cfg["hand_port"], self.baud, timeout=0.05)
        time.sleep(0.3)
        logger.info("Opened arm=%s hand=%s", cfg["arm_port"], cfg["hand_port"])

    def clear_tx_log(self) -> None:
        self.tx_log = []

    def pop_tx_log(self) -> list[str]:
        lines = list(self.tx_log)
        self.tx_log = []
        return lines

    def _write(self, port: Any, line: str) -> None:
        if not line.endswith("\n"):
            line = line + "\n"
        self.tx_log.append(line.rstrip("\n"))
        port.write(line.encode("ascii"))

    def _drain(self, port: Any) -> None:
        try:
            if hasattr(port, "reset_input_buffer"):
                port.reset_input_buffer()
            elif getattr(port, "in_waiting", 0):
                port.read(port.in_waiting)
        except Exception:  # noqa: BLE001
            pass

    def _readline(self, port: Any, timeout_s: float = 0.4) -> str | None:
        """Blocking-ish line read with overall timeout."""
        if self.dry_run:
            return None
        deadline = time.time() + timeout_s
        buf = bytearray()
        while time.time() < deadline:
            try:
                waiting = getattr(port, "in_waiting", 0) or 0
            except Exception:  # noqa: BLE001
                waiting = 0
            if waiting:
                chunk = port.read(waiting)
                buf.extend(chunk)
                if b"\n" in buf:
                    line, _, rest = bytes(buf).partition(b"\n")
                    buf[:] = rest
                    return line.decode("utf-8", errors="replace").strip()
            else:
                time.sleep(0.01)
        return None

    def set_policy_mode(self) -> None:
        self._write(self.arm, "MODE,POLICY")
        self._write(self.hand, "MODE,POLICY")

    def set_teleop_mode(self) -> None:
        self._write(self.arm, "MODE,TELEOP")
        self._write(self.hand, "MODE,TELEOP")

    def estop(self) -> None:
        self._write(self.arm, "ESTOP")
        self._write(self.hand, "ESTOP")

    def send_arm_adc(self, adc14: np.ndarray) -> None:
        vals = [str(int(x)) for x in np.asarray(adc14).reshape(-1)]
        if len(vals) != 14:
            raise ValueError("need 14 ADC values")
        self.last_arm_adc = np.asarray(adc14, dtype=np.int32).reshape(14)
        self._seq += 1
        self._write(self.arm, "FWD," + ",".join(vals))

    def send_hand_servo(self, servo4: np.ndarray) -> None:
        vals = [str(int(x)) for x in np.asarray(servo4).reshape(-1)]
        if len(vals) != 4:
            raise ValueError("need 4 servo values")
        self.last_hand_servo = np.asarray(servo4, dtype=np.int32).reshape(4)
        self._seq += 1
        self._write(self.hand, f"ACT,HAND,{self._seq}," + ",".join(vals))

    def query_arm_adc(self, timeout_s: float = 0.5) -> np.ndarray | None:
        """请求 STATE,ARM_ADC,... ；失败返回 None。"""
        if self.dry_run:
            return self.last_arm_adc.copy()
        self._drain(self.arm)
        self._write(self.arm, "STATE?")
        deadline = time.time() + timeout_s
        while time.time() < deadline:
            line = self._readline(self.arm, timeout_s=0.15)
            if line is None:
                continue
            if line.startswith("STATE,ARM_ADC,"):
                parts = line.split(",")
                if len(parts) >= 3 and parts[2].upper() == "NONE":
                    return None
                nums = [int(x) for x in parts[2:16]]
                if len(nums) != 14:
                    logger.warning("bad ARM_ADC line: %s", line)
                    return None
                arr = np.asarray(nums, dtype=np.int32)
                self.last_arm_adc = arr
                return arr
            # 忽略其它日志行，继续等
        logger.warning("arm STATE? timeout")
        return None

    def query_hand_servo(self, timeout_s: float = 0.5) -> np.ndarray | None:
        if self.dry_run:
            return self.last_hand_servo.copy()
        self._drain(self.hand)
        self._write(self.hand, "STATE?")
        deadline = time.time() + timeout_s
        while time.time() < deadline:
            line = self._readline(self.hand, timeout_s=0.15)
            if line is None:
                continue
            if line.startswith("STATE,HAND_SERVO,"):
                parts = line.split(",")
                nums = [int(x) for x in parts[2:6]]
                if len(nums) != 4:
                    logger.warning("bad HAND_SERVO line: %s", line)
                    return None
                arr = np.asarray(nums, dtype=np.int32)
                self.last_hand_servo = arr
                return arr
        logger.warning("hand STATE? timeout")
        return None

    def close(self) -> None:
        try:
            self.set_teleop_mode()
        except Exception:
            pass
        for port in (self.arm, self.hand):
            try:
                port.close()
            except Exception:
                pass
