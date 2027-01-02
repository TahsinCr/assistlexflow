from __future__ import annotations

import asyncio
import ctypes
from ctypes import byref, c_void_p
from threading import RLock
from typing import Any

from ._native import (
    AlfResourceUsage,
    AlfServerConfig,
    check,
    configure_cuda_backend_env,
    cstr_opt,
    find_bundled_server,
    lib,
    serialized,
)
from .types import ResourceUsage, ServerConfig, ServerState

_REASONING_MAP = {"auto": 0, "on": 1, "off": 2}
_STATE_MAP = {
    0: ServerState.STOPPED,
    1: ServerState.LOADING,
    2: ServerState.WARM,
    3: ServerState.IDLE_UNLOADED,
    4: ServerState.FAILED,
}


def _to_c_server_config(config: ServerConfig) -> tuple[AlfServerConfig, list[bytes]]:
    keep: list[bytes] = []

    def _keep(val: str | None) -> bytes | None:
        b = cstr_opt(val)
        if b is not None:
            keep.append(b)
        return b

    c_cfg = lib().alf_server_config_default()
    c_cfg.model = _keep(config.model)
    server_bin = config.server if config.server is not None else find_bundled_server()
    c_cfg.server = _keep(server_bin)
    c_cfg.alias = _keep(config.alias)
    c_cfg.device = _keep(config.device)
    c_cfg.port = int(config.port)
    c_cfg.context = int(config.context)
    c_cfg.parallel = int(config.parallel)
    c_cfg.threads = 0 if config.threads is None else int(config.threads)
    if config.reasoning not in _REASONING_MAP:
        raise ValueError(f"Unsupported reasoning mode: {config.reasoning}")
    c_cfg.reasoning = _REASONING_MAP[config.reasoning]
    c_cfg.auto_scale = int(bool(config.auto_scale))
    c_cfg.n_gpu_layers = _keep(config.n_gpu_layers)
    c_cfg.cache_type_k = _keep(config.cache_type_k)
    c_cfg.cache_type_v = _keep(config.cache_type_v)
    c_cfg.fit = _keep(config.fit)
    c_cfg.flash_attn = _keep(config.flash_attn)
    c_cfg.spec_type = _keep(config.spec_type)
    c_cfg.draft_model = _keep(config.draft_model)
    c_cfg.draft_n_max = 0 if config.draft_n_max is None else int(config.draft_n_max)
    c_cfg.batch_size = 0 if config.batch_size is None else int(config.batch_size)
    c_cfg.ubatch_size = 0 if config.ubatch_size is None else int(config.ubatch_size)
    c_cfg.kv_unified = int(bool(config.kv_unified))
    c_cfg.no_mmap = int(bool(config.no_mmap))
    c_cfg.mlock = int(bool(config.mlock))
    c_cfg.no_kv_offload = int(bool(config.no_kv_offload))
    c_cfg.oom_score_adj = -1001 if config.oom_score_adj is None else int(config.oom_score_adj)
    c_cfg.auto_provision_server = int(bool(config.auto_provision_server))
    return c_cfg, keep


