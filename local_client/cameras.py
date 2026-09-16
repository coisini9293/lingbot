"""Camera capture matching data2 training crop layout."""

from __future__ import annotations

from typing import Any

import cv2
import numpy as np


def crop_frame_regions(
    frame: np.ndarray,
    top_ratio: float = 0.5,
    mid_x: float = 0.5,
) -> dict[str, np.ndarray]:
    """Crop BGR/RGB frame into top / left / right views（与 convert_data2 一致）。

    训练脚本: y_split = int(h * top_ratio), x_mid = w // 2
    mid_x≈0.5 时强制 w//2，保证与训练集逐像素对齐。
    """
    h, w = frame.shape[:2]
    y = int(h * float(top_ratio))
    y = int(np.clip(y, 1, h - 1))
    if abs(float(mid_x) - 0.5) < 1e-6:
        mid = w // 2
    else:
        mid = int(np.clip(w * float(mid_x), 1, w - 1))
    mid = int(np.clip(mid, 1, w - 1))
    return {
        "top": frame[0:y, :],
        "left": frame[y:h, 0:mid],
        "right": frame[y:h, mid:w],
    }


def _crop_stitched(
    frame: np.ndarray, top_ratio: float, mid_x: float = 0.5
) -> dict[str, np.ndarray]:
    return crop_frame_regions(frame, top_ratio=top_ratio, mid_x=mid_x)


class CameraRig:
    def __init__(self, cfg: dict[str, Any]) -> None:
        self.cfg = cfg
        self.mode = cfg.get("mode", "stitched")
        self.top_ratio = float(cfg.get("top_ratio", 0.5))
        self.mid_x = float(cfg.get("mid_x", 0.5))
        self.caps: dict[str, cv2.VideoCapture] = {}
        if self.mode == "stitched":
            cap = cv2.VideoCapture(int(cfg.get("device_id", 0)))
            w = int(cfg.get("width", 1920))
            h = int(cfg.get("height", 1080))
            cap.set(cv2.CAP_PROP_FRAME_WIDTH, w)
            cap.set(cv2.CAP_PROP_FRAME_HEIGHT, h)
            if not cap.isOpened():
                raise RuntimeError(f"Cannot open camera {cfg.get('device_id', 0)}")
            self.caps["main"] = cap
        else:
            for name, key in [("top", "top_id"), ("left", "left_id"), ("right", "right_id")]:
                idx = int(cfg[key])
                cap = cv2.VideoCapture(idx)
                if not cap.isOpened():
                    raise RuntimeError(f"Cannot open camera {name} id={idx}")
                self.caps[name] = cap

    def read(self) -> dict[str, np.ndarray]:
        if self.mode == "stitched":
            ok, frame = self.caps["main"].read()
            if not ok or frame is None:
                raise RuntimeError("Camera read failed")
            views = _crop_stitched(frame, self.top_ratio, self.mid_x)
        else:
            views = {}
            for name, cap in self.caps.items():
                ok, frame = cap.read()
                if not ok or frame is None:
                    raise RuntimeError(f"Camera {name} read failed")
                views[name] = frame
        # RGB for policy (OpenCV is BGR)
        return {k: cv2.cvtColor(v, cv2.COLOR_BGR2RGB) for k, v in views.items()}

    def close(self) -> None:
        for cap in self.caps.values():
            cap.release()
