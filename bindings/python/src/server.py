from __future__ import annotations

import ctypes
from ctypes import byref, c_void_p
from threading import RLock
from typing import Any

from ._native import (
    check,
    configure_cuda_backend_env,
    cstr_opt,
    find_bundled_server,
    lib,
    serialized,
)
from .types import ServerConfig

_REASONING_MAP = {"auto": 0, "on": 1, "off": 2}


class LocalServer:
    def __init__(self, config: ServerConfig) -> None:
        self._lock = RLock()
        c_cfg = lib().alf_server_config_default()
        c_cfg.model = cstr_opt(config.model)
        server_bin = config.server if config.server is not None else find_bundled_server()
        c_cfg.server = cstr_opt(server_bin)
        c_cfg.alias = cstr_opt(config.alias)
        c_cfg.device = cstr_opt(config.device)
        c_cfg.port = int(config.port)
        c_cfg.context = int(config.context)
        c_cfg.parallel = int(config.parallel)
        c_cfg.threads = 0 if config.threads is None else int(config.threads)
        if config.reasoning not in _REASONING_MAP:
            raise ValueError(f"Unsupported reasoning mode: {config.reasoning}")
        c_cfg.reasoning = _REASONING_MAP[config.reasoning]
        c_cfg.auto_scale = int(bool(config.auto_scale))
        c_cfg.n_gpu_layers = cstr_opt(config.n_gpu_layers)
        c_cfg.cache_type_k = cstr_opt(config.cache_type_k)
        c_cfg.cache_type_v = cstr_opt(config.cache_type_v)
        c_cfg.fit = cstr_opt(config.fit)
        c_cfg.flash_attn = cstr_opt(config.flash_attn)
        c_cfg.spec_type = cstr_opt(config.spec_type)
        c_cfg.draft_model = cstr_opt(config.draft_model)
        c_cfg.draft_n_max = 0 if config.draft_n_max is None else int(config.draft_n_max)
        c_cfg.batch_size = 0 if config.batch_size is None else int(config.batch_size)
        c_cfg.ubatch_size = 0 if config.ubatch_size is None else int(config.ubatch_size)
        c_cfg.kv_unified = int(bool(config.kv_unified))
        c_cfg.no_mmap = int(bool(config.no_mmap))
        c_cfg.mlock = int(bool(config.mlock))
        c_cfg.no_kv_offload = int(bool(config.no_kv_offload))
        c_cfg.oom_score_adj = -1001 if config.oom_score_adj is None else int(config.oom_score_adj)
        c_cfg.auto_provision_server = int(bool(config.auto_provision_server))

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
