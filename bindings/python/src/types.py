from __future__ import annotations

from dataclasses import dataclass, field
from enum import Enum
from typing import Sequence


class ReasoningControl(str, Enum):
    UNSET = "unset"
    OFF = "off"
    ON = "on"


class SamplingProfile(str, Enum):
    UNSET = "unset"
    TOOL_STRICT = "tool"
    BALANCED = "balanced"
    VOICE_FAST = "voice"


@dataclass(frozen=True, slots=True)
class Capabilities:
    version: str
    abi_version: str
    abi_version_code: int
    best_backend: str
    cuda_available: bool
    vulkan_available: bool
    metal_available: bool
    bundled_server_available: bool
    cuda_plugin_available: bool


@dataclass(frozen=True, slots=True)
class HardwareProfile:
    best_device: str
    vram_total_mb: int
    vram_free_mb: int
    ram_total_mb: int
    ram_available_mb: int
    cpu_cores: int
    cuda_available: bool
    vulkan_available: bool
    metal_available: bool
    best_backend: str
    gpu_name: str


@dataclass(slots=True)
class OptimizationConfig:
    compact_tools: Sequence[str] = field(default_factory=tuple)
    compact_all_tool_json: bool = False
    compact_tool_arguments: bool = False
    compact_tool_schemas: bool = False
    sort_tools_canonically: bool = False
    deduplicate_tool_outputs: bool = False
    dedup_min_bytes: int = 256
    ensure_cache_prompt: bool = False
    default_slot_id: int | None = None
    prune_redundant_schema_fields: bool = False
    prune_old_tool_outputs: bool = False
    keep_recent_tool_turns: int = 2
    prune_min_bytes: int = 2048
    prune_preview_bytes: int = 256
    normalize_text_whitespace: bool = False
    default_reasoning: ReasoningControl = ReasoningControl.UNSET
    sampling_profile: SamplingProfile = SamplingProfile.UNSET


@dataclass(frozen=True, slots=True)
class OptimizationStats:
    bytes_in: int
    bytes_out: int
    tool_outputs_compacted: int
    tool_arguments_compacted: int
    tool_outputs_deduplicated: int
    schemas_compacted: int
    tools_sorted: int
    duration_us: int
    schema_fields_pruned: int
    tool_outputs_pruned: int
    whitespace_normalized: int


@dataclass(slots=True)
class RelayConfig:
    upstream: str = "http://127.0.0.1:8080"
    port: int = 8081
    max_connections: int = 8
    max_body_bytes: int = 8 * 1024 * 1024
    timeout_ms: int = 120000
    emit_stats_headers: bool = False
    enable_repetition_guard: bool = False
    optimization: OptimizationConfig = field(default_factory=OptimizationConfig)


@dataclass(frozen=True, slots=True)
class RelayStats:
    requests_total: int
    requests_active: int
    requests_rejected_capacity: int
    requests_rejected_size: int
    upstream_errors: int
    bytes_in_total: int
    bytes_out_total: int
    bytes_saved_total: int
    tool_outputs_compacted_total: int
    tool_outputs_deduplicated_total: int
    optimization_us_total: int
    streams_aborted_repetition: int


@dataclass(slots=True)
class ServerConfig:
    model: str
    server: str | None = None
    alias: str = "local"
    device: str | None = None
    port: int = 8080
    context: int = 65536
    parallel: int = 1
    threads: int | None = None
    reasoning: str = "auto"  # "auto" | "on" | "off"
    auto_scale: bool = False
    n_gpu_layers: str | None = None
    cache_type_k: str | None = None
    cache_type_v: str | None = None
    fit: str | None = None
    flash_attn: str | None = None
    spec_type: str | None = None
    draft_model: str | None = None
    draft_n_max: int | None = None
    batch_size: int | None = None
    ubatch_size: int | None = None
    kv_unified: bool = False
    no_mmap: bool = False
    mlock: bool = False
    no_kv_offload: bool = False
    oom_score_adj: int | None = 900
    auto_provision_server: bool = False


class ServerState(str, Enum):
    STOPPED = "stopped"
    LOADING = "loading"
    WARM = "warm"
    IDLE_UNLOADED = "idle_unloaded"
    FAILED = "failed"


@dataclass(frozen=True, slots=True)
class ResourceUsage:
    state: ServerState
    rss_mb: int
    estimated_vram_mb: int
    vram_budget_mb: int
    active_threads: int
    vram_budget_is_advisory: bool
    idle_elapsed_ms: int
