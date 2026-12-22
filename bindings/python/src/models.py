from __future__ import annotations

import json
from dataclasses import dataclass
from importlib import resources
from pathlib import Path
from typing import Sequence

from .runtime import hardware_profile

_PREFERRED_QUANTS = (
    "q4_k_m",
    "q4_k_s",
    "ud-q4_k_xl",
    "q5_k_m",
    "q5_k_s",
    "ud-q5_k_xl",
    "q6_k",
    "ud-q3_k_xl",
    "q8_0",
    "ud-q2_k_xl",
)


def _quant_rank(quant: str) -> int:
    q = quant.lower()
    if q in _PREFERRED_QUANTS:
        return len(_PREFERRED_QUANTS) - _PREFERRED_QUANTS.index(q)
    return 0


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
    kind: str = "llm"
    name: str = ""
    quant: str = ""
    repo: str = ""
    url: str = ""
    min_ram_mb: int = 4096
    download_size_mb: float | None = None
    mtp: bool = False
    estimated_vram_mb: int = 0
    estimated_ram_mb: int = 0
    max_context: int = 65536
    languages: tuple[str, ...] = ()
    language_count: int = 0
    multilingual: bool = False
    capabilities: dict[str, bool] | None = None

    def __post_init__(self) -> None:
        if not self.name:
            object.__setattr__(self, "name", self.family)
        if self.estimated_vram_mb == 0:
            object.__setattr__(self, "estimated_vram_mb", self.min_vram_mb)
        if self.estimated_ram_mb == 0:
            object.__setattr__(self, "estimated_ram_mb", self.min_ram_mb)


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
    entries = payload.get("models") or payload.get("families") or ()
    return tuple(
        ModelSpec(
            kind=str(item.get("kind", "llm")),
            name=str(item.get("name") or item["family"]),
            family=str(item.get("family") or item["name"]),
            quant=str(item.get("quant", "")),
            role=str(item.get("role", "general_local_agent")),
            repo=str(item.get("repo", "")),
            filename=str(item["filename"]) if item.get("filename") is not None else None,
            url=str(item.get("url", "")),
            min_vram_mb=int(item.get("min_vram_mb", 4096)),
            min_ram_mb=int(item.get("min_ram_mb", 4096)),
            sha256=str(item["sha256"]) if item.get("sha256") is not None else None,
            download_size_mb=(
                float(item["download_size_mb"]) if item.get("download_size_mb") is not None else None
            ),
            recommended_context=int(item.get("recommended_context", payload.get("default_context", 65536))),
            recommended_profile=str(item.get("recommended_profile", "balanced")),
            recommended_reasoning=str(item.get("recommended_reasoning", "off")),
            recommended_spec_type=(
                str(item["recommended_spec_type"]) if item.get("recommended_spec_type") is not None else None
            ),
            mtp=bool(item.get("mtp", False)),
            estimated_vram_mb=int(item.get("estimated_vram_mb", item.get("min_vram_mb", 4096))),
            estimated_ram_mb=int(item.get("estimated_ram_mb", item.get("min_ram_mb", 4096))),
            max_context=int(item.get("max_context", item.get("recommended_context", payload.get("default_context", 65536)))),
            languages=tuple(str(lang) for lang in (item.get("languages") or ())),
            language_count=int(item.get("language_count", len(item.get("languages") or ()))),
            multilingual=bool(item.get("multilingual", False)),
            capabilities=dict(item["capabilities"]) if isinstance(item.get("capabilities"), dict) else None,
            notes=str(item.get("notes", "")),
        )
        for item in entries
    )


DEFAULT_CATALOG: tuple[ModelSpec, ...] = _load_default_catalog()


class ModelRegistry:
    """In-memory catalog and hardware-aware recommender for AssistLexFlow model families."""

    def __init__(self, models: Sequence[ModelSpec] | None = None) -> None:
        self._models: list[ModelSpec] = list(DEFAULT_CATALOG if models is None else models)

    def register(self, spec: ModelSpec) -> None:
        self._models.append(spec)

    def list_models(
        self,
        role: str | None = None,
        *,
        kind: str | None = None,
        family: str | None = None,
        quant: str | None = None,
    ) -> tuple[ModelSpec, ...]:
        items = self._models
        if kind is not None:
            k = kind.strip().lower()
            items = [m for m in items if m.kind.lower() == k]
        if role is not None:
            r = role.strip().lower()
            items = [m for m in items if m.role.lower() == r]
        if family is not None:
            f = family.strip().lower()
            items = [m for m in items if m.family.lower() == f or m.name.lower() == f]
        if quant is not None:
            q = quant.strip().lower()
            items = [m for m in items if m.quant.lower() == q]
        return tuple(items)

    def get(self, family: str, quant: str | None = None, *, kind: str = "llm") -> ModelSpec | None:
        key = family.strip().lower()
        k = kind.strip().lower()
        matches = [
            m
            for m in self._models
            if m.kind.lower() == k and (m.family.lower() == key or m.name.lower() == key)
        ]
        if not matches:
            return None
        if quant is not None:
            q = quant.strip().lower()
            for m in matches:
                if m.quant.lower() == q:
                    return m
            return None
        return max(matches, key=lambda m: (_quant_rank(m.quant), -m.min_vram_mb))

    def recommend(
        self,
        role: str | None = None,
        max_vram_mb: int | None = None,
        *,
        kind: str = "llm",
        family: str | None = None,
        quant: str | None = None,
    ) -> ModelSpec:
        if family is not None and quant is not None:
            exact = self.get(family, quant, kind=kind)
            if exact is None:
                raise ValueError(f"Unknown quant {quant!r} for {kind} model {family!r}")
            return exact

        candidates = list(self.list_models(role, kind=kind, family=family))
        if not candidates:
            raise ValueError(f"No catalog models matched kind={kind!r} role={role!r} family={family!r}")

        vram = hardware_profile().vram_total_mb if max_vram_mb is None else int(max_vram_mb)
        if vram > 0:
            fitting = [m for m in candidates if m.min_vram_mb <= vram]
            if fitting:
                return max(
                    fitting,
                    key=lambda m: (m.min_vram_mb, _quant_rank(m.quant), m.recommended_context),
                )
        return min(candidates, key=lambda m: (m.min_vram_mb, -_quant_rank(m.quant), -m.recommended_context))


DEFAULT_REGISTRY = ModelRegistry()
