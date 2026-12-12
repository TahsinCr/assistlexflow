# AssistLLMFlow Benchmark Report

- **Device:** `CUDA0`
- **Rounds:** `1`
- **Context:** `16384`

## 1. Pure C++ Microbenchmarks

### Optimizer Throughput & Latency

| Size | Profile | Bytes In | Bytes Out | p50 (µs) | p95 (µs) | Throughput (MB/s) |
|---|---|---:|---:|---:|---:|---:|
| 1KB | passthrough | 4996 | 4996 | 0.32 | 0.33 | 14889.24 |
| 1KB | compact_only | 4996 | 4512 | 18.68 | 24.84 | 255.01 |
| 1KB | full_pipeline | 4996 | 3428 | 190.98 | 264.74 | 24.95 |
| 16KB | passthrough | 24200 | 24200 | 0.62 | 0.65 | 37496.21 |
| 16KB | compact_only | 24200 | 16940 | 116.17 | 154.66 | 198.67 |
| 16KB | full_pipeline | 24200 | 6630 | 130.54 | 207.41 | 176.80 |
| 128KB | passthrough | 160155 | 160155 | 3.30 | 3.39 | 46262.52 |
| 128KB | compact_only | 160155 | 104979 | 836.10 | 1064.47 | 182.68 |
| 128KB | full_pipeline | 160155 | 29541 | 918.24 | 1462.71 | 166.33 |
| 1MB | passthrough | 1257405 | 1257405 | 67.93 | 73.63 | 17652.80 |
| 1MB | compact_only | 1257405 | 815997 | 9431.96 | 12255.21 | 127.14 |
| 1MB | full_pipeline | 1257405 | 215475 | 4463.61 | 5306.51 | 268.65 |

### Relay Loopback Overhead & Concurrent SSE

- Direct p50 / p95: `289.15 µs` / `473.21 µs`
- Relay p50 / p95: `844.47 µs` / `1168.93 µs` (added p50: `555.31 µs`)
- Concurrent 8-stream SSE: `80/80` in `11.94 ms` (`6702.36 streams/s`)

## 2. Multi-Model Real Inference Suites

### Model: `qwen-4b-mtp`

#### Suite: `dedup`

| Mode | Pass | Prompt Tok | Cached Tok (`cache_n`) | Eval Tok (`prompt_n`) | Prefill (ms) | Total (ms) | Saved Bytes | Opt (µs) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| direct | 2/2 | 1157.5 | 0.0 | 1157.5 | 2248.9 | 2793.9 | 0.0 | 0.0 |
| opt_dedup | 2/2 | 692.5 | 0.0 | 692.5 | 1500.8 | 2034.4 | 1132.0 | 57.0 |

#### Suite: `kv-prefix`

| Mode | Pass | Prompt Tok | Cached Tok (`cache_n`) | Eval Tok (`prompt_n`) | Prefill (ms) | Total (ms) | Saved Bytes | Opt (µs) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| direct_shuffled | 4/4 | 1507.5 | 0.0 | 1507.5 | 2886.5 | 4097.9 | 0.0 | 0.0 |
| opt_sorted_kv | 4/4 | 1171.5 | 1100.0 | 73.5 | 453.8 | 1693.5 | 1117.0 | 166.5 |

#### Suite: `multi-slot`

| Mode | Pass | Prompt Tok | Cached Tok (`cache_n`) | Eval Tok (`prompt_n`) | Prefill (ms) | Total (ms) | Saved Bytes | Opt (µs) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| slot_pinned | 1/1 | 125.0 | 90.0 | 35.0 | 303.9 | 3868.9 | 0.0 | 15.0 |
| unpinned | 1/1 | 125.0 | 90.0 | 35.0 | 290.1 | 3854.3 | 0.0 | 0.0 |

#### Suite: `prune`

| Mode | Pass | Prompt Tok | Cached Tok (`cache_n`) | Eval Tok (`prompt_n`) | Prefill (ms) | Total (ms) | Saved Bytes | Opt (µs) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| direct | 2/2 | 4540.5 | 0.0 | 4540.5 | 8035.5 | 8394.4 | 0.0 | 0.0 |
| opt_compact | 2/2 | 3682.5 | 0.0 | 3682.5 | 6517.3 | 6788.3 | 1943.0 | 85.5 |
| opt_prune | 2/2 | 928.5 | 0.0 | 928.5 | 1899.9 | 2304.0 | 8701.0 | 139.5 |

#### Suite: `tool-compact`

| Mode | Pass | Prompt Tok | Cached Tok (`cache_n`) | Eval Tok (`prompt_n`) | Prefill (ms) | Total (ms) | Saved Bytes | Opt (µs) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| direct | 4/4 | 804.0 | 0.0 | 804.0 | 1587.3 | 3944.7 | 0.0 | 0.0 |
| opt_compact | 4/4 | 597.0 | 0.0 | 597.0 | 1256.9 | 3579.5 | 461.0 | 31.5 |
| relay | 4/4 | 804.0 | 0.0 | 804.0 | 1612.9 | 4000.9 | 0.0 | 0.0 |

