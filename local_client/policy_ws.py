"""WebSocket client talking to AutoDL deploy.py."""

from __future__ import annotations

import logging
import time
from typing import Any

import websockets.sync.client

from msgpack_numpy import Packer, unpackb

logger = logging.getLogger(__name__)


def build_policy_uri(server_cfg: dict[str, Any]) -> str:
    """Build ws/wss URI from config.

    Supported forms in config.yaml:

    - server.url: full URI, e.g. wss://xxx.seetacloud.com:8443
    - server.host + server.port: e.g. 127.0.0.1 + 6006 → ws://127.0.0.1:6006
    - server.use_ssl: true → wss://host:port
    """
    url = server_cfg.get("url")
    if url:
        return str(url).rstrip("/")
    host = str(server_cfg.get("host", "127.0.0.1"))
    port = int(server_cfg.get("port", 6006))
    scheme = "wss" if bool(server_cfg.get("use_ssl", False)) else "ws"
    # AutoDL 自定义服务映射常见为 https://host:8443 → 客户端用 wss://host:8443
    if "seetacloud.com" in host and port in (443, 8443):
        scheme = "wss"
    return f"{scheme}://{host}:{port}"


class PolicyClient:
    """Connect with either a full URI or host+port (backward compatible)."""

    def __init__(
        self,
        host_or_uri: str,
        port: int | None = None,
        *,
        use_ssl: bool = False,
        connect_retries: int = 20,
    ) -> None:
        if port is None:
            self._uri = str(host_or_uri).rstrip("/")
        else:
            scheme = "wss" if use_ssl else "ws"
            self._uri = f"{scheme}://{host_or_uri}:{int(port)}"
        self._packer = Packer()
        self._ws = None
        self._connect(retries=connect_retries)

    @classmethod
    def from_uri(cls, uri: str, *, connect_retries: int = 20) -> "PolicyClient":
        return cls(uri, connect_retries=connect_retries)

    @classmethod
    def from_host_port(
        cls,
        host: str,
        port: int,
        *,
        use_ssl: bool = False,
        connect_retries: int = 20,
    ) -> "PolicyClient":
        return cls(host, port, use_ssl=use_ssl, connect_retries=connect_retries)

    def _connect(self, *, retries: int) -> None:
        logger.info("Connecting policy server %s ...", self._uri)
        last_err: Exception | None = None
        for attempt in range(max(retries, 1)):
            try:
                self._ws = websockets.sync.client.connect(
                    self._uri,
                    compression=None,
                    max_size=None,
                    open_timeout=15,
                )
                _ = unpackb(self._ws.recv())
                logger.info("Policy server ready")
                return
            except Exception as exc:  # noqa: BLE001
                last_err = exc
                logger.info(
                    "Server not ready (%s), retry %s/%s in 3s...",
                    exc,
                    attempt + 1,
                    retries,
                )
                time.sleep(3)
        raise RuntimeError(f"无法连接推理服务 {self._uri}: {last_err}")

    def reset(self, robo_name: str) -> None:
        assert self._ws is not None
        self._ws.send(self._packer.pack({"reset": True, "robo_name": robo_name}))
        _ = unpackb(self._ws.recv())

    def infer(self, observation: dict[str, Any]) -> dict[str, Any]:
        assert self._ws is not None
        self._ws.send(self._packer.pack(observation))
        response = self._ws.recv()
        if isinstance(response, str):
            raise RuntimeError(response)
        return unpackb(response)

    def close(self) -> None:
        if self._ws is not None:
            self._ws.close()
            self._ws = None
