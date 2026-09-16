"""Session logger: save all intermediate results for each real-robot run."""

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
        return {
            "dtype": str(obj.dtype),
            "shape": list(obj.shape),
            "data": obj.astype(np.float64).reshape(-1).tolist()
            if obj.size <= 4096
            else f"<ndarray size={obj.size} saved in .npy>",
        }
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


class RunLogger:
    """
    Layout:
      runs/<session_id>/
        session.json
        console.log
        steps/
          0001/
            meta.json
            obs_state.npy
            action_chunk.npy
            action_keys.json
            images/top.jpg|left.jpg|right.jpg
            serial_tx.jsonl
    """

    def __init__(
        self,
        root: str | Path,
        *,
        enabled: bool = True,
        save_images: bool = True,
        tee_console: bool = True,
    ) -> None:
        self.enabled = enabled
        self.save_images = save_images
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

    def log_event(self, event: str, **kwargs: Any) -> Path | None:
        if not self.enabled:
            return None
        line = {
            "ts": datetime.now(timezone.utc).isoformat(),
            "event": event,
            **_jsonable(kwargs),
        }
        path = self.dir / "events.jsonl"
        with path.open("a", encoding="utf-8") as f:
            f.write(json.dumps(line, ensure_ascii=False) + "\n")
        return path

    def begin_step(self, *, user_text: str = "", task: str = "", round_idx: int = 0) -> Path:
        self._step += 1
        step_dir = self.steps_dir / f"{self._step:04d}"
        if not self.enabled:
            return step_dir
        step_dir.mkdir(parents=True, exist_ok=True)
        (step_dir / "images").mkdir(exist_ok=True)
        meta = {
            "step": self._step,
            "round": round_idx,
            "user_text": user_text,
            "task": task,
            "started_at": datetime.now(timezone.utc).isoformat(),
        }
        (step_dir / "meta.json").write_text(
            json.dumps(meta, ensure_ascii=False, indent=2), encoding="utf-8"
        )
        self.log_event("step_begin", step=self._step, task=task, user_text=user_text)
        return step_dir

    def save_observation(self, step_dir: Path, obs: dict[str, Any]) -> None:
        if not self.enabled:
            return
        state = np.asarray(obs.get("observation.state", []), dtype=np.float32)
        np.save(step_dir / "obs_state.npy", state)
        summary = {
            "task": obs.get("task"),
            "state": state.tolist(),
            "image_shapes": {},
        }
        for key in ("observation.images.top", "observation.images.left", "observation.images.right"):
            img = obs.get(key)
            if img is None:
                continue
            arr = np.asarray(img)
            name = key.split(".")[-1]
            summary["image_shapes"][name] = list(arr.shape)
            if self.save_images and arr.ndim == 3:
                bgr = cv2.cvtColor(arr, cv2.COLOR_RGB2BGR) if arr.shape[-1] == 3 else arr
                cv2.imwrite(str(step_dir / "images" / f"{name}.jpg"), bgr)
        (step_dir / "obs_summary.json").write_text(
            json.dumps(summary, ensure_ascii=False, indent=2), encoding="utf-8"
        )

    def save_action(
        self,
        step_dir: Path,
        action_dict: dict[str, Any],
        chunk: np.ndarray,
        *,
        infer_sec: float | None = None,
    ) -> None:
        if not self.enabled:
            return
        np.save(step_dir / "action_chunk.npy", np.asarray(chunk, dtype=np.float32))
        keys_payload = {}
        for k, v in action_dict.items():
            arr = np.asarray(v)
            np.save(step_dir / f"action_{k.replace('.', '_')}.npy", arr.astype(np.float32))
            keys_payload[k] = {"shape": list(arr.shape), "dtype": str(arr.dtype)}
        meta_path = step_dir / "meta.json"
        meta = json.loads(meta_path.read_text(encoding="utf-8")) if meta_path.exists() else {}
        meta.update(
            {
                "infer_sec": infer_sec,
                "action_shape": list(np.asarray(chunk).shape),
                "action_keys": keys_payload,
                "action_chunk_preview": np.asarray(chunk, dtype=np.float64)[:3].tolist(),
                "finished_infer_at": datetime.now(timezone.utc).isoformat(),
            }
        )
        meta_path.write_text(json.dumps(meta, ensure_ascii=False, indent=2), encoding="utf-8")
        self.log_event(
            "infer_done",
            step=meta.get("step"),
            infer_sec=infer_sec,
            action_shape=list(np.asarray(chunk).shape),
        )

    def save_serial_tx(self, step_dir: Path, lines: list[str]) -> None:
        if not self.enabled:
            return
        path = step_dir / "serial_tx.jsonl"
        with path.open("a", encoding="utf-8") as f:
            for line in lines:
                f.write(
                    json.dumps(
                        {"ts": datetime.now(timezone.utc).isoformat(), "tx": line},
                        ensure_ascii=False,
                    )
                    + "\n"
                )

    def end_step(self, step_dir: Path, **kwargs: Any) -> None:
        if not self.enabled:
            return
        meta_path = step_dir / "meta.json"
        meta = json.loads(meta_path.read_text(encoding="utf-8")) if meta_path.exists() else {}
        meta.update(_jsonable(kwargs))
        meta["ended_at"] = datetime.now(timezone.utc).isoformat()
        meta_path.write_text(json.dumps(meta, ensure_ascii=False, indent=2), encoding="utf-8")

    def close(self, **kwargs: Any) -> None:
        if not self.enabled:
            return
        self.write_session({"status": "closed", **kwargs, "n_steps": self._step})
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
