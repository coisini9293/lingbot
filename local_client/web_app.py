#!/usr/bin/env python3
"""本地网页控制台：摄像头预览 + 上/左/右分区 + 对话指令 → AutoDL 闭环推理 → 串口执行。

用法（在你的电脑上）:
  cd local_client
  pip install -r requirements.txt
  copy config.example.yaml config.yaml   # 改 server / serial
  python web_app.py --config config.yaml

浏览器打开 http://127.0.0.1:8787

闭环：收到「拿水杯」后会多轮「拍图 → 云端推理 → 执行动作块」，
直到达到 max_rounds、超时，或点急停。
"""

from __future__ import annotations

import argparse
import base64
import logging
import sys
import threading
import time
from pathlib import Path
from typing import Any

import cv2
import numpy as np
import yaml
from fastapi import FastAPI, HTTPException
from fastapi.middleware.cors import CORSMiddleware
from fastapi.responses import FileResponse
from fastapi.staticfiles import StaticFiles
from pydantic import BaseModel, Field
import uvicorn

from action_utils import (
    Calibration,
    apply_action_to_state,
    merge_action_chunk,
)
from cameras import crop_frame_regions
from policy_ws import PolicyClient, build_policy_uri
from run_logger import RunLogger
from serial_device import DeviceSerial

logging.basicConfig(
    level=logging.INFO,
    format="%(asctime)s %(levelname)s %(message)s",
)
logger = logging.getLogger("web_app")

STATIC_DIR = Path(__file__).resolve().parent / "static"


def load_config(path: Path) -> dict[str, Any]:
    with path.open(encoding="utf-8") as f:
        return yaml.safe_load(f)


def format_task(text: str, prefix: str) -> str:
    text = text.strip()
    if not text:
        raise ValueError("指令不能为空")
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
    if force_task:
        return force_task.strip()
    if not user_text.strip():
        return default_task
    return format_task(user_text, task_prefix)


def decode_image_b64(image_b64: str) -> np.ndarray:
    raw = base64.b64decode(image_b64)
    arr = np.frombuffer(raw, dtype=np.uint8)
    bgr = cv2.imdecode(arr, cv2.IMREAD_COLOR)
    if bgr is None:
        raise ValueError("无法解码图片，请确认浏览器已开启摄像头")
    return bgr


class Regions(BaseModel):
    top_ratio: float = Field(0.5, ge=0.05, le=0.95)
    mid_x: float = Field(0.5, ge=0.05, le=0.95)


class CommandRequest(BaseModel):
    text: str
    image_b64: str
    regions: Regions | None = None


class StepRequest(BaseModel):
    """闭环中的单步：本机抓一帧 → 云端推理 → 执行一小段动作。"""

    text: str
    image_b64: str
    round: int = Field(1, ge=1)
    max_rounds: int = Field(30, ge=1, le=500)
    regions: Regions | None = None


