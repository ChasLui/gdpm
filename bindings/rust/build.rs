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
    #[cfg(unix)]
    println!("cargo:rustc-link-arg=-Wl,-rpath,{}", canonical.display());
}
