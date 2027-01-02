#!/usr/bin/env python3
"""Build, test, and stage one native AssistLexFlow CI platform."""

from __future__ import annotations

import argparse
import hashlib
import os
import platform
import shutil
import subprocess
import sys
import tarfile
import urllib.request
from pathlib import Path

from package_release import ROOT, normalized_machine, package, version


def run(*args: str, env: dict[str, str] | None = None, cwd: Path = ROOT) -> None:
    subprocess.run(args, cwd=cwd, env=env, check=True)


def installed_env(stage: Path) -> dict[str, str]:
    library_name = {"Windows": "assistlexflow-2.dll", "Darwin": "libassistlexflow.2.dylib"}.get(
        platform.system(), "libassistlexflow.so.2"
    )
    library = next(stage.rglob(library_name))
    addon = next(stage.rglob("assistlexflow_node.node"))
    return {**os.environ, "ASSISTLEXFLOW_LIB": str(library), "ASSISTLEXFLOW_NODE_ADDON": str(addon)}


def node_sdk(directory: Path, system: str, machine: str) -> list[str]:
    node_version = subprocess.check_output(["node", "--version"], text=True).strip()
    archive = f"node-{node_version}-headers.tar.gz"
    base = f"https://nodejs.org/dist/{node_version}"
    with urllib.request.urlopen(f"{base}/SHASUMS256.txt", timeout=30) as response:
        hashes = {
            name.lstrip("*"): digest
            for digest, name in (line.split() for line in response.read().decode().splitlines())
        }

    def download(name: str) -> Path:
        path = directory / Path(name).name
        with urllib.request.urlopen(f"{base}/{name}", timeout=60) as response:
            data = response.read()
        if hashlib.sha256(data).hexdigest() != hashes[name]:
            raise RuntimeError(f"Checksum mismatch: {name}")
        path.write_bytes(data)
        return path

    directory.mkdir(parents=True, exist_ok=True)
    with tarfile.open(download(archive)) as headers:
        headers.extractall(directory, filter="data")
    flags = [f"-DNODE_API_INCLUDE_DIR={directory / ('node-' + node_version) / 'include/node'}"]
    if system == "windows":
        arch = "arm64" if machine == "arm64" else "x64"
        flags.append(f"-DNODE_API_LIBRARY={download(f'win-{arch}/node.lib')}")
    return flags


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, default=ROOT / "build" / "ci")
    parser.add_argument("--archive-dir", type=Path)
    parser.add_argument("--node-include", type=Path, help="Use local Node headers on Unix")
    parser.add_argument("--llama-source-dir", type=Path, help="Optional local llama.cpp source checkout")
    parser.add_argument("--build-llama", action="store_true", help="Bundle upstream llama-server")
    parser.add_argument("--backend-dl", action="store_true", help="Use GGML dynamic backend plugins")
    parser.add_argument("--vulkan", action="store_true")
    parser.add_argument("--cuda", action="store_true")
    parser.add_argument("--metal", action="store_true")
    args = parser.parse_args()

    build = args.build_dir.resolve()
    system = platform.system().lower()
    machine = normalized_machine()
    if args.node_include and system != "windows":
        flags = [f"-DNODE_API_INCLUDE_DIR={args.node_include.resolve()}"]
    else:
        flags = node_sdk(build / "node-sdk", system, machine)

    if args.llama_source_dir:
        flags.append(f"-DFETCHCONTENT_SOURCE_DIR_LLAMA_CPP={args.llama_source_dir.resolve()}")
    if system != "windows":
        flags += ["-DCMAKE_BUILD_TYPE=Release"]
        if shutil.which("ninja") and not (build / "CMakeCache.txt").exists():
            flags += ["-G", "Ninja"]
        if os.environ.get("CCACHE_DIR"):
            flags += ["-DCMAKE_C_COMPILER_LAUNCHER=ccache", "-DCMAKE_CXX_COMPILER_LAUNCHER=ccache"]

    run(
        "cmake",
        "-S",
        str(ROOT),
        "-B",
        str(build),
        *flags,
        "-DBUILD_SHARED_LIBS=ON" if args.backend_dl else "-DBUILD_SHARED_LIBS=OFF",
        "-DALF_BUILD_SHARED=ON",
        f"-DALF_BUILD_LLAMA={'ON' if args.build_llama else 'OFF'}",
        f"-DALF_BACKEND_DL={'ON' if args.backend_dl else 'OFF'}",
        "-DALF_ENABLE_CLI=ON",
        "-DALF_ENABLE_NODE_BINDING=ON",
        "-DASSISTLEXFLOW_BUILD_TESTS=ON",
        "-DASSISTLEXFLOW_BUILD_BENCHMARKS=OFF",
        f"-DGGML_VULKAN={'ON' if args.vulkan else 'OFF'}",
        f"-DGGML_CUDA={'ON' if args.cuda else 'OFF'}",
        f"-DGGML_METAL={'ON' if args.metal else 'OFF'}",
    )
    jobs = str(min(3, os.cpu_count() or 2))
    run("cmake", "--build", str(build), "--config", "Release", "--parallel", jobs)

    stage = build / "installed"
    run("cmake", "--install", str(build), "--config", "Release", "--prefix", str(stage))
    cli = stage / "bin" / ("assistlexflow.exe" if system == "windows" else "assistlexflow")
    env = installed_env(stage)
    if system == "windows":
        extra_paths = [str(stage / "bin"), str(build / "bin" / "Release"), str(build / "Release")]
        env["PATH"] = os.pathsep.join(extra_paths + [env.get("PATH", "")])
    if subprocess.check_output([str(cli), "--version"], cwd=build, env=env, text=True).strip() != version():
        raise RuntimeError("Installed CLI version does not match release metadata")
    run(str(cli), "info", cwd=build, env=env)
    run("ctest", "--test-dir", str(build), "-C", "Release", "--output-on-failure", "--parallel", jobs, env=env)
    run(sys.executable, "bindings/python/tests/test_python_api.py", env=env)
    node_cmd = "node.exe" if system == "windows" else "node"
    run(node_cmd, "--test", "bindings/node/tests/test_node_api.mjs", env=env)

    if args.archive_dir:
        backend = "cuda" if args.cuda else ("metal" if args.metal else ("vulkan" if args.vulkan else "sdk"))
        package(build, args.archive_dir.resolve(), sdk_only=False, backend_label=backend)


if __name__ == "__main__":
    main()
