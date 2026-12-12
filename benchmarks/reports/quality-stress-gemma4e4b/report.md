# AssistLLMFlow Benchmark Report

- **Device:** `CUDA0`
- **Rounds:** `2`
- **Context:** `16384`

## 2. Multi-Model Real Inference Suites

### Model: `gemma-4-e4b`

#### Suite: `quality-stress`

| Mode | Pass | Prompt Tok | Cached Tok (`cache_n`) | Eval Tok (`prompt_n`) | Prefill (ms) | Total (ms) | Saved Bytes | Opt (µs) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| direct_default | 8/8 | 839.0 | 0.0 | 839.0 | 1021.8 | 4374.1 | 0.0 | 0.0 |
| opt_quality | 8/8 | 839.0 | 0.0 | 839.0 | 1023.5 | 3598.0 | 168.0 | 112.5 |