class AppState:
    def __init__(self, cfg: dict[str, Any]) -> None:
        self.cfg = cfg
        self.lock = threading.Lock()
        self.busy = False
        self.stop_requested = False
        self.task: str | None = None
        self.round = 0
        self.max_rounds = int(cfg.get("control", {}).get("max_rounds", 30))
        self.task_deadline: float | None = None
        self.last_message = ""
        self.state = np.zeros(11, dtype=np.float32)
        cam_cfg = cfg.get("camera", {})
        self.regions = Regions(
            top_ratio=float(cam_cfg.get("top_ratio", 0.5)),
            mid_x=float(cam_cfg.get("mid_x", 0.5)),
        )
        ctrl = cfg.get("control", {}) or {}
        self.task_prefix = str(ctrl.get("task_prefix", "完成任务："))
        self.default_task = str(ctrl.get("task", "完成任务：free_motion"))
        force = ctrl.get("force_task")
        self.force_task = str(force).strip() if force else None
        self.hz = float(ctrl.get("hz", 20))
        self.use_length = int(ctrl.get("use_length", 16))
        self.max_task_sec = float(ctrl.get("max_task_sec", 180))
        self.state_source = str(ctrl.get("state_source", "auto"))  # auto|serial|tracked|zero
        self.robo_name = str(cfg.get("server", {}).get("robo_name", "data2"))
        self.cal = Calibration(cfg["calibration"])
        self.device = DeviceSerial(cfg["serial"])
        # 训练空间：标定零位 relative_rad=0；串口侧对应 baseline ADC/舵机中位
        self.state = self.cal.baseline_state11()
        self.state_origin = "baseline_zero"
        self.device.last_arm_adc = np.asarray(
            cfg["calibration"]["arm_baseline_adc"], dtype=np.int32
        )
        self.device.last_hand_servo = np.asarray(
            cfg["calibration"]["hand_baseline_servo"], dtype=np.int32
        )
        self.policy: PolicyClient | None = None
        self.policy_error: str | None = None
        log_cfg = cfg.get("logging", {}) or {}
        raw_root = log_cfg.get("root", "runs")
        run_root = Path(raw_root)
        if not run_root.is_absolute():
            run_root = Path(__file__).resolve().parent / run_root
        self.run_log = RunLogger(
            run_root,
            enabled=bool(log_cfg.get("enabled", True)),
            save_images=bool(log_cfg.get("save_images", True)),
            tee_console=bool(log_cfg.get("tee_console", True)),
        )
        self.run_log.write_session(
            {
                "mode": "web_app",
                "server": cfg.get("server"),
                "serial_dry_run": bool(cfg.get("serial", {}).get("dry_run")),
                "force_task": self.force_task,
                "default_task": self.default_task,
                "state_source": self.state_source,
                "robo_name": self.robo_name,
                "run_dir": str(self.run_log.dir) if self.run_log.enabled else None,
            }
        )
        self._connect_policy()
        self.refresh_state(reason="startup")

    def _connect_policy(self, *, retries: int = 3) -> None:
        uri = build_policy_uri(self.cfg["server"])
        try:
            self.policy = PolicyClient.from_uri(uri, connect_retries=retries)
            self.policy.reset(self.robo_name)
            self.device.set_policy_mode()
            self.policy_error = None
            logger.info("Policy ready: %s", uri)
        except Exception as exc:  # noqa: BLE001 — surface to UI
            self.policy = None
            self.policy_error = str(exc)
            logger.exception("Policy connect failed: %s", exc)

    def status(self) -> dict[str, Any]:
        remaining = None
        if self.task_deadline is not None:
            remaining = max(0.0, self.task_deadline - time.time())
        return {
            "ok": True,
            "busy": self.busy,
            "stop_requested": self.stop_requested,
            "task": self.task,
            "round": self.round,
            "max_rounds": self.max_rounds,
            "max_task_sec": self.max_task_sec,
            "remaining_sec": remaining,
            "last_message": self.last_message,
            "policy_ready": self.policy is not None,
            "policy_error": self.policy_error,
            "policy_uri": build_policy_uri(self.cfg["server"]),
            "serial_ready": True,
            "dry_run": bool(self.cfg.get("serial", {}).get("dry_run", False)),
            "regions": self.regions.model_dump(),
            "state_dim": int(self.state.shape[0]),
            "state_origin": self.state_origin,
            "state_preview": [round(float(x), 4) for x in self.state.tolist()],
            "state_source": self.state_source,
            "force_task": self.force_task,
            "run_dir": str(self.run_log.dir) if self.run_log.enabled else None,
        }

    def refresh_state(self, *, reason: str = "") -> np.ndarray:
        """刷新 observation.state，与训练 11 维 relative_rad 对齐。

        auto: 优先串口 STATE?；失败则保留上一目标 / 标定零位
        serial: 强制串口
        tracked: 只用本机跟踪的上一目标（execute 后已写入 self.state）
        zero: 强制标定零位
        """
        src = self.state_source
        if src == "zero":
            self.state = self.cal.baseline_state11()
            self.state_origin = "forced_zero"
            logger.info("state refresh(%s): forced zero", reason)
            return self.state

        if src == "tracked":
            self.state_origin = "tracked"
            return self.state

        want_serial = src in ("auto", "serial")
        if want_serial and not self.device.dry_run:
            adc = self.device.query_arm_adc()
            servo = self.device.query_hand_servo()
            if adc is not None and servo is not None:
                self.state = self.cal.pack_state11(adc14=adc, servo4=servo)
                self.state_origin = "serial"
                logger.info(
                    "state refresh(%s): serial | %s",
                    reason,
                    np.array2string(self.state, precision=3, separator=","),
                )
                return self.state
            if src == "serial":
                logger.warning(
                    "state refresh(%s): serial failed, keep tracked %s",
                    reason,
                    self.state_origin,
                )

        # dry_run 或串口失败：用最近下发 ADC/舵机反算（与 execute 目标一致）
        if np.any(self.device.last_arm_adc) or np.any(
            self.device.last_hand_servo != 2000
        ):
            self.state = self.cal.pack_state11(
                adc14=self.device.last_arm_adc,
                servo4=self.device.last_hand_servo,
            )
            self.state_origin = "last_command"
        else:
            self.state = self.cal.baseline_state11()
            self.state_origin = "baseline_zero"
        logger.info(
            "state refresh(%s): %s | %s",
            reason,
            self.state_origin,
            np.array2string(self.state, precision=3, separator=","),
        )
        return self.state

    def request_stop(self, reason: str = "用户急停") -> None:
        self.stop_requested = True
        self.last_message = reason
        logger.info("stop requested: %s", reason)
        self.run_log.log_event("estop", reason=reason, round=self.round, task=self.task)
        try:
            self.device.estop()
        except Exception:  # noqa: BLE001
            logger.exception("estop failed")

    def execute_chunk(self, action_chunk: np.ndarray) -> None:
        dt = 1.0 / max(self.hz, 1e-3)
        cur = np.asarray(self.state, dtype=np.float32)
        for step in action_chunk:
            if self.stop_requested:
                break
            cur = apply_action_to_state(cur, step)  # absolute target after unapply
            right = cur[0:7]
            hand = cur[7:11]
            adc = self.cal.rad_to_arm_adc(right)
            servo = self.cal.rad_to_hand_servo(hand)
            self.device.send_arm_adc(adc)
            self.device.send_hand_servo(servo)
            time.sleep(dt)
        self.state = cur

    def begin_task(self, text: str, regions: Regions | None, max_rounds: int | None) -> str:
        if self.policy is None:
            raise RuntimeError(
                f"尚未连上 AutoDL 推理服务: {self.policy_error or 'unknown'}"
            )
        if regions is not None:
            self.regions = regions
        task = resolve_task_for_model(
            text,
            default_task=self.default_task,
            task_prefix=self.task_prefix,
            force_task=self.force_task,
        )
        self.stop_requested = False
        self.task = task
        self.round = 0
        if max_rounds is not None:
            self.max_rounds = int(max_rounds)
        self.task_deadline = time.time() + self.max_task_sec
        self.last_message = f"开始任务「{task}」，最多 {self.max_rounds} 轮 / {self.max_task_sec:.0f}s"
        self.device.set_policy_mode()
        self.refresh_state(reason="task_start")
        self.run_log.log_event(
            "task_start",
            task=task,
            user_text=text,
            max_rounds=self.max_rounds,
            max_task_sec=self.max_task_sec,
            state_origin=self.state_origin,
            state=self.state.tolist(),
        )
        logger.info("%s | state_origin=%s", self.last_message, self.state_origin)
        return task

    def run_step(self, req: StepRequest) -> dict[str, Any]:
        """执行闭环中的一轮：当前画面 → AutoDL → 执行动作块。"""
        if self.policy is None:
            raise RuntimeError(
                f"尚未连上 AutoDL 推理服务: {self.policy_error or 'unknown'}"
            )
        if self.stop_requested:
            self.run_log.log_event("step_skip", reason="stopped", round=self.round)
            return {
                "ok": True,
                "done": True,
                "reason": "stopped",
                "message": self.last_message or "已停止",
                "round": self.round,
                "max_rounds": req.max_rounds,
            }
        if self.task_deadline is not None and time.time() >= self.task_deadline:
            self.last_message = "达到任务最长时长，结束"
            self.run_log.log_event("step_skip", reason="timeout", round=self.round)
            return {
                "ok": True,
                "done": True,
                "reason": "timeout",
                "message": self.last_message,
                "round": self.round,
                "max_rounds": req.max_rounds,
            }

        regions = req.regions or self.regions
        self.regions = regions
        task = self.task or resolve_task_for_model(
            req.text,
            default_task=self.default_task,
            task_prefix=self.task_prefix,
            force_task=self.force_task,
        )
        self.task = task
        self.max_rounds = int(req.max_rounds)
        self.round = int(req.round)

        # 每轮推理前刷新 state，避免一直喂全 0
        self.refresh_state(reason=f"round_{self.round}")

        step_dir = self.run_log.begin_step(
            user_text=req.text, task=task, round_idx=self.round
        )
        bgr = decode_image_b64(req.image_b64)
        views = crop_frame_regions(bgr, regions.top_ratio, regions.mid_x)
        images = {k: cv2.cvtColor(v, cv2.COLOR_BGR2RGB) for k, v in views.items()}
        obs = {
            "observation.images.top": images["top"],
            "observation.images.left": images["left"],
            "observation.images.right": images["right"],
            "observation.state": np.asarray(self.state, dtype=np.float32),
            "task": task,
            "control_round": self.round,
            "control_max_rounds": self.max_rounds,
        }
        self.run_log.save_observation(step_dir, obs)
        logger.info(
            "闭环第 %s/%s 轮 → AutoDL | task=%s | state_origin=%s",
            self.round,
            self.max_rounds,
            task,
            self.state_origin,
        )
        self.device.clear_tx_log()
        t0 = time.time()
        try:
            result = self.policy.infer(obs)
        except Exception as exc:
            self.run_log.end_step(
                step_dir, ok=False, error=str(exc), round=self.round
            )
            self.run_log.log_event("infer_error", error=str(exc), round=self.round)
            raise
        infer_s = time.time() - t0
        chunk = merge_action_chunk(result)
        if chunk.ndim != 2:
            raise RuntimeError(f"unexpected action shape {chunk.shape}")
        chunk = chunk[: self.use_length]
        self.run_log.save_action(step_dir, result, chunk, infer_sec=infer_s)
        if self.stop_requested:
            self.last_message = "推理完成后收到急停，跳过执行"
            self.run_log.save_serial_tx(step_dir, self.device.pop_tx_log())
            self.run_log.end_step(
                step_dir, ok=True, skipped_exec=True, reason="stopped", round=self.round
            )
            return {
                "ok": True,
                "done": True,
                "reason": "stopped",
                "message": self.last_message,
                "round": self.round,
                "max_rounds": self.max_rounds,
                "infer_sec": infer_s,
            }
        self.execute_chunk(chunk)
        # 执行后用「刚下发的目标」作为下一帧 state（与 unapply 绝对角一致）
        self.state_origin = "tracked_after_exec"
        self.run_log.save_serial_tx(step_dir, self.device.pop_tx_log())
        done = self.round >= self.max_rounds or self.stop_requested
        reason = "max_rounds" if self.round >= self.max_rounds else (
            "stopped" if self.stop_requested else "continue"
        )
        self.last_message = (
            f"第 {self.round}/{self.max_rounds} 轮完成 "
            f"(推理 {infer_s:.1f}s, 动作 {list(chunk.shape)}, state={self.state_origin})"
        )
        self.run_log.end_step(
            step_dir,
            ok=True,
            done=done,
            reason=reason,
            round=self.round,
            state_after=self.state.tolist(),
            state_origin=self.state_origin,
        )
        logger.info("%s done=%s", self.last_message, done)
        return {
            "ok": True,
            "done": done,
            "reason": reason,
            "message": self.last_message,
            "task": task,
            "round": self.round,
            "max_rounds": self.max_rounds,
            "infer_sec": infer_s,
            "action_shape": list(chunk.shape),
            "state_origin": self.state_origin,
            "run_dir": str(self.run_log.dir) if self.run_log.enabled else None,
        }

    def run_command(self, req: CommandRequest) -> dict[str, Any]:
        """兼容旧接口：只跑一轮（不推荐）。"""
        step = StepRequest(
            text=req.text,
            image_b64=req.image_b64,
            round=1,
            max_rounds=1,
            regions=req.regions,
        )
        self.begin_task(req.text, req.regions, max_rounds=1)
        out = self.run_step(step)
        out["message"] = f"单轮执行「{out.get('task')}」: {out.get('message')}"
        return out

    def close(self) -> None:
        self.stop_requested = True
        try:
            self.device.estop()
        except Exception:  # noqa: BLE001
            pass
        self.device.close()
        if self.policy is not None:
            self.policy.close()
        self.run_log.close()


