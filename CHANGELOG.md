# Changelog

This project follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/) and [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

## [1.0.0-beta] - 2026-12-14

### Added

- Dynamic GGML backend packaging (`ALF_BACKEND_DL=ON`) with `package-vulkan`, `package-cuda`, and `package-metal` CMake presets for zero-config Python platform wheels and npm `optionalDependencies` packages.
- Optional CUDA plugin packages (`assistlexflow[cuda]` / `assistlexflow-cuda` on PyPI and `@tahsincr/assistlexflow-cuda-*` on npm) plus `configure_cuda_backend_env()` / `configureCudaBackendEnv()` auto-discovery.
- C++20 umbrella header (`include/assistlexflow/assistlexflow.hpp`), strict C99 smoke test (`tests/c99_smoke_test.c`), `Capabilities` (`capabilities()`), and `ModelRegistry` (`DEFAULT_CATALOG`, `recommend_model()` / `recommendModel()` via `manifests/models.catalog.json`) aligned with `AssistVoxFlow`.
- CLI `--version` / `-V` / `version` flag and `tools/package_release.py` + `tools/ci_sdk.py` zero-config consumer verification suite.

### Changed

- Promote release and C ABI baseline to `1.0.0-beta` (`0x010000`, Python PEP 440 `1.0.0b0`).

## [0.2.0] - 2026-12-10

### Added

- Rename runtime, CMake package (`AssistLexFlow`), headers (`include/assistlexflow/`), CLI (`assistlexflow`), Python SDK, and Node.js N-API SDK from `AssistLLMFlow` while keeping `alf_*` C ABI symbol stability.
- Add hardware probing (`probe_hardware()` / `alf_get_hardware_profile`) and automatic server planning (`plan_server_config()` / `--auto` / `assistlexflow info`) with explicit override preservation (`ngl`, KV quant, batch/ubatch, `flash_attn`, `fit`, `kv_unified`, `no_mmap`, `mlock`, `no_kv_offload`, `extra_args`).
- Add `SamplingProfile` (`tool_strict`, `balanced`, `voice_fast`), `X-AssistLexFlow-Profile`, `--profile`, and streaming `SseRepetitionGuard` (`--repetition-guard`).
- Add salient middle-section identifier/key-value preservation (`"facts":[...]`) inside `RequestOptimizer` old tool output pruning.
- Forward `GET /props` through `RelayServer` alongside `/health`, `/v1/health`, and `/v1/models`.
- Add standalone `sdk` CMake preset (`ALF_BUILD_SHARED=ON`, `ALF_BUILD_LLAMA=OFF`), `AssistLexFlowConfig.cmake`, Python `ctypes` SDK, and Node.js N-API + ESM + `.d.mts` SDK.
- Add multi-family `quality-stress` benchmark scenarios (`benchmarks/fixtures/scenarios.json`).

### Changed

- Raise default/minimum context window baseline from `16384` to `65536` across C++, CLI, Python, Node.js, and benchmarks.
- Use process-level OOM isolation (`setsid()` + `oom_score_adj = 900`) on Linux without blocking startup via speculative RAM pre-flight rejection.
- Treat `response_format: {"type":"text"}` as standard conversational text instead of structured JSON constrained mode.

## [0.1.0] - 2026-12-08

### Added

- Initial pure C++20 `AssistLLMFlow` (`alf_*`) implementation: strict RFC 8259 `RequestOptimizer`, loopback `RelayServer`, `LocalServerProcess` lifecycle manager, HTTP client, CLI (`serve`, `relay`, `chat`, `smoke`, `bench`), and micro/scenario benchmark runner.
