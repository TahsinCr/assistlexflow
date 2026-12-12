# AssistLLMFlow Benchmark Report

- **Device:** `CUDA0`
- **Rounds:** `1`
- **Context:** `16384`

## 1. Pure C++ Microbenchmarks

### Optimizer Throughput & Latency

| Size | Profile | Bytes In | Bytes Out | p50 (µs) | p95 (µs) | Throughput (MB/s) |
|---|---|---:|---:|---:|---:|---:|
| 1KB | passthrough | 4996 | 4996 | 0.60 | 0.61 | 7994.22 |
| 1KB | compact_only | 4996 | 4512 | 56.82 | 64.56 | 83.85 |
| 1KB | full_pipeline | 4996 | 3428 | 168.52 | 228.04 | 28.27 |
| 16KB | passthrough | 24200 | 24200 | 0.90 | 0.99 | 25558.05 |
| 16KB | compact_only | 24200 | 16940 | 147.82 | 249.32 | 156.12 |
| 16KB | full_pipeline | 24200 | 6630 | 130.41 | 190.05 | 176.97 |
| 128KB | passthrough | 160155 | 160155 | 4.51 | 4.58 | 33892.31 |
| 128KB | compact_only | 160155 | 104979 | 709.00 | 958.83 | 215.43 |
| 128KB | full_pipeline | 160155 | 29541 | 595.61 | 813.88 | 256.44 |
| 1MB | passthrough | 1257405 | 1257405 | 47.21 | 48.31 | 25400.44 |
| 1MB | compact_only | 1257405 | 815997 | 6039.38 | 6668.26 | 198.56 |
| 1MB | full_pipeline | 1257405 | 215475 | 4431.10 | 4960.60 | 270.62 |

### Relay Loopback Overhead & Concurrent SSE

- Direct p50 / p95: `271.73 µs` / `444.72 µs`
- Relay p50 / p95: `730.07 µs` / `1070.38 µs` (added p50: `458.33 µs`)
- Concurrent 8-stream SSE: `80/80` in `12.79 ms` (`6253.71 streams/s`)

## 2. Multi-Model Real Inference Suites

### Model: `qwen-2b-mtp`

#### Suite: `dedup`

| Mode | Pass | Prompt Tok | Cached Tok (`cache_n`) | Eval Tok (`prompt_n`) | Prefill (ms) | Total (ms) | Saved Bytes | Opt (µs) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| direct | 2/2 | 1157.5 | 0.0 | 1157.5 | 1013.2 | 1758.2 | 0.0 | 0.0 |
| opt_dedup | 2/2 | 692.5 | 0.0 | 692.5 | 677.0 | 1834.4 | 1132.0 | 80.0 |

#### Suite: `kv-prefix`

| Mode | Pass | Prompt Tok | Cached Tok (`cache_n`) | Eval Tok (`prompt_n`) | Prefill (ms) | Total (ms) | Saved Bytes | Opt (µs) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| direct_shuffled | 4/4 | 1507.5 | 0.0 | 1507.5 | 1273.8 | 1981.4 | 0.0 | 0.0 |
| opt_sorted_kv | 4/4 | 1171.5 | 1100.0 | 73.5 | 250.2 | 984.2 | 1117.0 | 127.0 |

#### Suite: `multi-slot`

| Mode | Pass | Prompt Tok | Cached Tok (`cache_n`) | Eval Tok (`prompt_n`) | Prefill (ms) | Total (ms) | Saved Bytes | Opt (µs) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| slot_pinned | 1/1 | 125.0 | 90.0 | 35.0 | 122.3 | 2491.4 | 0.0 | 8.0 |
| unpinned | 1/1 | 125.0 | 90.0 | 35.0 | 130.9 | 2520.2 | 0.0 | 0.0 |

#### Suite: `prune`

