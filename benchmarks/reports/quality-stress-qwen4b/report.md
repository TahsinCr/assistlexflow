# AssistLLMFlow Benchmark Report

- **Device:** `CUDA0`
- **Rounds:** `2`
- **Context:** `16384`

## 2. Multi-Model Real Inference Suites

### Model: `qwen-4b-mtp`

#### Suite: `quality-stress`

| Mode | Pass | Prompt Tok | Cached Tok (`cache_n`) | Eval Tok (`prompt_n`) | Prefill (ms) | Total (ms) | Saved Bytes | Opt (µs) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| direct_default | 7/8 | 1268.5 | 0.0 | 1268.5 | 2425.7 | 3987.8 | 0.0 | 0.0 |
| opt_quality | 7/8 | 1188.5 | 0.0 | 1188.5 | 2294.2 | 3374.0 | 168.0 | 106.5 |

