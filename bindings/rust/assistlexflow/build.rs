use std::env;
use std::path::{Path, PathBuf};

fn has_lib(dir: &Path) -> bool {
    let candidates = [
        "libassistlexflow.so",
        "libassistlexflow.dylib",
        "libassistlexflow.a",
        "assistlexflow.lib",
        "assistlexflow.dll",
    ];
    candidates.iter().any(|name| dir.join(name).exists())
}

fn main() {
    println!("cargo:rerun-if-env-changed=ASSISTLEXFLOW_LIB_DIR");

    if let Ok(dir) = env::var("ASSISTLEXFLOW_LIB_DIR") {
        let p = PathBuf::from(dir);
        println!("cargo:rustc-link-search=native={}", p.display());
        if p.join("libassistlexflow.so").exists() || p.join("libassistlexflow.dylib").exists() {
            println!("cargo:rustc-link-arg=-Wl,-rpath,{}", p.display());
        }
        println!("cargo:rustc-link-lib=assistlexflow");
        return;
    }

    let manifest = PathBuf::from(env::var("CARGO_MANIFEST_DIR").unwrap());
    let repo_root = manifest
        .parent()
        .and_then(Path::parent)
        .and_then(Path::parent)
        .map(PathBuf::from);

    if let Some(root) = repo_root {
        let search_dirs = [
            root.join("build/sdk/lib"),
            root.join("build/cpu/lib"),
            root.join("build/vulkan/lib"),
            root.join("build/cuda/lib"),
            root.join("build/lib"),
        ];
        for dir in &search_dirs {
            if has_lib(dir) {
                println!("cargo:rustc-link-search=native={}", dir.display());
                #[cfg(unix)]
                println!("cargo:rustc-link-arg=-Wl,-rpath,{}", dir.display());
                println!("cargo:rustc-link-lib=assistlexflow");
                return;
            }
        }
    }

    println!("cargo:rustc-link-lib=assistlexflow");
}
