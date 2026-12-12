# AssistLLMFlow Benchmark Report

- **Device:** `CUDA0`
- **Rounds:** `2`
- **Context:** `8192`

## 2. Multi-Model Real Inference Suites

### Model: `qwen-0.8b`

#### Suite: `dedup`

| Mode | Pass | Prompt Tok | Cached Tok (`cache_n`) | Eval Tok (`prompt_n`) | Prefill (ms) | Total (ms) | Saved Bytes | Opt (µs) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| direct | 2/4 | 1157.5 | 0.0 | 1157.5 | 562.3 | 1107.1 | 0.0 | 0.0 |
| opt_dedup | 2/4 | 692.5 | 0.0 | 692.5 | 403.8 | 945.8 | 1132.0 | 40.5 |

#### Suite: `kv-prefix`

| Mode | Pass | Prompt Tok | Cached Tok (`cache_n`) | Eval Tok (`prompt_n`) | Prefill (ms) | Total (ms) | Saved Bytes | Opt (µs) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| direct_shuffled | 8/8 | 1507.5 | 0.0 | 1507.5 | 727.5 | 1566.9 | 0.0 | 0.0 |
| opt_sorted_kv | 8/8 | 1171.5 | 1100.0 | 72.0 | 138.2 | 974.8 | 1117.0 | 173.5 |

#### Suite: `multi-slot`

| Mode | Pass | Prompt Tok | Cached Tok (`cache_n`) | Eval Tok (`prompt_n`) | Prefill (ms) | Total (ms) | Saved Bytes | Opt (µs) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| slot_pinned | 2/2 | 125.0 | 90.0 | 35.0 | 84.0 | 1494.7 | 0.0 | 6.5 |
| unpinned | 2/2 | 125.0 | 90.0 | 35.0 | 88.1 | 1506.6 | 0.0 | 0.0 |

#### Suite: `prune`

| Mode | Pass | Prompt Tok | Cached Tok (`cache_n`) | Eval Tok (`prompt_n`) | Prefill (ms) | Total (ms) | Saved Bytes | Opt (µs) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| direct | 4/4 | 4540.5 | 0.0 | 4540.5 | 1942.8 | 2129.6 | 0.0 | 0.0 |
| opt_compact | 4/4 | 3682.5 | 0.0 | 3682.5 | 1585.6 | 1714.0 | 1943.0 | 94.5 |
| opt_prune | 4/4 | 928.5 | 0.0 | 928.5 | 473.2 | 655.2 | 8701.0 | 82.0 |

#### Suite: `tool-compact`

| Mode | Pass | Prompt Tok | Cached Tok (`cache_n`) | Eval Tok (`prompt_n`) | Prefill (ms) | Total (ms) | Saved Bytes | Opt (µs) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| direct | 8/8 | 804.0 | 0.0 | 804.0 | 498.1 | 2007.1 | 0.0 | 0.0 |
| opt_compact | 8/8 | 597.0 | 0.0 | 597.0 | 370.3 | 1853.9 | 461.0 | 35.0 |
| relay | 8/8 | 804.0 | 0.0 | 804.0 | 423.5 | 1977.5 | 0.0 | 0.0 |

### Model: `qwen-2b`

#### Suite: `dedup`

| Mode | Pass | Prompt Tok | Cached Tok (`cache_n`) | Eval Tok (`prompt_n`) | Prefill (ms) | Total (ms) | Saved Bytes | Opt (µs) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| direct | 4/4 | 1157.5 | 0.0 | 1157.5 | 917.6 | 1711.4 | 0.0 | 0.0 |
| opt_dedup | 4/4 | 692.5 | 0.0 | 692.5 | 620.3 | 1577.0 | 1132.0 | 68.5 |

#### Suite: `kv-prefix`

| Mode | Pass | Prompt Tok | Cached Tok (`cache_n`) | Eval Tok (`prompt_n`) | Prefill (ms) | Total (ms) | Saved Bytes | Opt (µs) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| direct_shuffled | 8/8 | 1507.5 | 0.0 | 1507.5 | 1182.0 | 2442.7 | 0.0 | 0.0 |
| opt_sorted_kv | 8/8 | 1171.5 | 1100.0 | 72.0 | 184.2 | 1389.3 | 1117.0 | 285.5 |

#### Suite: `multi-slot`

