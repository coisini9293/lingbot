"""Convert policy action (11-d) ↔ serial targets using data_2 calibration.

与采集 metadata / convert_data2_to_lerobot 一致：
  state/action 11 维 = 右臂 joint1..7 (relative_rad) + 手 hand1..4 (relative_rad)
  串口臂侧仍是 14 路 ADC（左7+右7）；左臂部署时保持 baseline（相对角 0）。
"""

from __future__ import annotations

from typing import Any

import numpy as np

TWO_PI = 2.0 * np.pi
STATE_DIM = 11


def _direction(index: int, reversed_idx: list[int]) -> float:
    return -1.0 if index in reversed_idx else 1.0


class Calibration:
    def __init__(self, cfg: dict[str, Any]) -> None:
        self.arm_baseline = np.asarray(cfg["arm_baseline_adc"], dtype=np.float64)
        if self.arm_baseline.shape != (14,):
            raise ValueError("arm_baseline_adc must have 14 values")
        self.arm_reversed = [int(x) for x in cfg.get("arm_reversed", [])]
        self.arm_adc_per_turn = float(cfg.get("arm_adc_per_turn", 4096))
        self.hand_baseline_adc = np.asarray(cfg["hand_baseline_adc"], dtype=np.float64)
        self.hand_baseline_servo = np.asarray(cfg["hand_baseline_servo"], dtype=np.float64)
        self.hand_reversed = [int(x) for x in cfg.get("hand_reversed", [])]
        self.hand_full_scale_rad = float(cfg.get("hand_full_scale_rad", 4.1887902047863905))
        self.hand_adc_per_turn = float(cfg.get("hand_adc_per_turn", 4096))

    def rad_to_arm_adc(
        self, right_arm_7: np.ndarray, left_arm_7: np.ndarray | None = None
    ) -> np.ndarray:
        """Map left7+right7 relative_rad → 14 ADC counts."""
        left = (
            np.zeros(7, dtype=np.float64)
            if left_arm_7 is None
            else np.asarray(left_arm_7, dtype=np.float64)
        )
        right = np.asarray(right_arm_7, dtype=np.float64)
        joints = np.concatenate([left, right], axis=0)
        adc = np.zeros(14, dtype=np.int32)
        for i in range(14):
            counts = joints[i] / TWO_PI * self.arm_adc_per_turn
            counts *= _direction(i, self.arm_reversed)
            value = int(round(float(self.arm_baseline[i] + counts)))
            adc[i] = int(np.clip(value, 0, 4095))
        return adc

    def arm_adc_to_rad14(self, adc14: np.ndarray) -> np.ndarray:
        """14 ADC → 14 relative_rad（与采集公式互逆）。"""
        adc = np.asarray(adc14, dtype=np.float64).reshape(14)
        rad = np.zeros(14, dtype=np.float64)
        for i in range(14):
            counts = (adc[i] - self.arm_baseline[i]) * _direction(i, self.arm_reversed)
            rad[i] = counts / self.arm_adc_per_turn * TWO_PI
        return rad

    def rad_to_hand_servo(self, hand_4: np.ndarray) -> np.ndarray:
        hand = np.asarray(hand_4, dtype=np.float64)
        servo = np.zeros(4, dtype=np.int32)
        for i in range(4):
            counts = hand[i] / self.hand_full_scale_rad * self.hand_adc_per_turn
            counts *= _direction(i, self.hand_reversed)
            value = int(round(float(self.hand_baseline_servo[i] + counts)))
            servo[i] = int(np.clip(value, 0, 4095))
        return servo

    def hand_servo_to_rad(self, servo4: np.ndarray) -> np.ndarray:
        """舵机位置 → hand relative_rad（与采集公式互逆）。"""
        servo = np.asarray(servo4, dtype=np.float64).reshape(4)
        rad = np.zeros(4, dtype=np.float64)
        for i in range(4):
            counts = (servo[i] - self.hand_baseline_servo[i]) * _direction(
                i, self.hand_reversed
            )
            rad[i] = counts / self.hand_adc_per_turn * self.hand_full_scale_rad
        return rad

    def pack_state11(
        self,
        *,
        right_arm_7: np.ndarray | None = None,
        hand_4: np.ndarray | None = None,
        adc14: np.ndarray | None = None,
        servo4: np.ndarray | None = None,
    ) -> np.ndarray:
        """拼成训练用的 11 维 observation.state（右臂7+手4）。"""
        if right_arm_7 is None:
            if adc14 is None:
                right = np.zeros(7, dtype=np.float64)
            else:
                right = self.arm_adc_to_rad14(adc14)[7:14]
        else:
            right = np.asarray(right_arm_7, dtype=np.float64).reshape(7)

        if hand_4 is None:
            if servo4 is None:
                hand = np.zeros(4, dtype=np.float64)
            else:
                hand = self.hand_servo_to_rad(servo4)
        else:
            hand = np.asarray(hand_4, dtype=np.float64).reshape(4)

        return np.concatenate([right, hand], axis=0).astype(np.float32)

    def baseline_state11(self) -> np.ndarray:
        """标定零位对应的 state（全 0 relative_rad）。"""
        return np.zeros(STATE_DIM, dtype=np.float32)


def merge_action_chunk(action_dict: dict[str, np.ndarray]) -> np.ndarray:
    """Concatenate action.* arrays along last dim → (T, 11)."""
    keys = sorted(action_dict.keys())
    preferred = [
        "action.arm.position",
        "action.effector.position",
        "action.hand.position",
    ]
    ordered = [k for k in preferred if k in action_dict] or keys
    parts = [np.asarray(action_dict[k]) for k in ordered]
    out = np.concatenate(parts, axis=-1)
    if out.shape[-1] != STATE_DIM:
        raise ValueError(f"merged action dim {out.shape[-1]} != {STATE_DIM}, keys={ordered}")
    return out


def apply_action_to_state(state: np.ndarray, action: np.ndarray) -> np.ndarray:
    """Map one action step to the next observation.state.

    deploy/FeatureTransform.unapply 对 subtract_state 的动作会加回 state，
    因此推理返回的 arm/hand 已是绝对角；effector 本身也是绝对。
    此处直接把 action 当作目标 state，禁止再当 delta 累加。
    """
    state = np.asarray(state, dtype=np.float64)
    action = np.asarray(action, dtype=np.float64)
    if state.shape[-1] != STATE_DIM or action.shape[-1] != STATE_DIM:
        raise ValueError(
            f"expect {STATE_DIM}-d, got state={state.shape} action={action.shape}"
        )
    return action.astype(np.float32).copy()
