# AssistLexFlow API Reference

AssistLexFlow exposes four aligned interfaces:
1. **C99 Public ABI** ([include/assistlexflow/assistlexflow.h](include/assistlexflow/assistlexflow.h)) — symbol prefix `alf_*`
2. **C++20 Core** (`include/assistlexflow/{types,optimizer,relay,local_server,client,system}.hpp`) — namespace `assistlexflow`
3. **Python 3.10+ SDK** (`assistlexflow`)
4. **Node.js 18+ ESM / TypeScript SDK** (`assistlexflow`, `.mjs` + `.d.mts`)

## 1. Runtime & Hardware Discovery

| Layer | Function / Method | Notes |
| --- | --- | --- |
| C99 ABI | `alf_version()`, `alf_abi_version()`, `alf_get_hardware_profile(&out)` | `0x000200` ABI (`v0.2.0`) |
| Python | `version()`, `abi_version()`, `hardware_profile()` | Returns `HardwareProfile` |
| Node.js | `version()`, `abiVersion()`, `hardwareProfile()` | Returns `HardwareProfile` (`bestDevice`, `vramFreeMb`, `cudaAvailable`, etc.) |
| CLI | `assistlexflow info` | Prints host hardware & backend JSON |

## 2. `RequestOptimizer`

Losslessly compacts and stabilizes OpenAI `/v1/chat/completions` payloads before they hit `llama-server`:
- `compact_all_tool_json`, `compact_tools`, `compact_tool_arguments` (strict RFC 8259 JSON minification)
- `compact_tool_schemas`, `prune_redundant_schema_fields`, `sort_tools_canonically` (KV-cache prefix stability)
- `deduplicate_tool_outputs` (`dedup_min_bytes`)
- `prune_old_tool_outputs` (`keep_recent_tool_turns`, `prune_min_bytes`, `prune_preview_bytes`) with salient middle-section `facts` retention
- `normalize_text_whitespace` (skips fenced code blocks)
- `ensure_cache_prompt`, `default_slot_id`, `default_reasoning` (`unset | off | on`)
- `sampling_profile`: `unset | tool_strict | balanced | voice_fast` (non-overriding; preserves explicit request parameters and omits `repeat_penalty` when `tools` or `response_format` JSON constraints are active)

## 3. `RelayServer`

Loopback-only HTTP/1.1 proxy with connection pooling, `TCP_NODELAY` SSE streaming, and optional runaway repetition termination (`enable_repetition_guard`).

### Supported Endpoints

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

## 4. `LocalServer` & Auto-Scaling

`LocalServer` (`alf_server_*` / `LocalServerProcess`) spawns `llama-server` on `127.0.0.1` (ephemeral port `0` supported) with Linux OOM child isolation (`setsid()`, `oom_score_adj = 900`).
- Default context baseline: **`65536`**
- When `auto_scale = true`: `plan_server_config()` inspects host VRAM/RAM/CPU cores to pick `--device`, `--threads`, `--flash-attn`, `-ctk`/`-ctv q8_0` (on tight VRAM), `--fit`, and `--ngl` while respecting every explicit user override (`n_gpu_layers`, `batch_size`, `ubatch_size`, `kv_unified`, `no_mmap`, `mlock`, `no_kv_offload`, `spec_type`, `draft_model`, `draft_n_max`, `extra_args`).
