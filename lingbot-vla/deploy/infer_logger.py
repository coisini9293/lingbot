"""Server-side inference run logger (AutoDL / deploy.py).

Saves every infer request's inputs/outputs under logs/deploy_runs/<session>/.
"""

from __future__ import annotations

import json
import logging
import sys
from datetime import datetime, timezone
from pathlib import Path
from typing import Any

import cv2
import numpy as np


def _utc_stamp() -> str:
    return datetime.now(timezone.utc).strftime("%Y%m%d_%H%M%S")


def _jsonable(obj: Any) -> Any:
    if isinstance(obj, np.ndarray):
        if obj.size <= 4096:
            return {
                "dtype": str(obj.dtype),
                "shape": list(obj.shape),
                "data": obj.astype(np.float64).reshape(-1).tolist(),
            }
        return {"dtype": str(obj.dtype), "shape": list(obj.shape), "data": "<saved in .npy>"}
    if isinstance(obj, (np.floating, np.integer)):
        return obj.item()
    if isinstance(obj, dict):
        return {str(k): _jsonable(v) for k, v in obj.items()}
    if isinstance(obj, (list, tuple)):
        return [_jsonable(v) for v in obj]
    if isinstance(obj, Path):
        return str(obj)
    return obj


class _TeeStream:
    def __init__(self, *streams: Any) -> None:
        self._streams = streams

    def write(self, data: str) -> int:
        for s in self._streams:
            s.write(data)
            try:
                s.flush()
            except Exception:  # noqa: BLE001
                pass
        return len(data)

    def flush(self) -> None:
        for s in self._streams:
            try:
                s.flush()
            except Exception:  # noqa: BLE001
                pass


