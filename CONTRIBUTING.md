# Contributing to AssistLexFlow

See the [build guide](docs/BUILDING.md) for platform dependencies and artifact checks.

## Development Setup

```bash
# Configure and build shared SDK, CLI, Node.js N-API addon, and tests (no llama.cpp build)
make sdk

# Configure and build bundled llama-server + AssistLexFlow (CPU or CUDA)
make cpu
make cuda

# Run C/C++ CTest suite
make test

# Run Python 3.10+ and Node.js 18+ binding tests
make test-python
make test-node
```

## Code Standards

- **C/C++ (`include/`, `src/`, `tests/`, `benchmarks/`):** C99 public ABI (`alf_*`), C++20 internal implementation compiled cleanly under `-Wall -Wextra -Wpedantic` (or `/W4 /utf-8` on MSVC), formatted with `.clang-format` (4-space indent, 120-column limit).
- **Python (`bindings/python/`, `tools/`):** Python 3.10+ with type annotations and PEP 561 `py.typed`. Keep Node `.d.mts` declarations aligned with the ESM exports.
- **Tests:** Add focused unit tests under `tests/` (`tests/test_main.cpp` harness) and matching checks in `bindings/python/tests/` and `bindings/node/tests/`. Keep 0.8B models out of benchmark suites and maintain default/minimum `65536` context compatibility.
- **Licenses:** All third-party attributions and licenses must be recorded in `NOTICE` and `manifests/licenses/`.

## Pull Requests

1. Keep commits focused and descriptive (Conventional Commits style: `feat(optimizer): ...`, `fix(relay): ...`, `chore(tests): ...`).
2. Run affected tests (`ctest`, Python SDK tests, Node.js SDK tests) and update `CHANGELOG.md` for user-visible changes.