| Mode | Pass | Prompt Tok | Cached Tok (`cache_n`) | Eval Tok (`prompt_n`) | Prefill (ms) | Total (ms) | Saved Bytes | Opt (µs) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| direct | 2/2 | 4540.5 | 0.0 | 4540.5 | 3548.0 | 3932.4 | 0.0 | 0.0 |
| opt_compact | 2/2 | 3682.5 | 0.0 | 3682.5 | 2852.9 | 3156.6 | 1943.0 | 79.0 |
| opt_prune | 2/2 | 928.5 | 0.0 | 928.5 | 829.7 | 1164.6 | 8701.0 | 90.0 |

#### Suite: `tool-compact`

| Mode | Pass | Prompt Tok | Cached Tok (`cache_n`) | Eval Tok (`prompt_n`) | Prefill (ms) | Total (ms) | Saved Bytes | Opt (µs) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| direct | 4/4 | 804.0 | 0.0 | 804.0 | 697.7 | 2257.6 | 0.0 | 0.0 |
| opt_compact | 4/4 | 597.0 | 0.0 | 597.0 | 563.4 | 1802.4 | 461.0 | 27.0 |
| relay | 4/4 | 804.0 | 0.0 | 804.0 | 698.9 | 2136.9 | 0.0 | 0.0 |

### Model: `gemma-4-e2b`

#### Suite: `dedup`

| Mode | Pass | Prompt Tok | Cached Tok (`cache_n`) | Eval Tok (`prompt_n`) | Prefill (ms) | Total (ms) | Saved Bytes | Opt (µs) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| direct | 2/2 | 920.0 | 0.0 | 920.0 | 427.6 | 942.1 | 0.0 | 0.0 |
| opt_dedup | 2/2 | 450.0 | 0.0 | 450.0 | 257.5 | 769.1 | 1132.0 | 46.0 |

#### Suite: `kv-prefix`

| Mode | Pass | Prompt Tok | Cached Tok (`cache_n`) | Eval Tok (`prompt_n`) | Prefill (ms) | Total (ms) | Saved Bytes | Opt (µs) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| direct_shuffled | 4/4 | 802.0 | 1.0 | 801.0 | 376.4 | 1102.8 | 0.0 | 0.0 |
| opt_sorted_kv | 4/4 | 802.0 | 756.0 | 48.5 | 122.8 | 956.5 | 1117.0 | 126.5 |

#### Suite: `multi-slot`

| Mode | Pass | Prompt Tok | Cached Tok (`cache_n`) | Eval Tok (`prompt_n`) | Prefill (ms) | Total (ms) | Saved Bytes | Opt (µs) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| slot_pinned | 1/1 | 118.0 | 87.0 | 31.0 | 99.0 | 1557.2 | 0.0 | 6.0 |
| unpinned | 1/1 | 118.0 | 87.0 | 31.0 | 100.9 | 1566.2 | 0.0 | 0.0 |

#### Suite: `prune`

| Mode | Pass | Prompt Tok | Cached Tok (`cache_n`) | Eval Tok (`prompt_n`) | Prefill (ms) | Total (ms) | Saved Bytes | Opt (µs) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| direct | 2/2 | 4411.0 | 0.0 | 4411.0 | 1772.8 | 2025.8 | 0.0 | 0.0 |
| opt_compact | 2/2 | 3553.0 | 0.0 | 3553.0 | 1409.4 | 1644.3 | 1943.0 | 110.5 |
| opt_prune | 2/2 | 700.0 | 0.0 | 700.0 | 366.0 | 592.6 | 8701.0 | 98.5 |

#### Suite: `tool-compact`

| Mode | Pass | Prompt Tok | Cached Tok (`cache_n`) | Eval Tok (`prompt_n`) | Prefill (ms) | Total (ms) | Saved Bytes | Opt (µs) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| direct | 4/4 | 581.0 | 0.0 | 581.0 | 294.2 | 2038.0 | 0.0 | 0.0 |
| opt_compact | 4/4 | 374.0 | 0.0 | 374.0 | 208.2 | 1529.7 | 461.0 | 32.5 |
| relay | 4/4 | 581.0 | 0.0 | 581.0 | 294.3 | 1653.4 | 0.0 | 0.0 |