| Mode | Pass | Prompt Tok | Cached Tok (`cache_n`) | Eval Tok (`prompt_n`) | Prefill (ms) | Total (ms) | Saved Bytes | Opt (µs) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| slot_pinned | 2/2 | 125.0 | 90.0 | 35.0 | 133.4 | 2630.1 | 0.0 | 11.0 |
| unpinned | 2/2 | 125.0 | 90.0 | 35.0 | 137.2 | 2647.2 | 0.0 | 0.0 |

#### Suite: `prune`

| Mode | Pass | Prompt Tok | Cached Tok (`cache_n`) | Eval Tok (`prompt_n`) | Prefill (ms) | Total (ms) | Saved Bytes | Opt (µs) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| direct | 4/4 | 4540.5 | 0.0 | 4540.5 | 3334.6 | 3978.6 | 0.0 | 0.0 |
| opt_compact | 4/4 | 3682.5 | 0.0 | 3682.5 | 2618.0 | 3103.0 | 1943.0 | 203.5 |
| opt_prune | 4/4 | 928.5 | 0.0 | 928.5 | 799.9 | 1337.8 | 8701.0 | 155.5 |

#### Suite: `tool-compact`

| Mode | Pass | Prompt Tok | Cached Tok (`cache_n`) | Eval Tok (`prompt_n`) | Prefill (ms) | Total (ms) | Saved Bytes | Opt (µs) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| direct | 8/8 | 804.0 | 0.0 | 804.0 | 635.3 | 2598.8 | 0.0 | 0.0 |
| opt_compact | 8/8 | 597.0 | 0.0 | 597.0 | 519.8 | 2269.5 | 461.0 | 46.5 |
| relay | 8/8 | 804.0 | 0.0 | 804.0 | 649.2 | 2607.3 | 0.0 | 0.0 |

### Model: `qwen-4b`

#### Suite: `dedup`

| Mode | Pass | Prompt Tok | Cached Tok (`cache_n`) | Eval Tok (`prompt_n`) | Prefill (ms) | Total (ms) | Saved Bytes | Opt (µs) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| direct | 4/4 | 1157.5 | 0.0 | 1157.5 | 2354.0 | 3432.3 | 0.0 | 0.0 |
| opt_dedup | 4/4 | 692.5 | 0.0 | 692.5 | 1588.6 | 2663.1 | 1132.0 | 41.5 |

#### Suite: `kv-prefix`

| Mode | Pass | Prompt Tok | Cached Tok (`cache_n`) | Eval Tok (`prompt_n`) | Prefill (ms) | Total (ms) | Saved Bytes | Opt (µs) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| direct_shuffled | 8/8 | 1507.5 | 0.0 | 1507.5 | 3120.3 | 6214.5 | 0.0 | 0.0 |
| opt_sorted_kv | 8/8 | 1171.5 | 1100.0 | 72.0 | 490.9 | 3509.2 | 1117.0 | 147.5 |

#### Suite: `multi-slot`

| Mode | Pass | Prompt Tok | Cached Tok (`cache_n`) | Eval Tok (`prompt_n`) | Prefill (ms) | Total (ms) | Saved Bytes | Opt (µs) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| slot_pinned | 2/2 | 125.0 | 90.0 | 35.0 | 315.1 | 5570.9 | 0.0 | 7.5 |
| unpinned | 2/2 | 125.0 | 90.0 | 35.0 | 317.7 | 5533.4 | 0.0 | 0.0 |

#### Suite: `prune`

| Mode | Pass | Prompt Tok | Cached Tok (`cache_n`) | Eval Tok (`prompt_n`) | Prefill (ms) | Total (ms) | Saved Bytes | Opt (µs) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| direct | 4/4 | 4540.5 | 0.0 | 4540.5 | 8353.1 | 8932.7 | 0.0 | 0.0 |
| opt_compact | 4/4 | 3682.5 | 0.0 | 3682.5 | 6697.2 | 7166.6 | 1943.0 | 92.0 |
| opt_prune | 4/4 | 928.5 | 0.0 | 928.5 | 2013.3 | 2753.5 | 8701.0 | 82.5 |

#### Suite: `tool-compact`

| Mode | Pass | Prompt Tok | Cached Tok (`cache_n`) | Eval Tok (`prompt_n`) | Prefill (ms) | Total (ms) | Saved Bytes | Opt (µs) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| direct | 8/8 | 804.0 | 0.0 | 804.0 | 1693.3 | 6460.2 | 0.0 | 0.0 |
| opt_compact | 8/8 | 597.0 | 0.0 | 597.0 | 1335.0 | 5838.2 | 461.0 | 37.5 |
| relay | 8/8 | 804.0 | 0.0 | 804.0 | 1685.4 | 6463.2 | 0.0 | 0.0 |