class InferRunLogger:
    """
    Layout:
      <root>/<session_id>/
        session.json
        console.log
        events.jsonl
        steps/
          0001/
            meta.json
            obs_state.npy
            obs_summary.json
            images/*.jpg
            action_chunk_merged.npy   (if mergeable)
            action_<key>.npy
    """

    def __init__(
        self,
        root: str | Path,
        *,
        enabled: bool = True,
        save_images: bool = True,
        tee_console: bool = True,
        jpeg_quality: int = 85,
    ) -> None:
        self.enabled = enabled
        self.save_images = save_images
        self.jpeg_quality = int(jpeg_quality)
        self.root = Path(root)
        self.session_id = _utc_stamp()
        self.dir = self.root / self.session_id
        self.steps_dir = self.dir / "steps"
        self._step = 0
        self._console_fp = None
        self._orig_stdout = None
        self._orig_stderr = None
        self._log_handler: logging.Handler | None = None
        if not enabled:
            return
        self.dir.mkdir(parents=True, exist_ok=True)
        self.steps_dir.mkdir(parents=True, exist_ok=True)
        self._console_fp = (self.dir / "console.log").open("a", encoding="utf-8")
        if tee_console:
            self._orig_stdout = sys.stdout
            self._orig_stderr = sys.stderr
            sys.stdout = _TeeStream(self._orig_stdout, self._console_fp)  # type: ignore[assignment]
            sys.stderr = _TeeStream(self._orig_stderr, self._console_fp)  # type: ignore[assignment]
        self._log_handler = logging.StreamHandler(self._console_fp)
        self._log_handler.setFormatter(
            logging.Formatter("%(asctime)s %(levelname)s %(name)s %(message)s")
        )
        logging.getLogger().addHandler(self._log_handler)
        self.write_session({"status": "started", "session_id": self.session_id})

    def write_session(self, payload: dict[str, Any]) -> None:
        if not self.enabled:
            return
        path = self.dir / "session.json"
        data: dict[str, Any] = {}
        if path.exists():
            try:
                data = json.loads(path.read_text(encoding="utf-8"))
            except json.JSONDecodeError:
                data = {}
        data.update(_jsonable(payload))
        data["updated_at"] = datetime.now(timezone.utc).isoformat()
        path.write_text(json.dumps(data, ensure_ascii=False, indent=2), encoding="utf-8")

    def log_event(self, event: str, **kwargs: Any) -> None:
        if not self.enabled:
            return
        line = {
            "ts": datetime.now(timezone.utc).isoformat(),
            "event": event,
            **_jsonable(kwargs),
        }
        with (self.dir / "events.jsonl").open("a", encoding="utf-8") as f:
            f.write(json.dumps(line, ensure_ascii=False) + "\n")

    def log_reset(self, obs: dict[str, Any], remote: Any = None) -> None:
        if not self.enabled:
            return
        self.log_event(
            "reset",
            robo_name=obs.get("robo_name"),
            remote=str(remote) if remote is not None else None,
        )

    def log_infer(
        self,
        obs: dict[str, Any],
        action: dict[str, Any],
        *,
        infer_ms: float,
        remote: Any = None,
        error: str | None = None,
    ) -> Path | None:
        if not self.enabled:
            return None
        self._step += 1
        step_dir = self.steps_dir / f"{self._step:04d}"
        step_dir.mkdir(parents=True, exist_ok=True)
        img_dir = step_dir / "images"
        img_dir.mkdir(exist_ok=True)

        state = obs.get("observation.state")
        state_arr = np.asarray(state, dtype=np.float32) if state is not None else np.zeros(0)
        np.save(step_dir / "obs_state.npy", state_arr)

        image_shapes: dict[str, list[int]] = {}
        for key, val in obs.items():
            if not isinstance(key, str) or "image" not in key.lower():
                continue
            if not isinstance(val, np.ndarray):
                continue
            arr = np.asarray(val)
            name = key.split(".")[-1]
            image_shapes[name] = list(arr.shape)
            if self.save_images and arr.ndim == 3:
                # client sends HWC RGB uint8; also tolerate CHW float
                if arr.shape[0] in (1, 3) and arr.shape[-1] not in (1, 3):
                    hwc = np.transpose(arr, (1, 2, 0))
                else:
                    hwc = arr
                if hwc.dtype != np.uint8:
                    hwc = np.clip(hwc * (255.0 if hwc.max() <= 1.5 else 1.0), 0, 255).astype(
                        np.uint8
                    )
                bgr = cv2.cvtColor(hwc, cv2.COLOR_RGB2BGR) if hwc.shape[-1] == 3 else hwc
                cv2.imwrite(
                    str(img_dir / f"{name}.jpg"),
                    bgr,
                    [int(cv2.IMWRITE_JPEG_QUALITY), self.jpeg_quality],
                )

        action_keys: dict[str, Any] = {}
        merged_parts: list[np.ndarray] = []
        preferred = [
            "action.arm.position",
            "action.effector.position",
            "action.hand.position",
        ]
        ordered = [k for k in preferred if k in action] or [
            k for k in action.keys() if isinstance(k, str) and k.startswith("action.")
        ]
        for k in ordered:
            arr = np.asarray(action[k])
            safe = k.replace(".", "_")
            np.save(step_dir / f"action_{safe}.npy", arr.astype(np.float32))
            action_keys[k] = {"shape": list(arr.shape), "dtype": str(arr.dtype)}
            if arr.ndim == 2:
                merged_parts.append(arr.astype(np.float32))
        if merged_parts:
            merged = np.concatenate(merged_parts, axis=-1)
            np.save(step_dir / "action_chunk_merged.npy", merged)
        else:
            merged = None

        # timing dict may be nested in action after server wraps it
        timing = action.get("server_timing") if isinstance(action, dict) else None

        meta = {
            "step": self._step,
            "task": obs.get("task"),
            "control_round": obs.get("control_round"),
            "control_max_rounds": obs.get("control_max_rounds"),
            "infer_ms": infer_ms,
            "remote": str(remote) if remote is not None else None,
            "state": state_arr.tolist() if state_arr.size <= 64 else f"<len={state_arr.size}>",
            "image_shapes": image_shapes,
            "action_keys": action_keys,
            "action_preview": (
                merged[:3].astype(np.float64).tolist() if merged is not None else None
            ),
            "server_timing": _jsonable(timing) if timing is not None else None,
            "error": error,
            "ts": datetime.now(timezone.utc).isoformat(),
        }
        (step_dir / "meta.json").write_text(
            json.dumps(meta, ensure_ascii=False, indent=2), encoding="utf-8"
        )
        (step_dir / "obs_summary.json").write_text(
            json.dumps(
                {
                    "task": obs.get("task"),
                    "state": state_arr.tolist(),
                    "image_shapes": image_shapes,
                    "extra_keys": [
                        k
                        for k in obs.keys()
                        if k
                        not in {
                            "observation.state",
                            "observation.images.top",
                            "observation.images.left",
                            "observation.images.right",
                            "task",
                        }
                    ],
                },
                ensure_ascii=False,
                indent=2,
            ),
            encoding="utf-8",
        )
        self.log_event(
            "infer",
            step=self._step,
            task=obs.get("task"),
            round=obs.get("control_round"),
            infer_ms=infer_ms,
            error=error,
        )
        return step_dir

    def close(self, **kwargs: Any) -> None:
        if not self.enabled:
            return
        self.write_session({"status": "closed", "n_steps": self._step, **kwargs})
        if self._log_handler is not None:
            logging.getLogger().removeHandler(self._log_handler)
            self._log_handler = None
        if self._orig_stdout is not None:
            sys.stdout = self._orig_stdout
        if self._orig_stderr is not None:
            sys.stderr = self._orig_stderr
        if self._console_fp is not None:
            self._console_fp.close()
            self._console_fp = None
