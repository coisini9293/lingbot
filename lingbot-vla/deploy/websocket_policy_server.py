import asyncio
import http
import logging
import time
import traceback
from typing import Any

import numpy as np

from .msgpack_numpy import Packer, unpackb
import websockets.asyncio.server as _server
import websockets.frames

logger = logging.getLogger(__name__)


def _snapshot_obs_for_log(obs: dict) -> dict:
    """Copy fields needed for logging before policy mutates the observation."""
    out: dict[str, Any] = {}
    for key, val in obs.items():
        if isinstance(val, np.ndarray):
            out[key] = val.copy()
        elif isinstance(val, (str, int, float, bool)) or val is None:
            out[key] = val
        else:
            # keep scalars / simple containers; skip huge nested tensors
            try:
                out[key] = val
            except Exception:  # noqa: BLE001
                out[key] = repr(val)
    return out


class WebsocketPolicyServer:
    """Serves a policy using the websocket protocol. See websocket_client_policy.py for a client implementation.

    Currently only implements the `load` and `infer` methods.
    """

    def __init__(
        self,
        policy,
        host: str = "0.0.0.0",
        port: int | None = None,
        metadata: dict | None = None,
        infer_logger: Any | None = None,
    ) -> None:
        self._policy = policy
        self._host = host
        self._port = port
        self._metadata = metadata or {}
        self._infer_logger = infer_logger
        logging.getLogger("websockets.server").setLevel(logging.INFO)

    def serve_forever(self) -> None:
        asyncio.run(self.run())

    async def run(self):
        async with _server.serve(
            self._handler,
            self._host,
            self._port,
            compression=None,
            max_size=None,
            process_request=_health_check,
        ) as server:
            await server.serve_forever()

    async def _handler(self, websocket: _server.ServerConnection):
        logger.info(f"Connection from {websocket.remote_address} opened")
        packer = Packer()

        await websocket.send(packer.pack(self._metadata))

        prev_total_time = None
        while True:
            try:
                start_time = time.monotonic()
                obs = unpackb(await websocket.recv())

                # 闭环任务：PC 每轮都会打过来，这里持续打印直到客户端不再请求
                if obs.get("reset"):
                    print(
                        f"[TASK] reset robo_name={obs.get('robo_name')}",
                        flush=True,
                    )
                    if self._infer_logger is not None:
                        self._infer_logger.log_reset(obs, remote=websocket.remote_address)
                    obs_snapshot = None
                else:
                    task = obs.get("task", "")
                    round_i = obs.get("control_round", "?")
                    max_r = obs.get("control_max_rounds", "?")
                    print(
                        f"[TASK] round={round_i}/{max_r} START infer | task={task!r}",
                        flush=True,
                    )
                    # policy.infer 会原地改写 observation，落盘前先拷贝输入
                    obs_snapshot = _snapshot_obs_for_log(obs) if self._infer_logger else None

                infer_time = time.monotonic()
                action = self._policy.infer(obs)
                infer_time = time.monotonic() - infer_time

                if not obs.get("reset"):
                    round_i = obs.get("control_round", "?")
                    max_r = obs.get("control_max_rounds", "?")
                    print(
                        f"[TASK] round={round_i}/{max_r} DONE infer_ms={infer_time * 1000:.1f}",
                        flush=True,
                    )
                    if self._infer_logger is not None and obs_snapshot is not None:
                        action = dict(action)
                        action["server_timing"] = {"infer_ms": infer_time * 1000}
                        self._infer_logger.log_infer(
                            obs_snapshot,
                            action,
                            infer_ms=infer_time * 1000,
                            remote=websocket.remote_address,
                        )

                action["server_timing"] = {
                    "infer_ms": infer_time * 1000,
                }
                if prev_total_time is not None:
                    # We can only record the last total time since we also want to include the send time.
                    action["server_timing"]["prev_total_ms"] = prev_total_time * 1000

                await websocket.send(packer.pack(action))
                prev_total_time = time.monotonic() - start_time

            except websockets.ConnectionClosed:
                logger.info(f"Connection from {websocket.remote_address} closed")
                print("[TASK] client disconnected", flush=True)
                if self._infer_logger is not None:
                    self._infer_logger.log_event(
                        "client_disconnected", remote=str(websocket.remote_address)
                    )
                break
            except Exception:
                err = traceback.format_exc()
                snap = locals().get("obs_snapshot") or locals().get("obs")
                if self._infer_logger is not None and isinstance(snap, dict) and not snap.get("reset"):
                    try:
                        self._infer_logger.log_infer(
                            snap,
                            {},
                            infer_ms=0.0,
                            remote=websocket.remote_address,
                            error=err,
                        )
                    except Exception:  # noqa: BLE001
                        logger.exception("failed to log infer error")
                await websocket.send(err)
                await websocket.close(
                    code=websockets.frames.CloseCode.INTERNAL_ERROR,
                    reason="Internal server error. Traceback included in previous frame.",
                )
                raise


def _health_check(connection: _server.ServerConnection, request: _server.Request) -> _server.Response | None:
    if request.path == "/healthz":
        return connection.respond(http.HTTPStatus.OK, "OK\n")
    # Continue with the normal request handling.
    return None
