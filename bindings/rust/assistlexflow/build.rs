use std::env;
use std::path::{Path, PathBuf};
use std::process::Command;

fn static_lib_name(target_os: &str) -> &'static str {
    if target_os == "windows" {
        "assistlexflow.lib"
    } else {
        "libassistlexflow.a"
    }
}

fn shared_lib_names(target_os: &str) -> &'static [&'static str] {
    match target_os {
        "windows" => &["assistlexflow-2.dll", "assistlexflow-2.lib", "libassistlexflow-2.dll.a"],
        "macos" | "ios" => &["libassistlexflow.dylib"],
        _ => &["libassistlexflow.so"],
    }
}

fn find_prebuilt_lib(
    dir: &Path,
    target_os: &str,
) -> Option<(PathBuf, bool)> {
    let static_name = static_lib_name(target_os);
    if shared_lib_names(target_os)
        .iter()
        .any(|name| *name != static_name && dir.join(name).exists())
    {
        return Some((dir.to_path_buf(), true));
    }
    if dir.join(static_name).exists() {
        return Some((dir.to_path_buf(), false));
    }
    None
}

fn link_static_deps(target_os: &str, build_dir: &Path) {
    let httplib_candidates = [
        build_dir.join("libalf_cpp_httplib.a"),
        build_dir.join("../libalf_cpp_httplib.a"),
        build_dir.join("../../Release/alf_cpp_httplib.lib"),
        build_dir.join("Release/alf_cpp_httplib.lib"),
        build_dir.join("alf_cpp_httplib.lib"),
    ];
    if let Some(found) = httplib_candidates.into_iter().find(|p| p.is_file()) {
        if let Some(dir) = found.parent() {
            println!("cargo:rustc-link-search=native={}", dir.display());
        }
        println!("cargo:rustc-link-lib=static=alf_cpp_httplib");
    }

    if target_os == "windows" {
        println!("cargo:rustc-link-lib=dylib=ws2_32");
        println!("cargo:rustc-link-lib=dylib=winhttp");
    } else {
        match target_os {
            "macos" | "ios" => println!("cargo:rustc-link-lib=dylib=c++"),
            "linux" | "android" => {
                println!("cargo:rustc-link-lib=dylib=stdc++");
                println!("cargo:rustc-link-lib=dylib=dl");
                println!("cargo:rustc-link-lib=dylib=pthread");
            }
            _ => {}
        }
    }
}

fn build_from_vendor_cmake(manifest_dir: &Path, target_os: &str) -> (PathBuf, PathBuf) {
    let vendor_dir = manifest_dir.join("vendor");
    if !vendor_dir.join("CMakeLists.txt").is_file() {
        panic!(
            "Could not locate assistlexflow native library and no vendored CMakeLists.txt found. \
             Build with CMake (-DALF_BUILD_SHARED=ON), set ASSISTLEXFLOW_LIB_DIR, \
             or stage the crate with tools/package_rust_crates.py."
        );
    }

    let out_dir = PathBuf::from(env::var("OUT_DIR").expect("OUT_DIR missing"));
    let build_dir = out_dir.join("alf_core_build");

    let status = Command::new("cmake")
        .arg("-S")
        .arg(&vendor_dir)
        .arg("-B")
        .arg(&build_dir)
        .arg("-DCMAKE_BUILD_TYPE=Release")
        .arg("-DALF_BUILD_SHARED=OFF")
        .arg("-DALF_BUILD_LLAMA=OFF")
        .arg("-DALF_ENABLE_CLI=OFF")
        .arg("-DALF_ENABLE_NODE_BINDING=OFF")
        .arg("-DASSISTLEXFLOW_BUILD_TESTS=OFF")
        .arg("-DASSISTLEXFLOW_BUILD_BENCHMARKS=OFF")
        .arg("-DCMAKE_POSITION_INDEPENDENT_CODE=ON")
        .status()
        .expect("failed to invoke cmake");
    assert!(status.success(), "cmake configure failed for assistlexflow");

    let jobs = env::var("CMAKE_BUILD_PARALLEL_LEVEL")
        .ok()
        .and_then(|s| s.parse::<usize>().ok())
        .filter(|&n| n > 0)
        .unwrap_or_else(|| {
            std::thread::available_parallelism()
                .map(|n| n.get().clamp(1, 4))
                .unwrap_or(2)
        });

    let build_status = Command::new("cmake")
        .arg("--build")
        .arg(&build_dir)
        .arg("--config")
        .arg("Release")
        .arg("--target")
        .arg("assistlexflow")
        .arg("--parallel")
        .arg(jobs.to_string())
        .status()
        .expect("failed to invoke cmake --build");
    assert!(build_status.success(), "cmake build failed for assistlexflow");

    let static_name = static_lib_name(target_os);
    let lib_dir = [
        build_dir.join("lib/Release"),
        build_dir.join("lib"),
        build_dir.join("Release"),
        build_dir.clone(),
    ]
    .into_iter()
    .find(|d| d.join(static_name).is_file())
    .unwrap_or_else(|| build_dir.join("lib"));

    (lib_dir, build_dir)
}

fn main() {
    println!("cargo:rerun-if-env-changed=ASSISTLEXFLOW_LIB_DIR");
    println!("cargo:rerun-if-env-changed=DOCS_RS");

    if env::var_os("DOCS_RS").is_some() {
        return;
    }

    let manifest_dir = PathBuf::from(env::var("CARGO_MANIFEST_DIR").unwrap());
    let target_os = env::var("CARGO_CFG_TARGET_OS").unwrap_or_default();

    let shared_name = if target_os == "windows" { "assistlexflow-2" } else { "assistlexflow" };
    if let Ok(explicit) = env::var("ASSISTLEXFLOW_LIB_DIR") {
        let p = PathBuf::from(explicit);
        let (_, is_shared) = find_prebuilt_lib(&p, &target_os).unwrap_or((p.clone(), true));
        let canon = p.canonicalize().unwrap_or(p);
        println!("cargo:rustc-link-search=native={}", canon.display());
        if is_shared {
            #[cfg(unix)]
            println!("cargo:rustc-link-arg=-Wl,-rpath,{}", canon.display());
            println!("cargo:rustc-link-lib={shared_name}");
        } else {
            println!("cargo:rustc-link-lib=static=assistlexflow");
            link_static_deps(&target_os, &canon);
        }
        return;
    }

    let repo_root = manifest_dir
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
            if let Some((found, is_shared)) = find_prebuilt_lib(dir, &target_os) {
                let canon = found.canonicalize().unwrap_or(found);
                println!("cargo:rustc-link-search=native={}", canon.display());
                if is_shared {
                    #[cfg(unix)]
                    println!("cargo:rustc-link-arg=-Wl,-rpath,{}", canon.display());
                    println!("cargo:rustc-link-lib={shared_name}");
                } else {
                    println!("cargo:rustc-link-lib=static=assistlexflow");
                    link_static_deps(&target_os, &canon);
                }
                return;
            }
        }
    }

    let (lib_dir, build_dir) = build_from_vendor_cmake(&manifest_dir, &target_os);
    let lib_dir = lib_dir.canonicalize().unwrap_or(lib_dir);
    let inc = manifest_dir.join("vendor/include");
    if inc.exists() {
        println!("cargo:include={}", inc.display());
    }
    println!("cargo:lib_dir={}", lib_dir.display());
    println!("cargo:rustc-link-search=native={}", lib_dir.display());
    println!("cargo:rustc-link-lib=static=assistlexflow");
    link_static_deps(&target_os, &build_dir);
}
