# AssistLexFlow (local-lm-runtime) — Developer Makefile
# Wraps CMake / CTest, native CLI, Node.js N-API, Python bindings, benchmarks, and maintenance tools.

SHELL := /usr/bin/env bash
.DEFAULT_GOAL := help

SDK_BUILD_DIR ?= build/sdk
CPU_BUILD_DIR ?= build/cpu
CUDA_BUILD_DIR ?= build/cuda
VULKAN_BUILD_DIR ?= build/vulkan
JOBS ?= 4
PREFIX ?= $(CURDIR)/$(SDK_BUILD_DIR)/install
PYTHON ?= python3

.PHONY: help all build sdk cpu cuda vulkan metal \
        test test-sdk test-cpu test-cuda test-python test-node \
        bench install check-updates clean distclean

help: ## Show available build, test, and maintenance targets
	@echo "AssistLexFlow Build & Maintenance Targets:"
	@LC_ALL=C grep -E '^[a-zA-Z0-9_-]+:[^#]*## .*$$' $(MAKEFILE_LIST) | \
		awk 'BEGIN {FS = ":[^#]*## "}; {printf "  \033[36m%-16s\033[0m %s\n", $$1, $$2}'

all: build ## Default alias for 'build'

build: sdk ## Build shared SDK library, CLI, tests, and Node.js addon

sdk: ## Configure and build standalone shared SDK + CLI + Node.js N-API addon (no llama.cpp build)
	cmake --preset sdk
	cmake --build --preset sdk -j$(JOBS)

cpu: ## Configure and build bundled llama-server + AssistLexFlow (CPU preset)
	cmake --preset cpu
	cmake --build --preset cpu -j$(JOBS)

cuda: ## Configure and build bundled llama-server + AssistLexFlow (CUDA preset)
	cmake --preset cuda
	cmake --build --preset cuda -j$(JOBS)

vulkan: ## Configure and build bundled llama-server + AssistLexFlow (Vulkan preset)
	cmake --preset vulkan
	cmake --build --preset vulkan -j$(JOBS)

metal: ## Configure and build bundled llama-server + AssistLexFlow (macOS Metal preset)
	cmake --preset metal
	cmake --build --preset metal -j$(JOBS)

test: test-sdk ## Run standalone SDK C/C++ CTest suite

test-sdk: ## Run CTest on $(SDK_BUILD_DIR)
	ctest --test-dir $(SDK_BUILD_DIR) --output-on-failure

test-cpu: ## Run CTest on $(CPU_BUILD_DIR)
	ctest --test-dir $(CPU_BUILD_DIR) --output-on-failure

test-cuda: ## Run CTest on $(CUDA_BUILD_DIR)
	ctest --test-dir $(CUDA_BUILD_DIR) --output-on-failure

test-python: ## Run Python 3.10+ SDK unit tests (requires assistlexflow installed in $(PYTHON))
	ASSISTLEXFLOW_LIB="$(CURDIR)/$(SDK_BUILD_DIR)/libassistlexflow.so" \
		$(PYTHON) -m unittest discover -s bindings/python/tests -v

test-node: ## Run Node.js 18+ N-API binding tests
	ASSISTLEXFLOW_NODE_ADDON="$(CURDIR)/$(SDK_BUILD_DIR)/bindings/node/assistlexflow_node.node" \
		node --test bindings/node/tests/test_node_api.mjs

bench: ## Run micro benchmark suite using $(CPU_BUILD_DIR)/bin/assistlexflow_bench
	./$(CPU_BUILD_DIR)/bin/assistlexflow_bench --suite micro

install: ## Install AssistLexFlow headers, libraries, CMake config, CLI, and docs to $(PREFIX)
	cmake --install $(SDK_BUILD_DIR) --prefix $(PREFIX)

check-updates: ## Check pinned revisions in manifests/upstream.lock.json
	$(PYTHON) tools/check_updates.py

clean: ## Remove SDK build directory ($(SDK_BUILD_DIR))
	rm -rf $(SDK_BUILD_DIR)

distclean: ## Remove generated build outputs and Python caches (preserves data/models)
	rm -rf $(SDK_BUILD_DIR) $(CPU_BUILD_DIR) $(CUDA_BUILD_DIR) $(VULKAN_BUILD_DIR)
	find bindings/python -name "__pycache__" -type d -exec rm -rf {} +