def create_app(runtime: AppState) -> FastAPI:
    app = FastAPI(title="Lingbot Local Web Control", version="1.1.0")
    app.add_middleware(
        CORSMiddleware,
        allow_origins=["*"],
        allow_credentials=True,
        allow_methods=["*"],
        allow_headers=["*"],
    )

    @app.get("/api/health")
    def health() -> dict[str, Any]:
        return {"ok": True, "service": "local_web_control"}

    @app.get("/api/status")
    def status() -> dict[str, Any]:
        return runtime.status()

    @app.put("/api/regions")
    def put_regions(regions: Regions) -> dict[str, Any]:
        runtime.regions = regions
        return {"ok": True, "regions": regions.model_dump()}

    @app.post("/api/estop")
    def estop() -> dict[str, Any]:
        runtime.request_stop("用户急停")
        with runtime.lock:
            runtime.busy = False
        return {"ok": True, "message": "已急停并请求结束当前任务"}

    @app.post("/api/reconnect")
    def reconnect() -> dict[str, Any]:
        runtime._connect_policy()
        st = runtime.status()
        if not st["policy_ready"]:
            raise HTTPException(status_code=503, detail=st["policy_error"] or "reconnect failed")
        return st

    @app.post("/api/task/start")
    def task_start(req: CommandRequest) -> dict[str, Any]:
        with runtime.lock:
            if runtime.busy:
                raise HTTPException(status_code=409, detail="上一条任务仍在执行，请稍候或点急停")
            runtime.busy = True
        try:
            task = runtime.begin_task(req.text, req.regions, max_rounds=runtime.max_rounds)
            return {
                "ok": True,
                "task": task,
                "max_rounds": runtime.max_rounds,
                "max_task_sec": runtime.max_task_sec,
                "message": runtime.last_message,
            }
        except Exception as exc:  # noqa: BLE001
            with runtime.lock:
                runtime.busy = False
            logger.exception("task start failed")
            raise HTTPException(status_code=500, detail=str(exc)) from exc

    @app.post("/api/task/step")
    def task_step(req: StepRequest) -> dict[str, Any]:
        try:
            out = runtime.run_step(req)
            if out.get("done"):
                with runtime.lock:
                    runtime.busy = False
            return out
        except Exception as exc:  # noqa: BLE001
            with runtime.lock:
                runtime.busy = False
            logger.exception("task step failed")
            raise HTTPException(status_code=500, detail=str(exc)) from exc

    @app.post("/api/task/finish")
    def task_finish() -> dict[str, Any]:
        with runtime.lock:
            runtime.busy = False
        runtime.last_message = runtime.last_message or "任务结束"
        logger.info("task finish: %s", runtime.last_message)
        return {"ok": True, "message": runtime.last_message, "round": runtime.round}

    @app.post("/api/command")
    def command(req: CommandRequest) -> dict[str, Any]:
        with runtime.lock:
            if runtime.busy:
                raise HTTPException(status_code=409, detail="上一条指令仍在执行，请稍候")
            runtime.busy = True
        try:
            return runtime.run_command(req)
        except HTTPException:
            raise
        except Exception as exc:  # noqa: BLE001
            logger.exception("command failed")
            raise HTTPException(status_code=500, detail=str(exc)) from exc
        finally:
            with runtime.lock:
                runtime.busy = False

    @app.get("/")
    def index() -> FileResponse:
        return FileResponse(STATIC_DIR / "index.html")

    if STATIC_DIR.exists():
        app.mount("/static", StaticFiles(directory=str(STATIC_DIR)), name="static")
    return app


