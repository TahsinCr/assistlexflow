from __future__ import annotations

import ctypes
import importlib
import importlib.util
import os
import sys
from collections.abc import Callable
from ctypes import (
    CDLL,
    CFUNCTYPE,
    POINTER,
    Structure,
    c_char,
    c_char_p,
    c_int,
    c_int32,
    c_size_t,
    c_uint16,
    c_uint32,
    c_uint64,
    c_void_p,
)
from ctypes.util import find_library
from functools import wraps
from pathlib import Path
from typing import Any, TypeVar, cast

_Method = TypeVar("_Method", bound=Callable[..., Any])


def serialized(method: _Method) -> _Method:
    """Keep close from releasing a handle while ctypes has dropped the GIL."""
    @wraps(method)
    def call(self: Any, *args: Any, **kwargs: Any) -> Any:
        with self._lock:
            return method(self, *args, **kwargs)
    return cast(_Method, call)


EXPECTED_ABI_VERSION = 0x020000
_DLL_DIR_HANDLES: list[object] = []


class AssistLexFlowError(RuntimeError):
    def __init__(self, status: int, message: str) -> None:
        super().__init__(message)
        self.status = status


def _lib_names() -> list[str]:
    if sys.platform == "win32":
        return ["assistlexflow-2.dll", "libassistlexflow-2.dll"]
    if sys.platform == "darwin":
        return ["libassistlexflow.2.dylib", "libassistlexflow.dylib"]
    return ["libassistlexflow.so.2", "libassistlexflow.so"]


def _register_dll_dir(path: Path) -> None:
    if sys.platform == "win32" and hasattr(os, "add_dll_directory") and path.is_dir():
        _DLL_DIR_HANDLES.append(os.add_dll_directory(str(path)))


def _prepend_ld_library_path(paths: list[Path]) -> None:
    if sys.platform == "win32":
        for p in paths:
            _register_dll_dir(p)
        return
    var = "DYLD_LIBRARY_PATH" if sys.platform == "darwin" else "LD_LIBRARY_PATH"
    existing = [x for x in os.environ.get(var, "").split(os.pathsep) if x]
    additions = [str(p) for p in paths if p.is_dir() and str(p) not in existing]
    if additions:
        os.environ[var] = os.pathsep.join([*additions, *existing])


def _find_library() -> str:
    env_path = os.environ.get("ASSISTLEXFLOW_LIB")
    if env_path:
        candidate = Path(env_path).expanduser().resolve()
        if not candidate.is_file():
            raise FileNotFoundError(f"ASSISTLEXFLOW_LIB does not point to a file: {candidate}")
        _register_dll_dir(candidate.parent)
        return str(candidate)

    here = Path(__file__).resolve()
    root = here.parents[3]
    search_dirs = [
        here.parent / "_libs",
        here.parent / "_bin",
        here.parent,
        root / "build" / "package-vulkan",
        root / "build" / "package-vulkan" / "lib",
        root / "build" / "package-cuda",
        root / "build" / "package-cuda" / "lib",
        root / "build" / "package-metal",
        root / "build" / "package-metal" / "lib",
        root / "build" / "sdk",
        root / "build" / "sdk" / "lib",
        root / "build" / "cuda",
        root / "build" / "cuda" / "lib",
        root / "build" / "cpu",
        root / "build" / "cpu" / "lib",
        root / "build",
        root / "install" / "lib",
        Path("/usr/local/lib"),
        Path("/usr/lib"),
    ]
    for d in search_dirs:
        for name in _lib_names():
            cand = d / name
            if cand.is_file():
                _register_dll_dir(d)
                return str(cand)

    installed = find_library("assistlexflow")
    if installed:
        return installed

    raise RuntimeError(
        "Could not locate libassistlexflow shared library. "
        "Build with -DALF_BUILD_SHARED=ON or set ASSISTLEXFLOW_LIB=/path/to/libassistlexflow.so"
    )


def find_bundled_server() -> str | None:
    here = Path(__file__).resolve()
    exe_name = "llama-server.exe" if sys.platform == "win32" else "llama-server"
    for cand in (here.parent / "_bin" / exe_name, here.parent / "bin" / exe_name):
        if cand.is_file():
            if sys.platform != "win32" and not os.access(cand, os.X_OK):
                try:
                    os.chmod(cand, cand.stat().st_mode | 0o755)
                except OSError:
                    pass
            return str(cand)
    return None


