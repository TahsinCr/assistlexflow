# AssistLLMFlow Benchmark Report

- **Device:** `CUDA0`
- **Rounds:** `2`
- **Context:** `16384`

## 2. Multi-Model Real Inference Suites

### Model: `qwen-2b-mtp`

#### Suite: `quality-stress`

| Mode | Pass | Prompt Tok | Cached Tok (`cache_n`) | Eval Tok (`prompt_n`) | Prefill (ms) | Total (ms) | Saved Bytes | Opt (µs) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| direct_default | 7/8 | 1268.5 | 0.0 | 1268.5 | 1046.1 | 2287.3 | 0.0 | 0.0 |
| opt_quality | 8/8 | 1188.5 | 0.0 | 1188.5 | 1005.3 | 1911.8 | 168.0 | 114.0 |

### Model: `gemma-4-e2b`

#### Suite: `quality-stress`

| Mode | Pass | Prompt Tok | Cached Tok (`cache_n`) | Eval Tok (`prompt_n`) | Prefill (ms) | Total (ms) | Saved Bytes | Opt (µs) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| direct_default | 7/8 | 839.0 | 0.0 | 839.0 | 365.2 | 2215.5 | 0.0 | 0.0 |
| opt_quality | 6/8 | 839.0 | 0.0 | 839.0 | 359.0 | 1606.5 | 168.0 | 134.0 |

