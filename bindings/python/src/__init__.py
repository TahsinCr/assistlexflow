"""AssistLexFlow Python SDK (Python 3.10+ over pure C99 runtime)."""

from ._native import AssistLexFlowError
from .models import (
    DEFAULT_CATALOG,
    DEFAULT_REGISTRY,
    CancelToken,
    ModelManager,
    ModelRegistry,
    ModelSpec,
    aensure_llama_server,
    ensure_llama_server,
)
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
    ResourceUsage,
    SamplingProfile,
    ServerConfig,
    ServerState,
)

__version__ = "2.0.0"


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
    "CancelToken",
    "Capabilities",
    "DEFAULT_CATALOG",
    "DEFAULT_REGISTRY",
    "HardwareProfile",
    "LocalServer",
    "ModelManager",
    "ModelRegistry",
    "ModelSpec",
    "OptimizationConfig",
    "OptimizationStats",
    "ReasoningControl",
    "RelayConfig",
    "RelayServer",
    "RelayStats",
    "RequestOptimizer",
    "ResourceUsage",
    "SamplingProfile",
    "ServerConfig",
    "ServerState",
    "__version__",
    "abi_version",
    "aensure_llama_server",
    "capabilities",
    "ensure_llama_server",
    "hardware_profile",
    "recommend_model",
    "version",
]
