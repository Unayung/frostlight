// Shared by the Linux viewer and launcher. Core exports retain the Mac
// console header but omit the native sign-in helper's crate.
pub fn configure(root: &str) {
    println!("cargo:rustc-check-cfg=cfg(apple_session)");
    let dir = std::path::Path::new(root).join("apple-session");
    let manifest = dir.join("Cargo.toml");
    if manifest.is_file() {
        // Track removal without watching the helper's target directory.
        println!("cargo:rerun-if-changed={}", manifest.display());
        println!("cargo:rustc-cfg=apple_session");
    } else {
        // Watch the directory for in-place restoration. Also keep the
        // missing path absolute: with a shared target dir a relative path
        // can resolve to an *older* existing manifest in another checkout.
        // Cargo will recheck core builds even with unchanged sources.
        println!(
            "cargo:rerun-if-changed={}",
            std::path::absolute(&manifest).unwrap().display()
        );
        println!("cargo:rerun-if-changed={}", dir.display());
    }
}
