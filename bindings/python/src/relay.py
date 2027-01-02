from __future__ import annotations

import asyncio
from ctypes import byref, c_void_p
from threading import RLock
from typing import TYPE_CHECKING, Any

from ._native import AlfRelayStats, check, cstr_opt, lib, serialized
from .optimizer import to_c_opt_config
from .types import RelayConfig, RelayStats

if TYPE_CHECKING:
    from .server import LocalServer


class RelayServer:
    def __init__(self, config: RelayConfig | None = None) -> None:
        self._lock = RLock()
        cfg = config or RelayConfig()
        c_cfg = lib().alf_relay_config_default()
        up_b = cstr_opt(cfg.upstream)
        if up_b is not None:
            c_cfg.upstream = up_b
        c_cfg.port = int(cfg.port)
        c_cfg.max_connections = int(cfg.max_connections)
        c_cfg.max_body_bytes = int(cfg.max_body_bytes)
        c_cfg.timeout_ms = int(cfg.timeout_ms)
        c_cfg.emit_stats_headers = int(bool(cfg.emit_stats_headers))
        c_cfg.enable_repetition_guard = int(bool(cfg.enable_repetition_guard))
        opt_c, _opt_keepalive = to_c_opt_config(cfg.optimization)
        c_cfg.optimization = opt_c

        self._handle = c_void_p()
        check(lib().alf_relay_create(byref(c_cfg), byref(self._handle)))

    @serialized
    def attach_server(self, server: LocalServer | None) -> None:
        if not self._handle.value:
            raise RuntimeError("RelayServer is closed")
        srv_h = server._handle if (server is not None and server._handle.value) else None
        lib().alf_relay_attach_server(self._handle, srv_h)

    @serialized
    def start(self) -> None:
        if not self._handle.value:
            raise RuntimeError("RelayServer is closed")
        check(lib().alf_relay_start(self._handle))

    @serialized
    def stop(self) -> None:
        if getattr(self, "_handle", None) and self._handle.value:
            lib().alf_relay_stop(self._handle)

    @serialized
    def close(self) -> None:
        if getattr(self, "_handle", None) and self._handle.value:
            lib().alf_relay_stop(self._handle)
            lib().alf_relay_free(self._handle)
            self._handle = c_void_p()

    def __del__(self) -> None:
        try:
            self.close()
        except Exception:
            pass

    def __enter__(self) -> RelayServer:
        self.start()
        return self

    def __exit__(self, *_args: Any) -> None:
        self.close()

    async def __aenter__(self) -> RelayServer:
        await self.astart()
        return self

    async def __aexit__(self, *_args: Any) -> None:
        await self.aclose()

    async def astart(self) -> None:
        await asyncio.to_thread(self.start)

    async def astop(self) -> None:
        await asyncio.to_thread(self.stop)

    async def aclose(self) -> None:
        await asyncio.to_thread(self.close)

    @property
    @serialized
    def port(self) -> int:
        if not self._handle.value:
            return 0
        return int(lib().alf_relay_port(self._handle))

    @property
    @serialized
    def base_url(self) -> str:
        return f"http://127.0.0.1:{self.port}/v1"

    @serialized
    def stats(self) -> RelayStats:
        if not self._handle.value:
            raise RuntimeError("RelayServer is closed")
        s = AlfRelayStats()
        check(lib().alf_relay_get_stats(self._handle, byref(s)))
        return RelayStats(
            requests_total=int(s.requests_total),
            requests_active=int(s.requests_active),
            requests_rejected_capacity=int(s.requests_rejected_capacity),
            requests_rejected_size=int(s.requests_rejected_size),
            upstream_errors=int(s.upstream_errors),
            bytes_in_total=int(s.bytes_in_total),
            bytes_out_total=int(s.bytes_out_total),
            bytes_saved_total=int(s.bytes_saved_total),
            tool_outputs_compacted_total=int(s.tool_outputs_compacted_total),
            tool_outputs_deduplicated_total=int(s.tool_outputs_deduplicated_total),
            optimization_us_total=int(s.optimization_us_total),
            streams_aborted_repetition=int(s.streams_aborted_repetition),
        )
