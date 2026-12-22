"""AssistLexFlow Python SDK (Python 3.10+ over pure C99 runtime)."""

from ._native import AssistLexFlowError
from .models import DEFAULT_CATALOG, DEFAULT_REGISTRY, ModelRegistry, ModelSpec
from .optimizer import RequestOptimizer
from .relay import RelayServer
from .runtime import abi_version, capabilities, hardware_profile, version
from .server import LocalServer
from .types import (
    Capabilities,
    HardwareProfile,
    OptimizationConfig,
    OptimizationStats,
    ReasoningControl,
    RelayConfig,
    RelayStats,
    SamplingProfile,
    ServerConfig,
)

__version__ = "1.1.0b0"


def recommend_model(
    role: str | None = None,
    max_vram_mb: int | None = None,
    *,
    kind: str = "llm",
    family: str | None = None,
    quant: str | None = None,
) -> ModelSpec:
    """Return a catalog ModelSpec matched to the host GPU VRAM or explicit budget."""
    return DEFAULT_REGISTRY.recommend(role=role, max_vram_mb=max_vram_mb, kind=kind, family=family, quant=quant)


__all__ = [
    "AssistLexFlowError",
    "Capabilities",
    "DEFAULT_CATALOG",
    "DEFAULT_REGISTRY",
    "HardwareProfile",
    "LocalServer",
    "ModelRegistry",
    "ModelSpec",
    "OptimizationConfig",
    "OptimizationStats",
    "ReasoningControl",
    "RelayConfig",
    "RelayServer",
    "RelayStats",
    "RequestOptimizer",
    "SamplingProfile",
    "ServerConfig",
    "__version__",
    "abi_version",
    "capabilities",
    "hardware_profile",
    "recommend_model",
    "version",
]
