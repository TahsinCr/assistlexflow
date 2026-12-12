# AssistLLMFlow Benchmark Report

- **Device:** `CUDA0`
- **Rounds:** `2`
- **Context:** `16384`

## 2. Multi-Model Real Inference Suites

### Model: `nemotron-bolt`

#### Suite: `quality-stress`

| Mode | Pass | Prompt Tok | Cached Tok (`cache_n`) | Eval Tok (`prompt_n`) | Prefill (ms) | Total (ms) | Saved Bytes | Opt (µs) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| direct_default | 8/8 | 839.0 | 0.0 | 839.0 | 1776.6 | 3215.4 | 0.0 | 0.0 |
| opt_quality | 8/8 | 839.0 | 0.0 | 839.0 | 1781.3 | 3239.8 | 168.0 | 126.0 |

