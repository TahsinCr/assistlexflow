# AssistLexFlow API Reference

AssistLexFlow exposes five interfaces sharing the same naming, hardware detection, and catalog conventions as [AssistVoxFlow](https://github.com/TahsinCr/assistvoxflow):
1. **C99 Public ABI** ([include/assistlexflow/assistlexflow.h](../include/assistlexflow/assistlexflow.h)) — symbol prefix `alf_*`
2. **C++20 Core** ([include/assistlexflow/assistlexflow.hpp](../include/assistlexflow/assistlexflow.hpp)) — namespace `assistlexflow`
3. **Python 3.10+ SDK** (`assistlexflow`, `pip install assistlexflow` / `pip install "assistlexflow[cuda]"`)
4. **Node.js 18+ ESM / TypeScript SDK** (`assistlexflow`, `.mjs` + `.d.mts`, subpath exports `./runtime`, `./models`, `./optimizer`, `./relay`, `./server`)
5. **Rust SDK** (`assistlexflow`, including the unsafe `sys` module)

### Native ABI and ownership

Product 2.0.0 uses native ABI 2.0.0 (`0x020000`). Rebuild native clients and addons together. Check `alf_abi_version() == ALF_ABI_VERSION` before calling even a by-value default constructor. Python, Node and safe Rust check before using native layouts. Raw Rust callers have the same obligations as C callers. C++ consumers must rebuild with matching headers and compiler settings.

- Start each config with its `*_default()` function. All three configs require exact sizes, including the optimization config embedded in the relay. Changing a by-value layout or array stride requires another ABI generation. Both stats records are fixed.
- Initialize `struct_size` in hardware profile and resource usage outputs to `sizeof(record)`. A short buffer, including size zero, fails before the payload is written. A larger buffer receives the known prefix and its size.
- Config strings and the tool pointer array are copied during creation. Keep input buffers valid for each call. Free JSON results with `alf_string_free`. Copy thread-local error text before the next failure on that thread. It holds up to 2047 bytes. Read the error code only after failure.
- Stop active work before freeing handles. Serialize lifecycle operations. Relay attachment uses a weak reference and passing NULL detaches. A live cancellation token can be signalled from another thread. Keep the token and callback data alive until the synchronous operation returns. C progress callbacks may run serially on worker threads and return nonzero to cancel. Rust invokes the closure on its caller thread.

## 1. Runtime, Capabilities & Hardware Discovery

| Layer | Function / Method | Notes |
| --- | --- | --- |
| C99 ABI | `alf_version()`, `alf_abi_version()`, `alf_get_hardware_profile(&out)` | `2.0.0` / `0x020000` ABI |
| C++20 | `assistlexflow::version()`, `assistlexflow::abi_version()`, `probe_hardware()` | `HardwareProfile` struct |
| Python | `version()`, `abi_version()`, `capabilities()`, `hardware_profile()` | Returns `Capabilities` & `HardwareProfile` |
| Node.js | `version()`, `abiVersion()`, `capabilities()`, `hardwareProfile()` | CamelCase fields (`bestBackend`, `vramFreeMb`, `cudaPluginAvailable`, etc.) |
| CLI | `assistlexflow info`, `assistlexflow --version` | Prints host hardware & backend JSON or version string |

`Capabilities` reports:
- `version` / `abi_version` / `abi_version_code`
- `best_backend` (`"cuda"`, `"metal"`, `"vulkan"`, `"cpu"`), `cuda_available`, `vulkan_available`, `metal_available`
- `bundled_server_available` (whether `llama-server` is bundled inside the wheel / platform package)
- `cuda_plugin_available` (whether `assistlexflow-cuda` / `@tahsincr/assistlexflow-cuda-*` is present)

## 2. Model Catalog & Recommendations

Built-in GGUF catalog loaded from `manifests/models.catalog.json` (using the same `"models"` entry schema as `AssistVoxFlow`, with verified Hugging Face URLs, `sha256` digests, and MiB sizes across `llm`, `draft`, and `mmproj` entries):
- **Qwen3.5 (Unsloth):** `qwen3.5-2b` (`unsloth/Qwen3.5-2B-GGUF`), `qwen3.5-2b-mtp` (`unsloth/Qwen3.5-2B-MTP-GGUF`), `qwen3.5-4b` (`unsloth/Qwen3.5-4B-GGUF`), `qwen3.5-4b-mtp` (`unsloth/Qwen3.5-4B-MTP-GGUF`) — full quant ranges plus `mmproj` projectors.
- **Gemma 4 (Unsloth):** `gemma-4-e2b`, `gemma-4-e2b-qat`, `gemma-4-e4b`, `gemma-4-e4b-qat` — full quant sets, external `MTP` draft heads, and `mmproj` projectors.
- **NVIDIA Nemotron 3.5 Bolt (Unsloth & NVIDIA):** `nemotron-3.5-bolt-e4b` (`unsloth/NVIDIA-Nemotron-3.5-Bolt-E4B-GGUF` + `dflash` + `mmproj`), `nemotron-3.5-bolt-e4b-nvidia` / `nemotron-3.5-bolt-e4b-dflash` (`nvidia/NVIDIA-Nemotron-3.5-Bolt-E4B-4GB{,-DFlash}`), `nemotron-3.5-bolt-e2b` (`nvidia/NVIDIA-Nemotron-3.5-Bolt-E2B-2GB`), and `nemotron-3.5-bolt-74b-a9b` single-file variants.

| Layer | Symbol / Import | Notes |
| --- | --- | --- |
| Python | `DEFAULT_CATALOG`, `ModelSpec`, `ModelRegistry`, `DEFAULT_REGISTRY`, `recommend_model(...)` | `get(family, quant=None)`, `list_models(role=None, kind=..., family=..., quant=...)`, hardware-aware recommendation |
| Node.js | `import { DEFAULT_CATALOG, ModelRegistry, defaultRegistry, recommendModel } from 'assistlexflow/models'` (also re-exported from `'assistlexflow'`) | `listModels(role?, options?)`, `get(family, quant?, kind?)`, `register(spec)`, `recommend(role?, maxVramMb?, options?)` |

## 3. `RequestOptimizer`

Losslessly compacts and stabilizes OpenAI `/v1/chat/completions` payloads before they hit `llama-server`:
- `compact_all_tool_json` (bool), `compact_tools` (list of tool names to compact), `compact_tool_arguments` (strict RFC 8259 JSON minification)
- `compact_tool_schemas`, `prune_redundant_schema_fields`, `sort_tools_canonically` (KV-cache prefix stability)
- `deduplicate_tool_outputs` (`dedup_min_bytes`)
- `prune_old_tool_outputs` (`keep_recent_tool_turns`, `prune_min_bytes`, `prune_preview_bytes`) with salient middle-section `facts` retention
- `normalize_text_whitespace` (normalizes `system` and non-JSON `tool` outputs only; skips fenced code blocks and leaves `user` messages untouched)
- `ensure_cache_prompt`, `default_slot_id`, `default_reasoning` (`unset | off | on`)
- `sampling_profile`: `unset | tool_strict | balanced | voice_fast` (non-overriding; preserves explicit request parameters and omits `repeat_penalty` when `tools` or `response_format` JSON constraints are active)

| Layer | Import / Header | Entry Points |
| --- | --- | --- |
| C99 ABI | `assistlexflow.h` | `alf_optimizer_create`, `alf_optimizer_optimize_request`, `alf_optimizer_optimize_request_ex`, `alf_optimizer_free`, `alf_string_free` |
| C++20 | `optimizer.hpp` | `assistlexflow::RequestOptimizer` |
| Python | `from assistlexflow import RequestOptimizer, OptimizationConfig, OptimizationStats` | `.optimize(payload, slot_override=None, reasoning_override=None, profile_override=None)` |
| Node.js | `import { RequestOptimizer } from 'assistlexflow/optimizer'` | `.optimize(payload, options?)` -> `{ body, stats }` |

## 4. `RelayServer`

Loopback-only HTTP/1.1 proxy with connection pooling, `TCP_NODELAY` SSE streaming, and optional runaway repetition termination (`enable_repetition_guard`).

### Supported Endpoints

`relay.base_url` / `relay.baseUrl` includes the `/v1` suffix (`http://127.0.0.1:<port>/v1`). Root-level endpoints (`/health`, `/props`, `/stats`) are served at the origin without `/v1`.

| Endpoint | Behavior |
| --- | --- |
| `POST /v1/chat/completions` | Runs `RequestOptimizer`, forwards to upstream `llama-server`, streams response with optional `SseRepetitionGuard`. |
| `GET /health`, `GET /v1/health`, `GET /v1/models`, `GET /props` | Sync pass-through to upstream `llama-server` (supports context probing via `/props`). |
| `GET /stats`, `GET /v1/stats` | Returns live JSON telemetry (`requests_total`, `bytes_saved_total`, `streams_aborted_repetition`, etc.). |

### Per-Request Relay Headers

| Header | Effect |
| --- | --- |
| `X-AssistLexFlow-Slot: <int>` | Pins or overrides upstream `id_slot` (useful for isolating Live Voice `0` vs Background `1` slots). |
| `X-AssistLexFlow-Reasoning: off \| on \| unset` | Overrides request reasoning budget hint without mutating unrelated fields. |
| `X-AssistLexFlow-Profile: tool \| balanced \| voice` | Applies `SamplingProfile` defaults for that request. |

## 5. `LocalServer`, Auto-Scaling & Async Execution (v2.0.0)

`LocalServer` (`alf_server_*` / `LocalServerProcess`) spawns `llama-server` on `127.0.0.1` (ephemeral port `0` supported) with Linux OOM child isolation (`setsid()`, `oom_score_adj = 900`) and automatic resolution of bundled `llama-server` binaries and optional `assistlexflow-cuda` plugins.
- Default context baseline: **`65536`**
- `auto_provision_server` (`autoProvisionServer` in Node.js): when enabled and no explicit `server` path or local binary is found, `LocalServer::start()` automatically provisions the version-matched `llama-server` runtime via `ensure_llama_server_runtime()`.
- `active_backend()` (`alf_server_active_backend`, `LocalServer.active_backend`, `LocalServer.activeBackend`): returns the resolved execution backend (`cuda`, `vulkan`, `metal`, `cpu`, etc.) after hardware planning.
- Lifecycle & resource controls: `state()`, `unload()`, `ensure_loaded()`, `switch_model()`, `touch_activity()`, `resource_usage()`, and `RelayServer.attach_server(server)` are exposed across C, C++, Rust, Python, and Node.js.
- When `auto_scale = true` (`autoScale: true` in Node.js): the C++20 planner `plan_server_config()` inspects host VRAM/RAM/CPU cores to pick `--device`, `--threads`, `--flash-attn`, `-ctk`/`-ctv q8_0` (on tight VRAM), `--fit`, and `--ngl` while respecting every explicit user override (`n_gpu_layers`, `batch_size`, `ubatch_size`, `kv_unified`, `no_mmap`, `mlock`, `no_kv_offload`, `spec_type`, `draft_model`, `draft_n_max`, `extra_args`).

## 6. Sync / Async SDK Concurrency & Model Manager

- **Rust (`features = ["client", "async"]`):** Every blocking handle supports both synchronous and Tokio async APIs (`LocalServer::{start,wait_ready,stop,unload,ensure_loaded,switch_model}_async`, `RelayServer::{start,stop}_async`, `Client::{generate_async,generate_stream_async}`, `ModelManager::{resolve_cached,download,download_async_with_progress,delete}_async`, and `ensure_llama_server_async`) via `tokio::task::spawn_blocking` and bounded `mpsc` channels.
- **Python 3.10+:** Full sync + async parity on `LocalServer` (`astart`, `await_ready`, `astop`, `aunload`, `aensure_loaded`, `aswitch_model`, `aclose`, `async with`), `RelayServer` (`astart`, `astop`, `aclose`, `async with`), `ModelManager` (`resolve_cached`/`aresolve_cached`, `download`/`adownload`, `delete`/`adelete`), `ensure_llama_server`/`aensure_llama_server`, and `CancelToken` — all running off the GIL/event loop.
- **Node.js 18+ (Async-Only for I/O & Lifecycle):** All blocking lifecycle and download operations (`LocalServer.{start,waitReady,stop,unload,ensureLoaded,switchModel,close}`, `RelayServer.{start,stop,close}`, `ModelManager.{resolveCached,download,delete}`, `ensureLlamaServer`) execute on libuv worker threads via `napi_create_async_work`, return `Promise`, and support `await using` (`Symbol.asyncDispose`) and `CancelToken` without blocking the JS event loop.