def main() -> int:
    parser = argparse.ArgumentParser(description="Lingbot local web controller")
    parser.add_argument(
        "--config",
        type=Path,
        default=Path(__file__).resolve().parent / "config.yaml",
    )
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=8787)
    args = parser.parse_args()
    if not args.config.exists():
        example = args.config.with_name("config.example.yaml")
        print(f"缺少 {args.config}，请先复制 {example} 为 config.yaml 并修改")
        return 1

    cfg = load_config(args.config)
    web_cfg = cfg.get("web", {}) or {}
    host = str(web_cfg.get("host", args.host))
    port = int(web_cfg.get("port", args.port))
    if any(a == "--host" for a in sys.argv):
        host = args.host
    if any(a == "--port" for a in sys.argv):
        port = args.port

    runtime = AppState(cfg)
    app = create_app(runtime)
    print(f"打开浏览器访问: http://{host}:{port}")
    print(f"AutoDL 推理地址: {build_policy_uri(cfg['server'])}")
    if runtime.run_log.enabled:
        print(f"本次运行日志目录: {runtime.run_log.dir}")
    print(
        f"闭环: 最多 {runtime.max_rounds} 轮 / {runtime.max_task_sec:.0f}s，"
        "发指令后会持续推理直到结束或急停"
    )
    try:
        uvicorn.run(app, host=host, port=port, log_level="info")
    finally:
        runtime.close()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
