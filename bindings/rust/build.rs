use std::env;
use std::path::PathBuf;

fn main() {
    let manifest_dir = PathBuf::from(env::var("CARGO_MANIFEST_DIR").expect("CARGO_MANIFEST_DIR"));
    let build_dir = match env::var("GDPM_BUILD_DIR") {
        Ok(dir) if !dir.is_empty() => PathBuf::from(dir),
        _ => manifest_dir.join("../../build"),
    };
    let canonical = build_dir.canonicalize().unwrap_or(build_dir);
    println!("cargo:rustc-link-search=native={}", canonical.display());
    println!("cargo:rustc-link-lib=gdpm_core");
    println!("cargo:rerun-if-env-changed=GDPM_BUILD_DIR");
    for lib_name in ["libgdpm_core.dylib", "libgdpm_core.so", "gdpm_core.dll", "gdpm_core.lib"] {
        let lib_path = canonical.join(lib_name);
        if lib_path.exists() {
            println!("cargo:rerun-if-changed={}", lib_path.display());
        }
    }
    if env::var_os("CARGO_CFG_UNIX").is_some() {
        println!("cargo:rustc-link-arg=-Xlinker");
        println!("cargo:rustc-link-arg=-rpath");
        println!("cargo:rustc-link-arg=-Xlinker");
        println!("cargo:rustc-link-arg={}", canonical.display());
    }
}
