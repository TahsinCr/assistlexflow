from __future__ import annotations

import json
from dataclasses import dataclass
from importlib import resources
from pathlib import Path
from typing import Sequence

from .runtime import hardware_profile


@dataclass(frozen=True, slots=True)
class ModelSpec:
    family: str
    role: str
    recommended_context: int
    recommended_profile: str
    min_vram_mb: int
    notes: str
    recommended_reasoning: str = "off"
    recommended_spec_type: str | None = None
    filename: str | None = None
    sha256: str | None = None


def _load_default_catalog() -> tuple[ModelSpec, ...]:
    here = Path(__file__).resolve()
    candidates = [
        here.parents[3] / "manifests" / "models.catalog.json",
        here.parent / "models.catalog.json",
    ]
    raw_text: str | None = None
    for path in candidates:
        if path.is_file():
            raw_text = path.read_text(encoding="utf-8")
            break
    if raw_text is None:
        raw_text = resources.files("assistlexflow").joinpath("models.catalog.json").read_text(encoding="utf-8")

    payload = json.loads(raw_text)
    return tuple(
        ModelSpec(
            family=str(item["family"]),
            role=str(item["role"]),
            recommended_context=int(item.get("recommended_context", payload.get("default_context", 65536))),
            recommended_profile=str(item.get("recommended_profile", "balanced")),
            min_vram_mb=int(item.get("min_vram_mb", 4096)),
            notes=str(item.get("notes", "")),
            recommended_reasoning=str(item.get("recommended_reasoning", "off")),
            recommended_spec_type=(
                str(item["recommended_spec_type"]) if item.get("recommended_spec_type") is not None else None
            ),
            filename=str(item["filename"]) if item.get("filename") is not None else None,
            sha256=str(item["sha256"]) if item.get("sha256") is not None else None,
        )
        for item in payload.get("families", ())
    )


DEFAULT_CATALOG: tuple[ModelSpec, ...] = _load_default_catalog()


class ModelRegistry:
    """In-memory catalog and hardware-aware recommender for AssistLexFlow model families."""

    def __init__(self, models: Sequence[ModelSpec] | None = None) -> None:
        self._models: list[ModelSpec] = list(DEFAULT_CATALOG if models is None else models)

    def register(self, spec: ModelSpec) -> None:
        self._models.append(spec)

    def list_models(self, role: str | None = None) -> tuple[ModelSpec, ...]:
        if role is None:
            return tuple(self._models)
        key = role.strip().lower()
        return tuple(m for m in self._models if m.role.lower() == key)

    def get(self, family: str) -> ModelSpec | None:
        key = family.strip().lower()
        for m in self._models:
            if m.family.lower() == key:
                return m
        return None

    def recommend(self, role: str | None = None, max_vram_mb: int | None = None) -> ModelSpec:
        candidates = list(self.list_models(role))
        if not candidates:
            raise ValueError(f"No catalog models matched role={role!r}")

        vram = hardware_profile().vram_total_mb if max_vram_mb is None else int(max_vram_mb)
        if vram > 0:
            fitting = [m for m in candidates if m.min_vram_mb <= vram]
            if fitting:
                return max(fitting, key=lambda m: (m.min_vram_mb, m.recommended_context))
        return min(candidates, key=lambda m: (m.min_vram_mb, -m.recommended_context))


DEFAULT_REGISTRY = ModelRegistry()
