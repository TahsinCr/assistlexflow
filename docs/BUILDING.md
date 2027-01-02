# Building AssistLexFlow

## Prerequisites

- **CMake:** 3.24 or newer
- **Generator:** Ninja (recommended)
- **Compiler:** C++20 and C99/C11 toolchain (`gcc`/`g++` 12+, `clang` 15+, Xcode CLT on macOS, or MSVC 2022+)
- **Optional GPU SDKs:** Vulkan SDK (`package-vulkan` / `vulkan`), CUDA Toolkit (`package-cuda` / `cuda`), Apple Metal via Xcode (`package-metal` / `metal`)
- **Optional SDK Test & Packaging Tools:** Python 3.10+ (`build`, `wheel`, `twine`, `unittest`) and Node.js 18+ (`npm`, `--test`)

## CMake Presets

| Preset | Purpose | Output Directory |
| --- | --- | --- |
| `sdk` | Shared `libassistlexflow`, CLI, Node.js N-API addon, and tests (`ALF_BUILD_LLAMA=OFF`) | `build/sdk` |
| `package-vulkan` | Portable shared `libassistlexflow` + dynamic CPU + Vulkan `llama-server` backends (`ALF_BACKEND_DL=ON`) | `build/package-vulkan` |
| `package-cuda` | Portable build with dynamic CUDA backend plugin (`ggml-cuda` target) | `build/package-cuda` |
| `package-metal` | Portable macOS arm64 shared runtime + dynamic CPU + Metal backends | `build/package-metal` |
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

# Portable dynamic backend build (CPU + Vulkan)
cmake --preset package-vulkan
cmake --build --preset package-vulkan --parallel
ctest --test-dir build/package-vulkan --output-on-failure

# Python editable install & tests
python -m pip install --no-build-isolation --no-deps -e .
make test-python

# Node.js N-API tests
make test-node
```

## Packaging & Release Verification

`tools/package_release.py` builds the Python sdist/platform `.whl`, optional `assistlexflow_cuda` `.whl`, npm main `.tgz`, npm platform `@tahsincr/assistlexflow-*` `.tgz`, optional `@tahsincr/assistlexflow-cuda-*` `.tgz`, native archive, and `SHA256SUMS`:

```sh
python3 tools/package_release.py --check-version --release-tag
python3 tools/package_release.py --build-dir build/package-vulkan --cuda-build-dir build/package-cuda --backend-label vulkan --output-dir dist
python3 tools/ci_sdk.py dist
```

The source and npm release version use SemVer (`1.1.1`), Python distributions use PEP 440 (`1.1.1`), and CMake uses `1.1.1`. Native ABI 2.0.0 (`0x020000`) is independent. Shared library identities are `libassistlexflow.so.2`, `libassistlexflow.2.dylib` and `assistlexflow-2.dll`.

### PyPI and npm Release Bootstrap

Run `.github/workflows/release.yml` manually with **Publish** disabled to build and validate `verified-release`. Before tagging `v1.1.1`, configure PyPI pending publishers (`assistlexflow` and `assistlexflow-cuda` on environment `pypi`), perform the one-time initial npm publish from `verified-release` (`assistlexflow-1.1.1.tgz` and `@tahsincr/assistlexflow-*` tarballs under `--tag latest`), and add npm Trusted Publishing (`workflow: release.yml`, environment `npm`). Then tag and push:

```sh
git tag -s v1.1.1 RELEASE_COMMIT_SHA -m "Release v1.1.1"
git push origin refs/tags/v1.1.1
```

## Installed Artifacts (`cmake --install`)

Installing from the `package-vulkan` or `sdk` preset places:
- `lib/libassistlexflow.so*` (or `.dylib` / `bin/assistlexflow-2.dll`)
- `lib/cmake/AssistLexFlow/AssistLexFlowConfig.cmake` (`alf::assistlexflow`)
- `lib/assistlexflow/assistlexflow_node.node`
- `bin/assistlexflow`, `bin/llama-server`, and dynamic backend modules (`libggml-cpu.so`, `libggml-vulkan.so`, etc.)
- `include/assistlexflow/*.h{,pp}`
- `share/assistlexflow/` (license, docs, manifests)
