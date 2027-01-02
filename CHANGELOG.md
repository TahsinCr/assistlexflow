# Changelog

This project follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/) and [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

## [2.0.0] - 2027-01-02

### Added

- Added `alf_server_active_backend()` / `LocalServerProcess::active_backend()` across C, C++, Rust (`LocalServer::active_backend`), Python (`LocalServer.active_backend`), and Node.js (`LocalServer.activeBackend`) to expose the resolved execution backend (`cuda`, `vulkan`, `metal`, `cpu`, etc.) after hardware planning.
- Added `auto_provision_server` on `alf_server_config_t` / `LocalServerConfig` across C, C++, Rust (`ServerConfig::auto_provision_server`), Python, and Node.js so `LocalServer::start()` can automatically provision the version-matched `llama-server` runtime via `ensure_llama_server_runtime()` when enabled and no local binary is found.
- Completed v2.0.0 sync + async SDK concurrency across Rust, Python, and Node.js:
  - **Rust (`feature = "async"`):** Made `LocalServer` and `RelayServer` `Clone + Send + Sync` (`Arc`-backed) and added `LocalServer::{start,wait_ready,stop,unload,ensure_loaded,switch_model}_async`, `RelayServer::{start,stop}_async`, `Client::generate_stream_async` (bounded Tokio `mpsc` channel), `ModelManager::{resolve_cached,download_async_with_progress,delete}_async`, and `ensure_llama_server_async`.
  - **Python 3.10+:** Added `LocalServer.{unload,ensure_loaded,switch_model,touch_activity,state,resource_usage}` + async counterparts (`astart`, `await_ready`, `astop`, `aunload`, `aensure_loaded`, `aswitch_model`, `aclose`, `async with`), `RelayServer.{attach_server,astart,astop,aclose,__aenter__,__aexit__}`, `CancelToken`, `ModelManager` (sync + `aresolve_cached`/`adownload`/`adelete`), `ensure_llama_server`/`aensure_llama_server`, `ResourceUsage`, and `ServerState`.
  - **Node.js 18+ (async-only I/O & lifecycle):** Moved all blocking lifecycle and download operations (`LocalServer.{start,waitReady,stop,unload,ensureLoaded,switchModel,close}`, `RelayServer.{start,stop,close}`, `ModelManager.{resolveCached,download,delete}`, `ensureLlamaServer`) to libuv worker threads via `napi_create_async_work` returning `Promise`, added `CancelToken`, `Symbol.asyncDispose`, `LocalServer.{state,resourceUsage,touchActivity}`, and `RelayServer.attachServer`.

### Changed

- Promoted product version and native ABI to `2.0.0` (`0x020000`). Rebuild native consumers for the new loader identity. Python, Rust and Node reject incompatible layouts before use.
- Require complete default configs and caller-provided hardware and resource output sizes. Keep fixed statistics layouts and all C entry points.
- Size optimized JSON output for the retained data and create relay workers when starting the relay.
- Cached `probe_hardware()` (TTL-backed GPU detection with live OS RAM refresh and Linux DRM sysfs VRAM fallback), added optimal `plan_server_config()` `batch_size`/`ubatch_size`, CPU `flash_attn=auto`, multi-slot `kv_unified`, speculative `draft_n_max`, and `_libs` plugin detection (`src/system.cpp`).
- Reduced `LocalServerProcess` readiness latency and teardown overhead with adaptive backoff `wait_ready()` (10–80 ms), condition-variable zero-churn idle watchdog, async-signal-safe `fork()` argument preparation, process-group termination, cached VRAM estimates, and low-overhead cross-platform RSS queries (`/proc/<pid>/statm`, `proc_pidinfo`, `K32GetProcessMemoryInfo`) (`src/local_server.cpp`).
- Accelerated `RequestOptimizer` (`src/optimizer.cpp`) with selective lazy JSON scanning, zero-copy `JsonStr` views and deferred string decoding, `string_view`-backed `SmallKeySet` overflow and `DedupKey` single-pass deduplication, zero-allocation `is_strict_json` validation, and index-sorted tool array rebuilding.
- Reduced per-token streaming latency and allocations in `RelayServer` (`src/relay.cpp`) and `ChatEndpoint` (`src/client.cpp`) via double-buffered `StreamBridge` chunk swapping, a zero-DOM fast path and 2-byte anchor rejection in `SseRepetitionGuard`, atomic activity-callback gating, non-DOM `stream` flag injection, zero-copy single-line SSE dispatch, and keep-alive health client reuse.
- Optimized `model_manager` and C API hot paths (`src/model_manager.cpp`, `src/c_api.cpp`) with a cached parsed catalog index (embedded + stat-validated `ASSISTLEXFLOW_CATALOG_PATH`), direct 64-byte block SHA-256 hashing with lookup-table hex formatting, single-read `.verified` sidecar checks, and stack-formatted `alf_server_base_url()`.
- Optimized Rust SDK streaming and FFI (`bindings/rust/assistlexflow/{client,models,server,lib}.rs`) with HTTP/1.1 keep-alive connection pooling and transparent stale-socket retry, cached IP `SocketAddr`, borrowed `Serialize` requests, zero-DOM typed `Cow<'de, str>` / `FirstElement` SSE deserialization, single-write request framing, cursor-based chunked line reading (removing O(N²) `Vec::drain`), 25 ms cancel responsiveness, typed `parse_catalog()`, and stack FFI path buffers.

### Fixed

- Guarded native error paths, cancellation, callback lifetime, relay restarts and concurrent handle access. Added offline cache and cross-language layout checks.
- Deduplicated Node.js N-API server timeout async handlers (`queue_server_timeout_op`) and aligned `README-TR.md` async `LocalServer` example with `README.md`.

## [1.1.1] - 2027-01-01

### Added

- Added `default_cache_root()` / `alf_model_default_cache_root()` and `default_runtime_dir()` / `alf_runtime_default_dir()` (`~/.cache/assistlexflow` base root, `/models`, and `/runtime/<version>`).
- Added native `llama-server` runtime provisioning (`ensure_llama_server_runtime()` / `alf_runtime_ensure_server()` / Rust `assistlexflow::ensure_llama_server()`) with atomic staging, file locking, cancellation, and progress callbacks, and added `default_runtime_dir()/bin` to `LocalServerConfig::resolve_server_binary()`.
- Added `.verified` sidecar metadata (`size`, `mtime_ns`, `sha256`) and explicit `verify` flag on `resolve_cached_model()` / `alf_model_resolve_cached()` / Rust `ModelManager::resolve_cached_with_verify()` so repeated cache lookups avoid full multi-GB SHA-256 rescans.
- Added adaptive parallel native HTTP downloader (`src/http_downloader.{hpp,cpp}`, `src/http_downloader_apple.mm`): single-thread event-driven `curl_multi` (Linux/macOS/Android, with `RTLD_DEFAULT` / dynamic `dlopen` / optional `ALF_USE_LINKED_CURL`), native `WinHTTP` parallel workers (Windows), and native `NSURLSession` (iOS/tvOS/watchOS); dynamic hardware- and multi-download concurrency scaling; work-stealing chunk queue with HTTP keep-alive reuse, direct offset writes, and file preallocation; crash-safe ETag-validated `.part.meta` resume; automatic single-stream fallback on Range-ignoring servers; `429`/`503` backoff throttling; and presigned redirect re-probe recovery.

### Changed

- Changed cached model destination layout to `<cache_root>/<kind>/<model_name>/<filename>` (`safe_segment`) to eliminate all 51 catalog filename collisions (e.g., `qwen3.5-2b` vs `qwen3.5-2b-mtp`, `gemma-4-e2b` vs `gemma-4-e2b-qat`, `draft`, and `mmproj`).
- Refactored `src/model_manager.cpp` to delegate all model and runtime downloads to `detail::http_download_file()` (removing legacy inline single-stream WinHTTP/libcurl code) and clean up `.part.meta` sidecars on model deletion and checksum mismatch.
- Consolidated `src/http_downloader.cpp` and `src/http_downloader_apple.mm` with RAII `WinHttpHandle`, shared parallel session setup/finalization, unified probe retry, shared `atomic_replace_file()`, and compact symbol/option helpers (cutting ~1,160 lines of boilerplate with zero behavior loss).

### Fixed

- Hardened `src/http_downloader.cpp` and `src/http_downloader_apple.mm`: discard `3xx` redirect bodies cleanly instead of aborting/corrupting `.part`, validate `Content-Range` start offsets on `206 Partial Content`, delete sparse preallocated `.part` and force offset `0` when falling back from parallel to single-stream (preventing stale-file `416` silent corruption), avoid redundant `Range` probes after `401`/`404`/`410`, and track `active_download_count()` plus disk-space/retry handling on iOS `NSURLSession`.
- Fixed `inspect_bundled_backends()` (`src/system.cpp`) to scan both `bin/` and `../lib/` for shared GGML plugins (including macOS `.dylib` and multi-ISA `ggml-cpu-*` variants) instead of matching only fixed filenames.
- Guarded all `alf_model_*` and `alf_runtime_*` `extern "C"` entrypoints (`src/c_api.cpp`) with `try/catch` and non-throwing `std::filesystem::is_regular_file(..., ec)` so filesystem or allocation errors never abort across the C ABI boundary.
- Replaced `std::system()` tar invocation in `ensure_llama_server_runtime()` with direct `CreateProcessW` (`CREATE_NO_WINDOW`) on Windows and `fork`/`execvp` on POSIX (eliminating shell-escaping bugs and Windows console flicker), and fixed `WINHTTP_QUERY_CONTENT_LENGTH` buffer size to `sizeof(cl_buf)` in WinHTTP downloads.
- Fixed `plan_server_config()` (`src/system.cpp`) to inspect sibling dynamic GGML plugins (`libggml-{cuda,vulkan,metal,cpu}` / DLL / dylib) next to `cfg.server` before choosing `CUDA0`/`Vulkan0`, preventing crashes when a CUDA host runs a bundled Vulkan/CPU `llama-server`.

## [1.1.0-beta] - 2026-12-22

### Added

- Upgraded `manifests/models.catalog.json` to `schema_version: 2` with official `max_context`, `languages`, `language_count`, `multilingual`, `estimated_vram_mb`, `estimated_ram_mb`, `capabilities` (`thinking`, `default_thinking`, `mtp`, `speculative_draft`, `vision`, `audio`, `video`, `tool_calling`, `streaming`), and `recommended_sampling` metadata while preserving all v1 fields.
- Added standalone C++20 `model_manager` (`include/assistlexflow/model_manager.hpp`, `src/model_manager.cpp`) with embedded catalog byte array, OS-standard shared cache dir (`ASSISTLEXFLOW_CACHE_DIR`), FIPS 180-4 SHA-256 verification, atomic `.part` downloads with `Range` resume and file locking, platform-native HTTPS (`WinHTTP` / dynamic `libcurl`), cancel tokens, and progress callbacks (`ALF_ENABLE_MODEL_DOWNLOAD`).
- Extended C99 ABI to `1.1.0-beta` (`ABI 1.1.0`, API/source-compatible with new two-part SONAME `libassistlexflow.so.1.1` / `libassistlexflow.1.1.dylib` since `alf_server_config_t` grew from 152 to 176 bytes and `alf_server_config_default()` returns by value): added `ALF_ERR_OOM`, `ALF_ERR_MODEL_LOAD`, `ALF_ERR_CONTEXT_OVERFLOW`, `ALF_ERR_CANCELLED`, `ALF_ERR_TIMEOUT`, `ALF_ERR_NOT_FOUND`, `ALF_ERR_NETWORK`, `ALF_ERR_CHECKSUM`, `ALF_ERR_UNSUPPORTED`; `alf_backend_mode_t`; `alf_server_state_t`; `alf_resource_usage_t` (`vram_budget_is_advisory = 1`); trailing `max_vram_mb`, `max_threads`, `device_index`, `backend`, and `idle_timeout_ms` fields on `alf_server_config_t`; `alf_server_switch_model`, `alf_server_unload`, `alf_server_ensure_loaded`, `alf_server_touch_activity`, `alf_relay_attach_server`, and `alf_model_*` / `alf_cancel_token_*` APIs.
- Added general-purpose idiomatic Rust SDK workspace with root `Cargo.toml` / `Cargo.lock` and single flat crate `bindings/rust/assistlexflow/` (including `sys.rs` FFI bindings, ABI layout tests, `ModelManager`, `LocalServer`, `RequestOptimizer`, `RelayServer`, optional `async`/`serde` features, and typed HTTP/SSE `client` with `ChatSession`, sampling options, reasoning control, timeout, cancel token, and `GenerationTelemetry`).
- Added backward-compatible v2 catalog metadata fields (`estimated_vram_mb`, `estimated_ram_mb`, `max_context`, `languages`, `language_count`, `multilingual`, `capabilities`) to Python `ModelSpec` (`bindings/python/src/models.py`).
- Added `tests/test_model_manager.cpp`, a root-workspace `rust-sdk` CI job, and ignored `target/` and `bindings/rust/target/` in `.gitignore`.
- Added crates.io publishing preparation matching `webapi-provider`: standalone `Cargo.toml` metadata, `DOCS_RS` + vendored CMake static build fallback in `build.rs`, `tools/package_rust_crates.py`, Rust crate version parity check in `tools/package_release.py`, and disabled `.github/workflows/crates.yml` (`workflow_dispatch` only, `publish.if: false`) ready to enable after the initial manual publish.
- Added Linux and Windows CUDA 12.6 backend plugin build/packaging CI jobs (`5a9a85e`), PyPI/npm release badges in `README.md`/`README-TR.md` (`a435686`), and pinned `llama.cpp` source archive caching/retry across workflows (`c8de2ca`).

### Changed

- Switched `libassistlexflow` CMake `SOVERSION` to `${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR}` (`1.1`, matching `AssistVoxFlow` and `webapi-provider`) so future minor ABI changes automatically bump the SONAME.
- Configured Windows CUDA builds to use `Ninja` + MSVC (`0fcb7be`) and targeted `75-virtual` PTX in CUDA plugin builds so `assistlexflow_cuda` wheels remain under PyPI's 100 MiB limit (`87904a4`, `56eae34`).
- Clarified `docs/API.md` semantics for `compact_tools` vs `compact_all_tool_json`, `normalize_text_whitespace` scope, `relay.base_url` (`/v1`), and `plan_server_config()` / `auto_scale` (`8034d8a`).
- Updated `LocalServerConfig` planning (`src/system.cpp`) to honor `max_vram_mb` (advisory budget), `max_threads`, `device_index`, and `backend`, and bumped CMake project version to `1.1.0`.

### Fixed

- Fixed Rust HTTP/SSE `client` (`bindings/rust/assistlexflow/client.rs`): require `data: [DONE]` on SSE streams (return `Error::Network` on premature EOF instead of reporting `Ok`), decode `Transfer-Encoding: chunked` and `Content-Length` responses, and poll socket reads in `150 ms` slices so `CancelToken::cancel()` promptly interrupts stalled requests.
- Fixed Windows MSVC `min`/`max` macro collision in `src/system.cpp` by defining `NOMINMAX` before `<windows.h>`.
- Fixed Windows CUDA 12.6 toolkit setup, missing Linux `cuda-nvml-dev-12-6` header (`nvml.h`), and the Windows keepalive socket close race in `tests/test_relay.cpp` (`f388d60`).

## [1.0.0-beta] - 2026-12-16

### Added

- Initial pure C++20 `AssistLexFlow` (`alf_*`) core runtime (renamed from `AssistLLMFlow` while keeping `alf_*` C ABI stability): strict RFC 8259 `RequestOptimizer`, loopback `RelayServer`, `LocalServerProcess` lifecycle manager, HTTP client, CLI (`serve`, `relay`, `chat`, `smoke`, `bench`, `--version` / `-V` / `version`), and micro/scenario benchmark runner.
- C++20 umbrella header (`include/assistlexflow/assistlexflow.hpp`), strict C99 smoke test (`tests/c99_smoke_test.c`), standalone `sdk` CMake preset (`ALF_BUILD_SHARED=ON`, `ALF_BUILD_LLAMA=OFF`), `AssistLexFlowConfig.cmake`, Python `ctypes` SDK, and Node.js N-API + ESM + `.d.mts` SDK.
- Hardware probing (`probe_hardware()` / `alf_get_hardware_profile`), `Capabilities` (`capabilities()`), and automatic server planning (`plan_server_config()` / `--auto` / `assistlexflow info`) with explicit override preservation (`ngl`, KV quant, batch/ubatch, `flash_attn`, `fit`, `kv_unified`, `no_mmap`, `mlock`, `no_kv_offload`, `extra_args`).
- `SamplingProfile` (`tool_strict`, `balanced`, `voice_fast`), `X-AssistLexFlow-Profile`, `--profile`, streaming `SseRepetitionGuard` (`--repetition-guard`), salient middle-section identifier/key-value preservation (`"facts":[...]`) in `RequestOptimizer` old tool output pruning, and `GET /props` forwarding through `RelayServer`.
- Dynamic GGML backend packaging (`ALF_BACKEND_DL=ON`) with `package-vulkan`, `package-cuda`, and `package-metal` CMake presets for zero-config Python platform wheels and npm `optionalDependencies` packages.
- Optional CUDA plugin packages (`assistlexflow[cuda]` / `assistlexflow-cuda` on PyPI and `@tahsincr/assistlexflow-cuda-*` on npm) plus `configure_cuda_backend_env()` / `configureCudaBackendEnv()` auto-discovery.
- `ModelRegistry` (`DEFAULT_CATALOG`, `recommend_model()` / `recommendModel()`, `kind`/`quant`/`tags` metadata) and expanded Hugging Face model catalog (`manifests/models.catalog.json`) covering Qwen3.5 2B/4B (with and without MTP), Gemma 4 E2B/E4B (standard and QAT), and Nemotron 3.5 Bolt E2B/E4B families (including `draft` and `mmproj` assets).
- Multi-family `quality-stress` benchmark scenarios (`benchmarks/fixtures/scenarios.json`) and `tools/package_release.py` + `tools/ci_sdk.py` zero-config consumer verification suite.
- GitHub Actions `CI`, `CodeQL`, `Release`, and `Dependency review` workflows aligned with `AssistVoxFlow`, including strict `pyright --verifytypes assistlexflow` (`bindings/python/tests/typecheck_api.py`) and TypeScript `tsc` (`bindings/node/tests/types.mts`) checks.

### Changed

- Establish release and C ABI baseline at `1.0.0-beta` (`0x010000`, Python PEP 440 `1.0.0b0`), with default/minimum context window baseline set to `65536` across C++, CLI, Python, Node.js, and benchmarks.
- Use process-level OOM isolation (`setsid()` + `oom_score_adj = 900`) on Linux without speculative RAM pre-flight startup rejection.
- Treat `response_format: {"type":"text"}` as standard conversational text instead of structured JSON constrained mode.

### Fixed

- Export Windows DLL symbols (`WINDOWS_EXPORT_ALL_SYMBOLS ON`), link `ws2_32`, improve MSVC portability in `test_optimizer.cpp` and `test_relay.cpp`, pass staged DLL `PATH` to `ctest`, and export `VULKAN_SDK` in Windows CI.
- Co-locate `llama*`, `ggml*`, and `mtmd*` shared libraries in Python `_bin/`, prioritize major `.dylib` names during macOS packaging, and verify headless device enumeration in `tools/ci_sdk.py`.
- Synchronize keepalive retry timing and failure-path thread cleanup in `tests/test_relay.cpp`, and remove the unused `ctypes.sizeof` import from `bindings/python/src/_native.py`.