def configure_cuda_backend_env() -> None:
    """Expose optional assistlexflow-cuda backend and pip nvidia-* CUDA libs to llama-server."""
    if not os.environ.get("GGML_BACKEND_PATH"):
        try:
            spec = importlib.util.find_spec("assistlexflow_cuda")
        except ModuleNotFoundError:
            spec = None
        if spec is not None:
            cuda_mod = importlib.import_module("assistlexflow_cuda")
            backend = cuda_mod.backend_path()
            if isinstance(backend, str) and backend:
                # ggml_backend_load_all_from_path() expects a directory or file depending on ggml;
                # GGML_BACKEND_PATH loads the exact backend library path cleanly.
                os.environ["GGML_BACKEND_PATH"] = backend

    lib_dirs: list[Path] = []
    subdir = "bin" if sys.platform == "win32" else "lib"
    for pkg_name in ("nvidia.cublas", "nvidia.cuda_runtime"):
        try:
            spec = importlib.util.find_spec(pkg_name)
        except ModuleNotFoundError:
            spec = None
        if spec and spec.submodule_search_locations:
            for loc in spec.submodule_search_locations:
                cand = Path(loc) / subdir
                if cand.is_dir():
                    lib_dirs.append(cand)
    if lib_dirs:
        _prepend_ld_library_path(lib_dirs)


class AlfHardwareProfile(Structure):
    _fields_ = [
        ("struct_size", c_uint32),
        ("best_device", c_int32),
        ("vram_total_mb", c_uint32),
        ("vram_free_mb", c_uint32),
        ("ram_total_mb", c_uint32),
        ("ram_available_mb", c_uint32),
        ("cpu_cores", c_uint32),
        ("cuda_available", c_int),
        ("vulkan_available", c_int),
        ("metal_available", c_int),
        ("best_backend", c_char * 32),
        ("gpu_name", c_char * 128),
    ]


class AlfOptimizationConfig(Structure):
    _fields_ = [
        ("struct_size", c_uint32),
        ("compact_tools", POINTER(c_char_p)),
        ("compact_tools_count", c_size_t),
        ("compact_all_tool_json", c_int),
        ("compact_tool_arguments", c_int),
        ("compact_tool_schemas", c_int),
        ("sort_tools_canonically", c_int),
        ("deduplicate_tool_outputs", c_int),
        ("dedup_min_bytes", c_size_t),
        ("ensure_cache_prompt", c_int),
        ("default_slot_id", c_int32),
        ("prune_redundant_schema_fields", c_int),
        ("prune_old_tool_outputs", c_int),
        ("keep_recent_tool_turns", c_size_t),
        ("prune_min_bytes", c_size_t),
        ("prune_preview_bytes", c_size_t),
        ("normalize_text_whitespace", c_int),
        ("default_reasoning", c_int32),
        ("sampling_profile", c_int32),
    ]


class AlfOptimizationStats(Structure):
    _fields_ = [
        ("bytes_in", c_uint64),
        ("bytes_out", c_uint64),
        ("tool_outputs_compacted", c_uint64),
        ("tool_arguments_compacted", c_uint64),
        ("tool_outputs_deduplicated", c_uint64),
        ("schemas_compacted", c_uint64),
        ("tools_sorted", c_uint64),
        ("duration_us", c_uint64),
        ("schema_fields_pruned", c_uint64),
        ("tool_outputs_pruned", c_uint64),
        ("whitespace_normalized", c_uint64),
    ]


class AlfRelayConfig(Structure):
    _fields_ = [
        ("struct_size", c_uint32),
        ("upstream", c_char_p),
        ("port", c_uint16),
        ("max_connections", c_uint32),
        ("max_body_bytes", c_size_t),
        ("timeout_ms", c_uint32),
        ("emit_stats_headers", c_int),
        ("optimization", AlfOptimizationConfig),
        ("enable_repetition_guard", c_int),
    ]


class AlfRelayStats(Structure):
    _fields_ = [
        ("requests_total", c_uint64),
        ("requests_active", c_uint64),
        ("requests_rejected_capacity", c_uint64),
        ("requests_rejected_size", c_uint64),
        ("upstream_errors", c_uint64),
        ("bytes_in_total", c_uint64),
        ("bytes_out_total", c_uint64),
        ("bytes_saved_total", c_uint64),
        ("tool_outputs_compacted_total", c_uint64),
        ("tool_outputs_deduplicated_total", c_uint64),
        ("optimization_us_total", c_uint64),
        ("streams_aborted_repetition", c_uint64),
    ]


