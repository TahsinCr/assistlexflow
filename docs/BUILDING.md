# Building AssistLexFlow

## Prerequisites

- **CMake:** 3.24 or newer
- **Generator:** Ninja (recommended)
- **Compiler:** C++20 and C99/C11 toolchain (`gcc`/`g++` 12+, `clang` 15+, Xcode CLT on macOS, or MSVC 2022+)
- **Optional GPU SDKs:** CUDA Toolkit (`cuda` preset), Vulkan SDK (`vulkan` preset), Apple Metal via Xcode (`metal` preset)
- **Optional SDK Test Runtimes:** Python 3.10+ (`unittest`) and Node.js 18+ (`--test`)

## CMake Presets

| Preset | Purpose | Output Directory |
| --- | --- | --- |
| `sdk` | Shared `libassistlexflow`, CLI, Node.js N-API addon, and C++ unit tests (`ALF_BUILD_LLAMA=OFF`) | `build/sdk` |
| `cpu` | Bundled `llama-server` (CPU) + `assistlexflow` + tests + benchmarks | `build/cpu` |
| `cuda` | Bundled `llama-server` (CUDA) + `assistlexflow` + tests + benchmarks | `build/cuda` |
| `vulkan` | Bundled `llama-server` (Vulkan) + `assistlexflow` + tests + benchmarks | `build/vulkan` |
| `metal` | Bundled `llama-server` (macOS Metal) + `assistlexflow` + tests + benchmarks | `build/metal` |

Upstream `llama.cpp` revision and SHA-256 are pinned in [cmake/LlamaSource.cmake](../cmake/LlamaSource.cmake) and [manifests/upstream.lock.json](../manifests/upstream.lock.json). Pass `-DASSISTLEXFLOW_LLAMA_ARCHIVE=/path/to/archive.tar.gz` (or `-DFETCHCONTENT_SOURCE_DIR_LLAMA_CPP=...`) for offline builds.

## Common Build & Install Commands

```sh
# Standalone SDK (fast build)
make sdk
make test
make install PREFIX=/tmp/assistlexflow-prefix

# Bundled CUDA or CPU server
make cuda JOBS=4
make test-cuda

# Python editable install & tests
python -m pip install --no-build-isolation --no-deps -e .
make test-python

# Node.js N-API tests
make test-node
```

## Installed Artifacts (`cmake --install`)

Installing from the `sdk` preset places:
- `lib/libassistlexflow.so*` (or `.dylib` / `bin/assistlexflow.dll`)
- `lib/cmake/AssistLexFlow/AssistLexFlowConfig.cmake` (`alf::assistlexflow`)
- `lib/assistlexflow/assistlexflow_node.node`
- `bin/assistlexflow`
- `include/assistlexflow/*.h{,pp}`
- `share/doc/assistlexflow/` (license, docs, manifests)