class LocalServer:
    def __init__(self, config: ServerConfig) -> None:
        self._lock = RLock()
        c_cfg, _keep = _to_c_server_config(config)
        self._handle = c_void_p()
        check(lib().alf_server_create(byref(c_cfg), byref(self._handle)))

    @serialized
    def start(self, log_file: str | None = None) -> None:
        if not self._handle.value:
            raise RuntimeError("LocalServer is closed")
        configure_cuda_backend_env()
        check(lib().alf_server_start(self._handle, cstr_opt(log_file)))

    @serialized
    def wait_ready(self, timeout_ms: int = 300000) -> bool:
        if not self._handle.value:
            return False
        return bool(lib().alf_server_wait_ready(self._handle, int(timeout_ms)))

    @serialized
    def is_running(self) -> bool:
        if not self._handle.value:
            return False
        return bool(lib().alf_server_is_running(self._handle))

    @serialized
    def stop(self, graceful_timeout_ms: int = 10000) -> None:
        if getattr(self, "_handle", None) and self._handle.value:
            lib().alf_server_stop(self._handle, int(graceful_timeout_ms))

    @serialized
    def unload(self, graceful_timeout_ms: int = 10000) -> None:
        if not self._handle.value:
            raise RuntimeError("LocalServer is closed")
        check(lib().alf_server_unload(self._handle, int(graceful_timeout_ms)))

    @serialized
    def ensure_loaded(self, timeout_ms: int = 300000) -> None:
        if not self._handle.value:
            raise RuntimeError("LocalServer is closed")
        configure_cuda_backend_env()
        check(lib().alf_server_ensure_loaded(self._handle, int(timeout_ms)))

    @serialized
    def switch_model(self, new_config: ServerConfig, timeout_ms: int = 300000) -> None:
        if not self._handle.value:
            raise RuntimeError("LocalServer is closed")
        configure_cuda_backend_env()
        c_cfg, _keep = _to_c_server_config(new_config)
        check(lib().alf_server_switch_model(self._handle, byref(c_cfg), int(timeout_ms)))

    @serialized
    def touch_activity(self) -> None:
        if getattr(self, "_handle", None) and self._handle.value:
            lib().alf_server_touch_activity(self._handle)

    @serialized
    def close(self) -> None:
        if getattr(self, "_handle", None) and self._handle.value:
            lib().alf_server_stop(self._handle, 3000)
            lib().alf_server_free(self._handle)
            self._handle = c_void_p()

    def __del__(self) -> None:
        try:
            self.close()
        except Exception:
            pass

    def __enter__(self) -> LocalServer:
        self.start()
        return self

    def __exit__(self, *_args: Any) -> None:
        self.close()

    async def __aenter__(self) -> LocalServer:
        await self.astart()
        return self

    async def __aexit__(self, *_args: Any) -> None:
        await self.aclose()

    async def astart(self, log_file: str | None = None) -> None:
        await asyncio.to_thread(self.start, log_file)

    async def await_ready(self, timeout_ms: int = 300000) -> bool:
        return await asyncio.to_thread(self.wait_ready, timeout_ms)

    async def astop(self, graceful_timeout_ms: int = 10000) -> None:
        await asyncio.to_thread(self.stop, graceful_timeout_ms)

    async def aunload(self, graceful_timeout_ms: int = 10000) -> None:
        await asyncio.to_thread(self.unload, graceful_timeout_ms)

    async def aensure_loaded(self, timeout_ms: int = 300000) -> None:
        await asyncio.to_thread(self.ensure_loaded, timeout_ms)

    async def aswitch_model(self, new_config: ServerConfig, timeout_ms: int = 300000) -> None:
        await asyncio.to_thread(self.switch_model, new_config, timeout_ms)

    async def aclose(self) -> None:
        await asyncio.to_thread(self.close)

    @property
    @serialized
    def state(self) -> ServerState:
        if not self._handle.value:
            return ServerState.STOPPED
        raw = int(lib().alf_server_state(self._handle))
        return _STATE_MAP.get(raw, ServerState.FAILED)

    @property
    @serialized
    def port(self) -> int:
        if not self._handle.value:
            return 0
        return int(lib().alf_server_port(self._handle))

    @property
    @serialized
    def base_url(self) -> str:
        if not self._handle.value:
            return ""
        buf = ctypes.create_string_buffer(128)
        check(lib().alf_server_base_url(self._handle, buf, 128))
        return buf.value.decode("utf-8")

    @property
    @serialized
    def active_backend(self) -> str:
        if not self._handle.value:
            return ""
        buf = ctypes.create_string_buffer(64)
        check(lib().alf_server_active_backend(self._handle, buf, 64))
        return buf.value.decode("utf-8")

    @serialized
    def resource_usage(self) -> ResourceUsage:
        if not self._handle.value:
            raise RuntimeError("LocalServer is closed")
        raw = AlfResourceUsage()
        raw.struct_size = ctypes.sizeof(raw)
        check(lib().alf_server_get_resource_usage(self._handle, byref(raw)))
        return ResourceUsage(
            state=_STATE_MAP.get(int(raw.state), ServerState.FAILED),
            rss_mb=int(raw.rss_mb),
            estimated_vram_mb=int(raw.estimated_vram_mb),
            vram_budget_mb=int(raw.vram_budget_mb),
            active_threads=int(raw.active_threads),
            vram_budget_is_advisory=bool(raw.vram_budget_is_advisory),
            idle_elapsed_ms=int(raw.idle_elapsed_ms),
        )
