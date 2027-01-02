#!/usr/bin/env python3
"""Verify the built AssistLexFlow platform wheels and npm packages zero-config (no env overrides)."""

from __future__ import annotations

import argparse
import os
import subprocess
import sys
import tempfile
import venv
from pathlib import Path

from package_release import native_abi, python_version, version


def run(*args: str, env: dict[str, str] | None = None, cwd: Path) -> None:
    subprocess.run(args, cwd=cwd, env=env, check=True)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("dist", type=Path, help="Directory containing built wheels and npm tarballs")
    parser.add_argument("--python", default=sys.executable, help="Python interpreter used to create consumer venv")
    args = parser.parse_args()

    release = version()
    dist = args.dist.resolve()
    wheels = [p for p in dist.glob("assistlexflow-*.whl") if not p.name.startswith("assistlexflow_cuda-")]
    if not wheels:
        raise RuntimeError(f"No assistlexflow platform wheel found in {dist}")
    main_wheel = next((w for w in wheels if not w.name.endswith("-py3-none-any.whl")), wheels[0])
    cuda_wheels = list(dist.glob("assistlexflow_cuda-*.whl"))

    main_tgz = dist / f"assistlexflow-{release}.tgz"
    plat_tgzs = list(dist.glob(f"tahsincr-assistlexflow-[!c]*-{release}.tgz"))
    cuda_tgzs = list(dist.glob(f"tahsincr-assistlexflow-cuda-*-{release}.tgz"))
    if not main_tgz.is_file() or not plat_tgzs:
        raise RuntimeError(f"Missing npm main/platform tarballs in {dist}")

    clean_env = {
        k: v
        for k, v in os.environ.items()
        if k not in ("ASSISTLEXFLOW_LIB", "ASSISTLEXFLOW_NODE_ADDON", "GGML_BACKEND_PATH")
    }

    with tempfile.TemporaryDirectory(prefix="assistlexflow-consumer-") as directory:
        work = Path(directory)
        venv_dir = work / "venv"
        if Path(args.python).resolve() == Path(sys.executable).resolve():
            venv.create(venv_dir, with_pip=True)
        else:
            run(args.python, "-m", "venv", str(venv_dir), env=clean_env, cwd=work)
        vpy = str(venv_dir / ("Scripts/python.exe" if sys.platform == "win32" else "bin/python"))

        install_wheels = [str(main_wheel)]
        if cuda_wheels:
            install_wheels.append(str(cuda_wheels[0]))
        run(vpy, "-m", "pip", "install", "--no-deps", "--no-index", "--force-reinstall", *install_wheels, env=clean_env, cwd=work)

        maj, min_, pat = native_abi()
        abi_code = (maj << 16) | (min_ << 8) | pat
        run(
            vpy,
            "-c",
            """
import sys
import subprocess
from importlib.metadata import version
import assistlexflow as alf
from assistlexflow._native import find_bundled_server

assert alf.__version__ == version("assistlexflow") == sys.argv[1]
assert alf.version() == sys.argv[2]
assert alf.abi_version() == int(sys.argv[3])
caps = alf.capabilities()
assert caps.version == sys.argv[2] and caps.abi_version_code == int(sys.argv[3])
assert alf.ModelRegistry().list_models()
assert alf.recommend_model().family
hw = alf.hardware_profile()
assert hw.cpu_cores >= 1 and hw.ram_total_mb > 0
srv = find_bundled_server()
assert srv is not None, "Expected bundled llama-server inside platform wheel"
out_devs = subprocess.check_output([srv, "--list-devices"], text=True)
assert "Available devices:" in out_devs, out_devs
with alf.RequestOptimizer(alf.OptimizationConfig()) as opt:
    out, stats = opt.optimize('{"model":"local","messages":[{"role":"user","content":"hi"}]}')
    assert "messages" in out and stats.bytes_out > 0
""",
            python_version(release),
            release,
            str(abi_code),
            env=clean_env,
            cwd=work,
        )

        node_dir = work / "node_consumer"
        node_dir.mkdir()
        (node_dir / "package.json").write_text('{"private":true}', encoding="utf-8")
        npm = "npm.cmd" if sys.platform == "win32" else "npm"
        tgzs = [str(main_tgz), str(plat_tgzs[0])]
        if cuda_tgzs:
            tgzs.append(str(cuda_tgzs[0]))
        run(npm, "install", "--no-audit", "--no-fund", "--offline", *tgzs, env=clean_env, cwd=node_dir)

        node = "node.exe" if sys.platform == "win32" else "node"
        run(
            node,
            "--input-type=module",
            "-e",
            """
import assert from 'node:assert/strict';
import { execFileSync } from 'node:child_process';
import { version, abiVersion, capabilities, hardwareProfile, recommendModel, RequestOptimizer } from 'assistlexflow';
import { ModelRegistry } from 'assistlexflow/models';
import { findBundledServer } from './node_modules/assistlexflow/bindings/node/src/_addon.mjs';
import { RelayServer } from 'assistlexflow/relay';
import { LocalServer } from 'assistlexflow/server';

assert.equal(version(), process.argv[1]);
assert.equal(abiVersion(), Number(process.argv[2]));
assert.equal(capabilities().version, process.argv[1]);
assert.ok(new ModelRegistry().listModels().length > 0);
assert.ok(recommendModel().family);
assert.ok(hardwareProfile().cpuCores >= 1);
const srv = findBundledServer();
assert.ok(srv, 'Expected bundled llama-server in npm platform package');
const devs = execFileSync(srv, ['--list-devices'], { encoding: 'utf8' });
assert.ok(devs.includes('Available devices:'), devs);
assert.equal(typeof RelayServer, 'function');
assert.equal(typeof LocalServer, 'function');
const opt = new RequestOptimizer();
try {
  const { body } = opt.optimize({ model: 'local', messages: [{ role: 'user', content: 'hi' }] });
  assert.equal(JSON.parse(body).model, 'local');
} finally {
  opt.close();
}
""",
            release,
            str(abi_code),
            env=clean_env,
            cwd=node_dir,
        )
    print(f"Zero-config consumer verification passed for {release}")


if __name__ == "__main__":
    main()