class AlfServerConfig(Structure):
    _fields_ = [
        ("struct_size", c_uint32),
        ("model", c_char_p),
        ("server", c_char_p),
        ("alias", c_char_p),
        ("device", c_char_p),
        ("port", c_uint16),
        ("context", c_uint32),
        ("parallel", c_uint32),
        ("threads", c_uint32),
        ("reasoning", c_int32),
        ("auto_scale", c_int),
        ("n_gpu_layers", c_char_p),
        ("cache_type_k", c_char_p),
        ("cache_type_v", c_char_p),
        ("fit", c_char_p),
        ("flash_attn", c_char_p),
        ("spec_type", c_char_p),
        ("draft_model", c_char_p),
        ("draft_n_max", c_uint32),
        ("batch_size", c_uint32),
        ("ubatch_size", c_uint32),
        ("kv_unified", c_int),
        ("no_mmap", c_int),
        ("mlock", c_int),
        ("no_kv_offload", c_int),
        ("oom_score_adj", c_int32),
        ("max_vram_mb", c_uint32),
        ("max_threads", c_uint32),
        ("device_index", c_int32),
        ("backend", c_int32),
        ("idle_timeout_ms", c_uint32),
        ("auto_provision_server", c_int),
    ]


class AlfResourceUsage(Structure):
    _fields_ = [
        ("struct_size", c_uint32),
        ("state", c_int32),
        ("rss_mb", c_uint32),
        ("estimated_vram_mb", c_uint32),
        ("vram_budget_mb", c_uint32),
        ("active_threads", c_uint32),
        ("vram_budget_is_advisory", c_int),
        ("idle_elapsed_ms", c_uint64),
    ]


ALF_DOWNLOAD_PROGRESS_CB = CFUNCTYPE(c_int, c_uint64, c_uint64, c_void_p)


_LIB: CDLL | None = None


