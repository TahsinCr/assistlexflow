# AssistLLMFlow Benchmark Report

- **Device:** `CUDA0`
- **Rounds:** `2`
- **Context:** `16384`

## 2. Multi-Model Real Inference Suites

### Model: `qwen-2b-mtp`

#### Suite: `quality-stress`

| Mode | Pass | Prompt Tok | Cached Tok (`cache_n`) | Eval Tok (`prompt_n`) | Prefill (ms) | Total (ms) | Saved Bytes | Opt (µs) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| direct_default | 7/8 | 1268.5 | 0.0 | 1268.5 | 1036.8 | 2240.2 | 0.0 | 0.0 |
| opt_quality | 8/8 | 1188.5 | 0.0 | 1188.5 | 978.6 | 1857.3 | 190.0 | 130.5 |

### Model: `gemma-4-e2b`

#### Suite: `quality-stress`

| Mode | Pass | Prompt Tok | Cached Tok (`cache_n`) | Eval Tok (`prompt_n`) | Prefill (ms) | Total (ms) | Saved Bytes | Opt (µs) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| direct_default | 7/8 | 839.0 | 0.0 | 839.0 | 373.8 | 2358.9 | 0.0 | 0.0 |
| opt_quality | 6/8 | 839.0 | 0.0 | 839.0 | 369.6 | 1610.0 | 190.0 | 110.5 |

