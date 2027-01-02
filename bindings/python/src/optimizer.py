from __future__ import annotations

import json
from ctypes import byref, c_char_p, c_size_t, c_void_p, string_at
from threading import RLock
from typing import Any

from ._native import AlfOptimizationConfig, AlfOptimizationStats, check, lib, serialized
from .types import (
    OptimizationConfig,
    OptimizationStats,
    ReasoningControl,
    SamplingProfile,
)


def _reasoning_to_c(val: ReasoningControl | str | None) -> int:
    if val is None or val == ReasoningControl.UNSET or val == "unset":
        return -1
    if val == ReasoningControl.OFF or val == "off":
        return 0
    if val == ReasoningControl.ON or val == "on":
        return 1
    raise ValueError(f"Unsupported reasoning control: {val}")


def _profile_to_c(val: SamplingProfile | str | None) -> int:
    if val is None or val == SamplingProfile.UNSET or val == "unset":
        return 0
    if val in (SamplingProfile.TOOL_STRICT, "tool", "tool_strict"):
        return 1
    if val in (SamplingProfile.BALANCED, "balanced"):
        return 2
    if val in (SamplingProfile.VOICE_FAST, "voice", "voice_fast"):
        return 3
    raise ValueError(f"Unsupported sampling profile: {val}")


def to_c_opt_config(cfg: OptimizationConfig | None) -> tuple[AlfOptimizationConfig, list[Any]]:
    c_cfg = lib().alf_optimization_config_default()
    keepalive: list[Any] = []
    if cfg is None:
        return c_cfg, keepalive

    tools_list = [t.encode("utf-8") for t in cfg.compact_tools]
    if tools_list:
        arr_type = c_char_p * len(tools_list)
        arr = arr_type(*tools_list)
        keepalive.extend(tools_list)
        keepalive.append(arr)
        c_cfg.compact_tools = arr
        c_cfg.compact_tools_count = len(tools_list)

    c_cfg.compact_all_tool_json = int(bool(cfg.compact_all_tool_json))
    c_cfg.compact_tool_arguments = int(bool(cfg.compact_tool_arguments))
    c_cfg.compact_tool_schemas = int(bool(cfg.compact_tool_schemas))
    c_cfg.sort_tools_canonically = int(bool(cfg.sort_tools_canonically))
    c_cfg.deduplicate_tool_outputs = int(bool(cfg.deduplicate_tool_outputs))
    c_cfg.dedup_min_bytes = int(cfg.dedup_min_bytes)
    c_cfg.ensure_cache_prompt = int(bool(cfg.ensure_cache_prompt))
    c_cfg.default_slot_id = -1 if cfg.default_slot_id is None else int(cfg.default_slot_id)
    c_cfg.prune_redundant_schema_fields = int(bool(cfg.prune_redundant_schema_fields))
    c_cfg.prune_old_tool_outputs = int(bool(cfg.prune_old_tool_outputs))
    c_cfg.keep_recent_tool_turns = int(cfg.keep_recent_tool_turns)
    c_cfg.prune_min_bytes = int(cfg.prune_min_bytes)
    c_cfg.prune_preview_bytes = int(cfg.prune_preview_bytes)
    c_cfg.normalize_text_whitespace = int(bool(cfg.normalize_text_whitespace))
    c_cfg.default_reasoning = _reasoning_to_c(cfg.default_reasoning)
    c_cfg.sampling_profile = _profile_to_c(cfg.sampling_profile)
    return c_cfg, keepalive


class RequestOptimizer:
    def __init__(self, config: OptimizationConfig | None = None) -> None:
        self._lock = RLock()
        self._handle = c_void_p()
        c_cfg, _keepalive = to_c_opt_config(config)
        check(lib().alf_optimizer_create(byref(c_cfg), byref(self._handle)))

    @serialized
    def close(self) -> None:
        if getattr(self, "_handle", None) and self._handle.value:
            lib().alf_optimizer_free(self._handle)
            self._handle = c_void_p()

    def __del__(self) -> None:
        try:
            self.close()
        except Exception:
            pass

    def __enter__(self) -> RequestOptimizer:
        return self

    def __exit__(self, *_args: Any) -> None:
        self.close()

    @serialized
    def optimize(
        self,
        payload: str | dict[str, Any],
        *,
        slot_override: int | None = None,
        reasoning_override: ReasoningControl | str | None = None,
        profile_override: SamplingProfile | str | None = None,
    ) -> tuple[str, OptimizationStats]:
        if not self._handle.value:
            raise RuntimeError("RequestOptimizer is closed")
        raw = payload if isinstance(payload, str) else json.dumps(payload, separators=(",", ":"))
        raw_bytes = raw.encode("utf-8")

        out_ptr = c_void_p()
        out_len = c_size_t(0)
        stats = AlfOptimizationStats()
        check(
            lib().alf_optimizer_optimize_request_ex(
                self._handle,
                raw_bytes,
                len(raw_bytes),
                -1 if slot_override is None else int(slot_override),
                _reasoning_to_c(reasoning_override),
                _profile_to_c(profile_override),
                byref(out_ptr),
                byref(out_len),
                byref(stats),
            )
        )
        try:
            if out_ptr.value is None:
                raise RuntimeError("Optimizer returned null output pointer")
            result_str = string_at(out_ptr.value, out_len.value).decode("utf-8")
        finally:
            if out_ptr.value:
                lib().alf_string_free(out_ptr)

        return result_str, OptimizationStats(
            bytes_in=int(stats.bytes_in),
            bytes_out=int(stats.bytes_out),
            tool_outputs_compacted=int(stats.tool_outputs_compacted),
            tool_arguments_compacted=int(stats.tool_arguments_compacted),
            tool_outputs_deduplicated=int(stats.tool_outputs_deduplicated),
            schemas_compacted=int(stats.schemas_compacted),
            tools_sorted=int(stats.tools_sorted),
            duration_us=int(stats.duration_us),
            schema_fields_pruned=int(stats.schema_fields_pruned),
            tool_outputs_pruned=int(stats.tool_outputs_pruned),
            whitespace_normalized=int(stats.whitespace_normalized),
        )
