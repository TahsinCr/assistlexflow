"""Static consumer checks against the installed PEP 561 package."""

from typing_extensions import assert_type

from assistlexflow import (
    DEFAULT_CATALOG,
    Capabilities,
    HardwareProfile,
    LocalServer,
    ModelRegistry,
    ModelSpec,
    OptimizationConfig,
    OptimizationStats,
    ReasoningControl,
    RelayConfig,
    RelayServer,
    RelayStats,
    RequestOptimizer,
    SamplingProfile,
    ServerConfig,
    __version__,
    abi_version,
    capabilities,
    hardware_profile,
    recommend_model,
    version,
)


def check_types() -> None:
    assert_type(__version__.startswith("1."), bool)
    assert_type(version(), str)
    assert_type(abi_version(), int)
    assert_type(hardware_profile(), HardwareProfile)
    assert_type(capabilities(), Capabilities)
    assert_type(DEFAULT_CATALOG[0], ModelSpec)
    assert_type(recommend_model(), ModelSpec)

    reg = ModelRegistry()
    assert_type(reg.list_models(kind="llm"), tuple[ModelSpec, ...])
    assert_type(reg.get("qwen3.5-2b-mtp", "q4_k_s"), ModelSpec | None)
    assert_type(reg.recommend(max_vram_mb=4096), ModelSpec)

    cfg = OptimizationConfig(
        compact_all_tool_json=True,
        sampling_profile=SamplingProfile.BALANCED,
        default_reasoning=ReasoningControl.OFF,
    )
    with RequestOptimizer(cfg) as opt:
        out, stats = opt.optimize({"model": "local", "messages": [{"role": "user", "content": "hi"}]})
        assert_type(out, str)
        assert_type(stats, OptimizationStats)

    rcfg = RelayConfig(upstream="http://127.0.0.1:8080", port=0, optimization=cfg)
    with RelayServer(rcfg) as relay:
        assert_type(relay.port, int)
        assert_type(relay.base_url, str)
        assert_type(relay.stats(), RelayStats)

    scfg = ServerConfig(model="model.gguf", context=65536, auto_scale=True)
    srv = LocalServer(scfg)
    assert_type(srv.port, int)
    assert_type(srv.is_running(), bool)
