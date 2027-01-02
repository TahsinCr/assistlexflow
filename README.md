# AssistLexFlow

[![CI][ci-shield]][ci-url]
[![Python 3.10+][python-shield]][python-url]
[![Node.js 18+][node-shield]][node-url]
[![PyPI][pypi-shield]][pypi-url]
[![npm][npm-shield]][npm-url]
[![C99 / C++20][native-shield]][api-url]
[![TypeScript declarations][typescript-shield]][api-url]
[![GPL-3.0-only][license-shield]][license-url]

**English** | [Türkçe](README-TR.md)

[API guide](docs/API.md) · [Build guide](docs/BUILDING.md) · [Changelog](CHANGELOG.md) · [Contributing](CONTRIBUTING.md) · [Security](SECURITY.md) · [Fork][fork-url] · [Issues][issues-url]

AssistLexFlow (`local-lm-runtime`) is a pure **C++20** runtime, C99 ABI, HTTP/1.1 optimization relay, and process orchestrator built as the language-model sibling to [AssistVoxFlow](https://github.com/TahsinCr/assistvoxflow). It sits between agent frameworks and upstream `llama.cpp` (`llama-server`) to stabilize KV-cache prefixes, reduce prompt prefill latency, enforce lossless/controlled request optimization, and auto-scale runtime parameters to host hardware.

```text
Agent Application  ──▶  AssistLexFlow (C++20 / C99 ABI)  ──▶  llama-server (GGUF)
                        RequestOptimizer + RelayServer         CUDA / Metal / Vulkan / CPU
```

| Capability | Components |
| --- | --- |
| Lossless token optimization | Strict RFC 8259 tool JSON compaction, argument compaction, canonical tool sorting, redundant schema pruning, and whitespace normalization skipping fenced code blocks. |
| Memory & long-context recall | Identical tool-output deduplication (`--dedup-tools`), optional old tool-output pruning (`--prune-old-tools`) with salient middle-section `facts` retention, and `65536` default context baseline. |
| KV-cache & live stability | Prefix `cache_prompt` pinning, multi-slot routing (`X-AssistLexFlow-Slot`, `id_slot`), `SamplingProfile` (`tool_strict`, `balanced`, `voice_fast`), `GET /props` pass-through, and streaming `SseRepetitionGuard`. |
| Auto-scaling & isolation | Cross-platform hardware probing (`hardware_profile()`), `ModelRegistry` recommendation, `plan_server_config()` (`--auto`), explicit override preservation, and Linux OOM child isolation (`setsid()`, `oom_score_adj = 900`). |
| Native bindings & CLI | C99 public ABI (`alf_*`), C++20 umbrella header (`assistlexflow.hpp`), typed Python 3.10+ SDK (`assistlexflow`), Node.js 18+ N-API/ESM SDK with `.d.mts` types, and the `assistlexflow` CLI. |

## Install AssistLexFlow 2.0.0

Default Python and Node.js packages install ready to run zero-config — platform wheels and `@tahsincr/assistlexflow-*` packages bundle `libassistlexflow`, `assistlexflow_node.node`, `assistlexflow` CLI, `llama-server`, and dynamic CPU + Vulkan (macOS Metal) backends:

```sh
# Python (CPU + Vulkan on Linux/Windows, CPU + Metal on macOS)
python -m pip install assistlexflow==2.0.0

# Python with optional NVIDIA CUDA backend plugin (adds CUDA alongside CPU + Vulkan)
python -m pip install "assistlexflow[cuda]==2.0.0"

# Node.js 18+ (automatically installs the matching @tahsincr/assistlexflow-* platform package)
npm install assistlexflow@2.0.0
```

For manual/offline native archive extraction from [GitHub Releases][version-url] or source builds, set `ASSISTLEXFLOW_LIB` and `ASSISTLEXFLOW_NODE_ADDON`:

| Platform | Shared runtime for `ASSISTLEXFLOW_LIB` | Addon for `ASSISTLEXFLOW_NODE_ADDON` |
| --- | --- | --- |
| Linux x86-64 | `lib/libassistlexflow.so` | `lib/assistlexflow/assistlexflow_node.node` |
| macOS arm64 | `lib/libassistlexflow.dylib` | `lib/assistlexflow/assistlexflow_node.node` |
| Windows x86-64 | `bin/assistlexflow-2.dll` | `bin/assistlexflow_node.node` |

```sh
export ASSISTLEXFLOW_LIB=/path/to/assistlexflow/lib/libassistlexflow.so
export ASSISTLEXFLOW_NODE_ADDON=/path/to/assistlexflow/lib/assistlexflow/assistlexflow_node.node
```

## SDK Quick Start

**Python 3.10+:**

```python
import assistlexflow as alf

print(alf.capabilities())
spec = alf.recommend_model()

with alf.LocalServer(alf.ServerConfig(model="data/models/Qwen3.5-2B-Q4_K_S.gguf", auto_scale=True)) as srv:
    srv.wait_ready()
    opt_cfg = alf.OptimizationConfig(
        compact_all_tool_json=True,
        compact_tool_schemas=True,
        sort_tools_canonically=True,
        ensure_cache_prompt=True,
        sampling_profile=alf.SamplingProfile.BALANCED,
    )
    with alf.RelayServer(alf.RelayConfig(upstream=srv.base_url, port=8081, optimization=opt_cfg)) as relay:
        print("Relay listening on", relay.base_url)
```

**Node.js 18+ / TypeScript (async-first N-API):**

```js
import { capabilities, recommendModel, RequestOptimizer, RelayServer, LocalServer } from 'assistlexflow';

console.log(capabilities(), recommendModel());

const opt = new RequestOptimizer({ compactAllToolJson: true, ensureCachePrompt: true, samplingProfile: 'balanced' });
const { body, stats } = opt.optimize({ model: 'local', messages: [{ role: 'user', content: 'Hello' }] });
opt.close();

await using srv = new LocalServer({ model: 'data/models/Qwen3.5-2B-Q4_K_S.gguf', autoScale: true, autoProvisionServer: true });
await srv.start();
await srv.waitReady();
console.log('Active backend:', srv.activeBackend);
```

**C++20:**

```cpp
#include <assistlexflow/assistlexflow.hpp>
#include <iostream>

int main() {
    std::cout << assistlexflow::version() << '\n';
    auto hw = assistlexflow::probe_hardware();
    std::cout << hw.best_backend << " VRAM=" << hw.vram_total_mb << " MB\n";
}
```

## Build & Run Locally

Requires CMake 3.24+, Ninja, and a C++20 compiler. Upstream `llama.cpp` is fetched at configure time via [cmake/LlamaSource.cmake](cmake/LlamaSource.cmake) (or supplied offline with `-DASSISTLEXFLOW_LLAMA_ARCHIVE=/path/to/llama.tar.gz`).

```sh
# 1. Build standalone SDK (libassistlexflow, CLI, Node.js addon, unit tests)
make sdk
make test

# 2. Build bundled llama-server + AssistLexFlow (dynamic Vulkan or CUDA)
cmake --preset package-vulkan && cmake --build --preset package-vulkan
./build/package-vulkan/bin/assistlexflow info
```

Quick CLI workflow:

```sh
assistlexflow serve --model data/models/Qwen3.5-2B-Q4_K_S.gguf --auto --context 65536 --port 8080
assistlexflow relay --upstream http://127.0.0.1:8080 --port 8081 \
  --compact-all-tools --compact-schemas --sort-tools --dedup-tools \
  --cache-prompt --profile balanced --repetition-guard
assistlexflow chat "Hello" --base-url http://127.0.0.1:8081/v1
```

See [docs/BUILDING.md](docs/BUILDING.md), [docs/API.md](docs/API.md), and [benchmarks/README.md](benchmarks/README.md) for full details.

## License

AssistLexFlow is licensed under **GPL-3.0-only** ([LICENSE](LICENSE), [COPYRIGHT](COPYRIGHT)). Third-party upstream attributions are recorded in [NOTICE](NOTICE) and [manifests/licenses/](manifests/licenses).

[ci-shield]: https://img.shields.io/github/actions/workflow/status/TahsinCr/assistlexflow/ci.yml?branch=main&style=for-the-badge&label=CI&logo=github&logoColor=white
[ci-url]: https://github.com/TahsinCr/assistlexflow/actions/workflows/ci.yml?query=branch%3Amain
[version-url]: https://github.com/TahsinCr/assistlexflow/releases/tag/v2.0.0
[python-shield]: https://img.shields.io/badge/Python-3.10%2B-3776AB.svg?style=for-the-badge&logo=python&logoColor=white
[python-url]: https://www.python.org/downloads/
[node-shield]: https://img.shields.io/badge/Node.js-18%2B-339933.svg?style=for-the-badge&logo=node.js&logoColor=white
[node-url]: https://nodejs.org/en/download
[pypi-shield]: https://img.shields.io/pypi/v/assistlexflow?style=for-the-badge&label=PyPI&logo=pypi&logoColor=white&color=3775A9
[pypi-url]: https://pypi.org/project/assistlexflow/2.0.0/
[npm-shield]: https://img.shields.io/npm/v/assistlexflow?style=for-the-badge&label=npm&logo=npm&logoColor=white&color=CB3837
[npm-url]: https://www.npmjs.com/package/assistlexflow/v/2.0.0
[native-shield]: https://img.shields.io/badge/Native-C99%20%2F%20C%2B%2B20-00599C.svg?style=for-the-badge&logo=cplusplus&logoColor=white
[typescript-shield]: https://img.shields.io/badge/Types-TypeScript-3178C6.svg?style=for-the-badge&logo=typescript&logoColor=white
[license-shield]: https://img.shields.io/badge/license-GPL--3.0--only-blue.svg?style=for-the-badge
[license-url]: https://github.com/TahsinCr/assistlexflow/blob/main/LICENSE
[api-url]: https://github.com/TahsinCr/assistlexflow/blob/main/docs/API.md
[fork-url]: https://github.com/TahsinCr/assistlexflow/fork
[issues-url]: https://github.com/TahsinCr/assistlexflow/issues
