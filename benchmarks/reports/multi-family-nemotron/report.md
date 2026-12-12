# AssistLLMFlow Benchmark Report

- **Device:** `CUDA0`
- **Rounds:** `1`
- **Context:** `16384`

## 1. Pure C++ Microbenchmarks

### Optimizer Throughput & Latency

| Size | Profile | Bytes In | Bytes Out | p50 (µs) | p95 (µs) | Throughput (MB/s) |
|---|---|---:|---:|---:|---:|---:|
| 1KB | passthrough | 4996 | 4996 | 0.36 | 0.37 | 13234.88 |
| 1KB | compact_only | 4996 | 4512 | 46.39 | 58.32 | 102.71 |
| 1KB | full_pipeline | 4996 | 3428 | 221.28 | 243.56 | 21.53 |
| 16KB | passthrough | 24200 | 24200 | 0.73 | 0.78 | 31571.71 |
| 16KB | compact_only | 24200 | 16940 | 106.41 | 181.33 | 216.88 |
| 16KB | full_pipeline | 24200 | 6630 | 128.66 | 158.93 | 179.38 |
| 128KB | passthrough | 160155 | 160155 | 3.14 | 3.26 | 48580.06 |
| 128KB | compact_only | 160155 | 104979 | 684.96 | 792.62 | 222.98 |
| 128KB | full_pipeline | 160155 | 29541 | 584.05 | 605.21 | 261.51 |
| 1MB | passthrough | 1257405 | 1257405 | 55.48 | 83.36 | 21613.40 |
| 1MB | compact_only | 1257405 | 815997 | 7055.38 | 8002.91 | 169.96 |
| 1MB | full_pipeline | 1257405 | 215475 | 4382.23 | 4917.89 | 273.64 |

### Relay Loopback Overhead & Concurrent SSE

- Direct p50 / p95: `232.01 µs` / `405.70 µs`
- Relay p50 / p95: `742.35 µs` / `1095.01 µs` (added p50: `510.34 µs`)
- Concurrent 8-stream SSE: `80/80` in `12.35 ms` (`6478.91 streams/s`)

## 2. Multi-Model Real Inference Suites

### Model: `nemotron-bolt`

#### Suite: `dedup`

| Mode | Pass | Prompt Tok | Cached Tok (`cache_n`) | Eval Tok (`prompt_n`) | Prefill (ms) | Total (ms) | Saved Bytes | Opt (µs) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| direct | 2/2 | 920.0 | 0.0 | 920.0 | 2075.9 | 2527.9 | 0.0 | 0.0 |
| opt_dedup | 2/2 | 450.0 | 0.0 | 450.0 | 1090.2 | 1542.9 | 1132.0 | 42.5 |

#### Suite: `kv-prefix`

| Mode | Pass | Prompt Tok | Cached Tok (`cache_n`) | Eval Tok (`prompt_n`) | Prefill (ms) | Total (ms) | Saved Bytes | Opt (µs) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| direct_shuffled | 4/4 | 802.0 | 1.0 | 801.0 | 1728.9 | 2551.1 | 0.0 | 0.0 |
| opt_sorted_kv | 4/4 | 802.0 | 756.0 | 48.5 | 433.4 | 1457.7 | 1117.0 | 156.0 |

#### Suite: `multi-slot`

| Mode | Pass | Prompt Tok | Cached Tok (`cache_n`) | Eval Tok (`prompt_n`) | Prefill (ms) | Total (ms) | Saved Bytes | Opt (µs) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| slot_pinned | 1/1 | 118.0 | 87.0 | 31.0 | 349.2 | 2317.0 | 0.0 | 145.0 |
| unpinned | 1/1 | 118.0 | 87.0 | 31.0 | 366.0 | 2336.7 | 0.0 | 0.0 |

#### Suite: `prune`

| Mode | Pass | Prompt Tok | Cached Tok (`cache_n`) | Eval Tok (`prompt_n`) | Prefill (ms) | Total (ms) | Saved Bytes | Opt (µs) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| direct | 2/2 | 4411.0 | 0.0 | 4411.0 | 8900.8 | 9167.6 | 0.0 | 0.0 |
| opt_compact | 2/2 | 3553.0 | 0.0 | 3553.0 | 7107.9 | 7350.7 | 1943.0 | 93.0 |
| opt_prune | 2/2 | 700.0 | 0.0 | 700.0 | 1654.8 | 1913.4 | 8701.0 | 85.0 |

#### Suite: `tool-compact`

| Mode | Pass | Prompt Tok | Cached Tok (`cache_n`) | Eval Tok (`prompt_n`) | Prefill (ms) | Total (ms) | Saved Bytes | Opt (µs) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| direct | 4/4 | 581.0 | 0.0 | 581.0 | 1341.2 | 3499.3 | 0.0 | 0.0 |
| opt_compact | 4/4 | 374.0 | 0.0 | 374.0 | 899.1 | 2797.6 | 461.0 | 36.5 |
| relay | 4/4 | 581.0 | 0.0 | 581.0 | 1365.2 | 3455.5 | 0.0 | 0.0 |

