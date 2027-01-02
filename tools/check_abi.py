"""Compare C99, ctypes and Rust SDK record layouts on the CI host."""
import ctypes
import importlib.util
import re
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
HEADER = ROOT / "include/assistlexflow/assistlexflow.h"


def main() -> None:
    spec = importlib.util.spec_from_file_location("_native", ROOT / "bindings/python/src/_native.py")
    assert spec and spec.loader
    native = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(native)
    rust = ROOT / "bindings/rust/assistlexflow/sys.rs"
    rs = [f'#[path = "{rust.as_posix()}"] mod sys;', 'use sys::*;', 'fn main() {']
    c = ['#include <assistlexflow/assistlexflow.h>', '#include <stdio.h>', 'int main(void) {']
    python = {}
    header = re.sub(r"/\*.*?\*/", "", HEADER.read_text(), flags=re.DOTALL)
    for name, body in re.findall(r"typedef struct (alf_\w+_t) \{([^}]+)\}", header):
        fields = re.findall(r"(\w+)(?:\[\d+\])?;", body)
        cls = getattr(native, name[:-2].title().replace("_", ""), None)
        if cls:
            assert fields == [f[0] for f in cls._fields_], name
            python[name] = ctypes.sizeof(cls)
        else:
            assert name == "alf_resource_usage_t", name  # Only exposed in Rust and C.
        c.append(f'printf("{name} %zu\\n", sizeof({name}));')
        rs.append(f'println!("{name} {{}}", std::mem::size_of::<{name}>());')
        for field in fields:
            key = f"{name}.{field}"
            c.append(f'printf("{key} %zu\\n", offsetof({name}, {field}));')
            rs.append(f'println!("{key} {{}}", std::mem::offset_of!({name}, {field}));')
            if cls:
                python[key] = getattr(cls, field).offset
    assert len(python) > 90
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        (work / "layout.c").write_text("\n".join(c + ["return 0;}"]))
        (work / "layout.rs").write_text("\n".join(rs + ["}"]))
        subprocess.run(["cc", "-std=c99", "-pedantic-errors", "-I", ROOT / "include",
                        "layout.c", "-o", "native"], cwd=work, check=True)
        subprocess.run(["rustc", "--edition=2021", "-Adead_code", "layout.rs"], cwd=work, check=True)
        expected = subprocess.check_output([work / "native"], text=True)
        assert expected == subprocess.check_output([work / "layout"], text=True), "Rust layout mismatch"
        for row in expected.splitlines():
            key, size = row.split()
            if key in python:
                assert python[key] == int(size), (key, python[key], size)
        print(f"Matched {len(expected.splitlines())} Rust and {len(python)} ctypes sizes and offsets")


if __name__ == "__main__":
    main()
