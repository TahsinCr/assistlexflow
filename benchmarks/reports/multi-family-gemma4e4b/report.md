# AssistLLMFlow Benchmark Report

- **Device:** `CUDA0`
- **Rounds:** `1`
- **Context:** `16384`

## 1. Pure C++ Microbenchmarks

### Optimizer Throughput & Latency

| Size | Profile | Bytes In | Bytes Out | p50 (µs) | p95 (µs) | Throughput (MB/s) |
|---|---|---:|---:|---:|---:|---:|
| 1KB | passthrough | 4996 | 4996 | 0.24 | 0.25 | 19769.95 |
| 1KB | compact_only | 4996 | 4512 | 31.10 | 43.64 | 153.20 |
| 1KB | full_pipeline | 4996 | 3428 | 140.64 | 222.87 | 33.88 |
| 16KB | passthrough | 24200 | 24200 | 0.36 | 0.38 | 63578.29 |
| 16KB | compact_only | 24200 | 16940 | 91.25 | 97.60 | 252.91 |
| 16KB | full_pipeline | 24200 | 6630 | 128.79 | 136.39 | 179.19 |
| 128KB | passthrough | 160155 | 160155 | 2.80 | 2.82 | 54577.71 |
| 128KB | compact_only | 160155 | 104979 | 683.93 | 747.87 | 223.32 |
| 128KB | full_pipeline | 160155 | 29541 | 582.63 | 590.14 | 262.15 |
| 1MB | passthrough | 1257405 | 1257405 | 47.23 | 48.93 | 25390.22 |
| 1MB | compact_only | 1257405 | 815997 | 6431.37 | 7872.57 | 186.45 |
| 1MB | full_pipeline | 1257405 | 215475 | 4361.91 | 4623.50 | 274.91 |

### Relay Loopback Overhead & Concurrent SSE

- Direct p50 / p95: `244.86 µs` / `423.84 µs`
- Relay p50 / p95: `713.05 µs` / `1137.42 µs` (added p50: `468.19 µs`)
- Concurrent 8-stream SSE: `80/80` in `13.60 ms` (`5883.74 streams/s`)

## 2. Multi-Model Real Inference Suites

### Model: `gemma-4-e4b`

#### Suite: `dedup`

| Mode | Pass | Prompt Tok | Cached Tok (`cache_n`) | Eval Tok (`prompt_n`) | Prefill (ms) | Total (ms) | Saved Bytes | Opt (µs) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| direct | 2/2 | 920.0 | 0.0 | 920.0 | 1202.2 | 2196.1 | 0.0 | 0.0 |
| opt_dedup | 2/2 | 450.0 | 0.0 | 450.0 | 645.6 | 1624.4 | 1132.0 | 54.5 |

#### Suite: `kv-prefix`

| Mode | Pass | Prompt Tok | Cached Tok (`cache_n`) | Eval Tok (`prompt_n`) | Prefill (ms) | Total (ms) | Saved Bytes | Opt (µs) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| direct_shuffled | 4/4 | 802.0 | 1.0 | 801.0 | 994.8 | 2401.9 | 0.0 | 0.0 |
| opt_sorted_kv | 4/4 | 802.0 | 756.0 | 48.5 | 290.9 | 1938.0 | 1117.0 | 171.5 |

#### Suite: `multi-slot`

| Mode | Pass | Prompt Tok | Cached Tok (`cache_n`) | Eval Tok (`prompt_n`) | Prefill (ms) | Total (ms) | Saved Bytes | Opt (µs) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| slot_pinned | 1/1 | 118.0 | 87.0 | 31.0 | 240.4 | 3344.4 | 0.0 | 8.0 |
| unpinned | 1/1 | 118.0 | 87.0 | 31.0 | 242.7 | 3349.7 | 0.0 | 0.0 |

#### Suite: `prune`

| Mode | Pass | Prompt Tok | Cached Tok (`cache_n`) | Eval Tok (`prompt_n`) | Prefill (ms) | Total (ms) | Saved Bytes | Opt (µs) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| direct | 2/2 | 4411.0 | 0.0 | 4411.0 | 4941.9 | 5411.5 | 0.0 | 0.0 |
| opt_compact | 2/2 | 3553.0 | 0.0 | 3553.0 | 3983.0 | 4433.9 | 1943.0 | 107.5 |
| opt_prune | 2/2 | 700.0 | 0.0 | 700.0 | 977.8 | 1413.8 | 8701.0 | 69.0 |

#### Suite: `tool-compact`

| Mode | Pass | Prompt Tok | Cached Tok (`cache_n`) | Eval Tok (`prompt_n`) | Prefill (ms) | Total (ms) | Saved Bytes | Opt (µs) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| direct | 4/4 | 581.0 | 0.0 | 581.0 | 794.0 | 3699.1 | 0.0 | 0.0 |
| opt_compact | 4/4 | 374.0 | 0.0 | 374.0 | 535.1 | 3146.7 | 461.0 | 26.0 |
| relay | 4/4 | 581.0 | 0.0 | 581.0 | 790.3 | 3516.8 | 0.0 | 0.0 |

