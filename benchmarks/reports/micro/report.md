# AssistLLMFlow Benchmark Report

- **Device:** `CUDA0`
- **Rounds:** `2`
- **Context:** `16384`

## 1. Pure C++ Microbenchmarks

### Optimizer Throughput & Latency

| Size | Profile | Bytes In | Bytes Out | p50 (µs) | p95 (µs) | Throughput (MB/s) |
|---|---|---:|---:|---:|---:|---:|
| 1KB | passthrough | 4996 | 4996 | 0.43 | 0.44 | 10953.00 |
| 1KB | compact_only | 4996 | 4512 | 47.52 | 59.23 | 100.27 |
| 1KB | full_pipeline | 4996 | 3428 | 244.64 | 301.96 | 19.48 |
| 16KB | passthrough | 24200 | 24200 | 1.19 | 1.22 | 19475.88 |
| 16KB | compact_only | 24200 | 16940 | 309.52 | 328.88 | 74.56 |
| 16KB | full_pipeline | 24200 | 6630 | 162.93 | 358.95 | 141.65 |
| 128KB | passthrough | 160155 | 160155 | 2.92 | 2.94 | 52378.50 |
| 128KB | compact_only | 160155 | 104979 | 678.57 | 719.19 | 225.09 |
| 128KB | full_pipeline | 160155 | 29541 | 590.76 | 784.21 | 258.54 |
| 1MB | passthrough | 1257405 | 1257405 | 46.59 | 49.98 | 25741.22 |
| 1MB | compact_only | 1257405 | 815997 | 9117.76 | 19474.52 | 131.52 |
| 1MB | full_pipeline | 1257405 | 215475 | 9536.34 | 11582.02 | 125.75 |

### Relay Loopback Overhead & Concurrent SSE

- Direct p50 / p95: `240.79 µs` / `402.27 µs`
- Relay p50 / p95: `763.10 µs` / `997.45 µs` (added p50: `522.32 µs`)
- Concurrent 8-stream SSE: `80/80` in `9.62 ms` (`8314.54 streams/s`)