def lib() -> CDLL:
    global _LIB
    if _LIB is not None:
        return _LIB

    cdll = ctypes.CDLL(_find_library())

    cdll.alf_abi_version.argtypes = []
    cdll.alf_abi_version.restype = c_uint32

    abi = int(cdll.alf_abi_version())
    if abi != EXPECTED_ABI_VERSION:
        raise RuntimeError(
            f"AssistLexFlow library ABI mismatch: got 0x{abi:06x}, expected 0x{EXPECTED_ABI_VERSION:06x}"
        )

    cdll.alf_version.argtypes = []
    cdll.alf_version.restype = c_char_p

    cdll.alf_status_string.argtypes = [c_int]
    cdll.alf_status_string.restype = c_char_p

    cdll.alf_last_error.argtypes = []
    cdll.alf_last_error.restype = c_char_p

    cdll.alf_get_hardware_profile.argtypes = [POINTER(AlfHardwareProfile)]
    cdll.alf_get_hardware_profile.restype = c_int

    cdll.alf_optimization_config_default.argtypes = []
    cdll.alf_optimization_config_default.restype = AlfOptimizationConfig

    cdll.alf_relay_config_default.argtypes = []
    cdll.alf_relay_config_default.restype = AlfRelayConfig

    cdll.alf_server_config_default.argtypes = []
    cdll.alf_server_config_default.restype = AlfServerConfig

    cdll.alf_optimizer_create.argtypes = [POINTER(AlfOptimizationConfig), POINTER(c_void_p)]
    cdll.alf_optimizer_create.restype = c_int

    cdll.alf_optimizer_free.argtypes = [c_void_p]
    cdll.alf_optimizer_free.restype = None

    cdll.alf_optimizer_optimize_request_ex.argtypes = [
        c_void_p,
        c_char_p,
        c_size_t,
        c_int32,
        c_int32,
        c_int32,
        POINTER(c_void_p),
        POINTER(c_size_t),
        POINTER(AlfOptimizationStats),
    ]
    cdll.alf_optimizer_optimize_request_ex.restype = c_int

    cdll.alf_string_free.argtypes = [c_void_p]
    cdll.alf_string_free.restype = None

    cdll.alf_relay_create.argtypes = [POINTER(AlfRelayConfig), POINTER(c_void_p)]
    cdll.alf_relay_create.restype = c_int

    cdll.alf_relay_start.argtypes = [c_void_p]
    cdll.alf_relay_start.restype = c_int

    cdll.alf_relay_stop.argtypes = [c_void_p]
    cdll.alf_relay_stop.restype = None

    cdll.alf_relay_free.argtypes = [c_void_p]
    cdll.alf_relay_free.restype = None

    cdll.alf_relay_port.argtypes = [c_void_p]
    cdll.alf_relay_port.restype = c_uint16

    cdll.alf_relay_get_stats.argtypes = [c_void_p, POINTER(AlfRelayStats)]
    cdll.alf_relay_get_stats.restype = c_int

    cdll.alf_relay_attach_server.argtypes = [c_void_p, c_void_p]
    cdll.alf_relay_attach_server.restype = None

    cdll.alf_server_create.argtypes = [POINTER(AlfServerConfig), POINTER(c_void_p)]
    cdll.alf_server_create.restype = c_int

    cdll.alf_server_start.argtypes = [c_void_p, c_char_p]
    cdll.alf_server_start.restype = c_int

    cdll.alf_server_wait_ready.argtypes = [c_void_p, c_uint32]
    cdll.alf_server_wait_ready.restype = c_int

    cdll.alf_server_stop.argtypes = [c_void_p, c_uint32]
    cdll.alf_server_stop.restype = None

    cdll.alf_server_free.argtypes = [c_void_p]
    cdll.alf_server_free.restype = None

    cdll.alf_server_is_running.argtypes = [c_void_p]
    cdll.alf_server_is_running.restype = c_int

    cdll.alf_server_port.argtypes = [c_void_p]
    cdll.alf_server_port.restype = c_uint16

    cdll.alf_server_base_url.argtypes = [c_void_p, ctypes.c_char_p, c_size_t]
    cdll.alf_server_base_url.restype = c_int

    cdll.alf_server_active_backend.argtypes = [c_void_p, ctypes.c_char_p, c_size_t]
    cdll.alf_server_active_backend.restype = c_int

    cdll.alf_server_state.argtypes = [c_void_p]
    cdll.alf_server_state.restype = c_int32

    cdll.alf_server_switch_model.argtypes = [c_void_p, POINTER(AlfServerConfig), c_uint32]
    cdll.alf_server_switch_model.restype = c_int

    cdll.alf_server_unload.argtypes = [c_void_p, c_uint32]
    cdll.alf_server_unload.restype = c_int

    cdll.alf_server_ensure_loaded.argtypes = [c_void_p, c_uint32]
    cdll.alf_server_ensure_loaded.restype = c_int

    cdll.alf_server_touch_activity.argtypes = [c_void_p]
    cdll.alf_server_touch_activity.restype = None

    cdll.alf_server_get_resource_usage.argtypes = [c_void_p, POINTER(AlfResourceUsage)]
    cdll.alf_server_get_resource_usage.restype = c_int

    cdll.alf_cancel_token_create.argtypes = []
    cdll.alf_cancel_token_create.restype = c_void_p

    cdll.alf_cancel_token_cancel.argtypes = [c_void_p]
    cdll.alf_cancel_token_cancel.restype = None

    cdll.alf_cancel_token_is_cancelled.argtypes = [c_void_p]
    cdll.alf_cancel_token_is_cancelled.restype = c_int

    cdll.alf_cancel_token_free.argtypes = [c_void_p]
    cdll.alf_cancel_token_free.restype = None

    cdll.alf_model_default_cache_root.argtypes = [ctypes.c_char_p, c_size_t]
    cdll.alf_model_default_cache_root.restype = c_int

    cdll.alf_model_default_cache_dir.argtypes = [ctypes.c_char_p, c_size_t]
    cdll.alf_model_default_cache_dir.restype = c_int

    cdll.alf_model_resolve_cached.argtypes = [c_char_p, c_char_p, c_char_p, c_char_p, c_int, ctypes.c_char_p, c_size_t]
    cdll.alf_model_resolve_cached.restype = c_int

    cdll.alf_model_download.argtypes = [c_char_p, c_char_p, c_char_p, c_char_p, c_void_p, c_void_p, c_void_p, ctypes.c_char_p, c_size_t]
    cdll.alf_model_download.restype = c_int

    cdll.alf_model_delete.argtypes = [c_char_p, c_char_p, c_char_p, c_char_p]
    cdll.alf_model_delete.restype = c_int

    cdll.alf_model_verify_sha256.argtypes = [c_char_p, c_char_p]
    cdll.alf_model_verify_sha256.restype = c_int

    cdll.alf_runtime_ensure_server.argtypes = [c_char_p, c_char_p, c_void_p, c_void_p, c_void_p, ctypes.c_char_p, c_size_t]
    cdll.alf_runtime_ensure_server.restype = c_int

    _LIB = cdll
    return cdll


def check(status: int) -> None:
    if status == 0:
        return
    c = lib()
    err = c.alf_last_error()
    msg = err.decode("utf-8", errors="replace") if err else ""
    if not msg:
        st_s = c.alf_status_string(status)
        msg = st_s.decode("utf-8", errors="replace") if st_s else f"AssistLexFlow error {status}"
    raise AssistLexFlowError(status, msg)


def cstr_opt(val: str | os.PathLike[str] | None) -> bytes | None:
    if val is None:
        return None
    s = os.fspath(val)
    if isinstance(s, bytes):
        return s
    return s.encode("utf-8")


__all__ = [
    "ALF_DOWNLOAD_PROGRESS_CB",
    "AlfHardwareProfile",
    "AlfOptimizationConfig",
    "AlfOptimizationStats",
    "AlfRelayConfig",
    "AlfRelayStats",
    "AlfResourceUsage",
    "AlfServerConfig",
    "AssistLexFlowError",
    "EXPECTED_ABI_VERSION",
    "check",
    "configure_cuda_backend_env",
    "cstr_opt",
    "find_bundled_server",
    "lib",
]
