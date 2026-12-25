//! Stamps the build with its git position (`TONEX_BUILD`) and links the ToneX One icon on Windows.

use std::process::Command;

fn git(args: &[&str]) -> Option<String> {
    let out = Command::new("git").args(args).output().ok()?;
    out.status.success().then(|| String::from_utf8_lossy(&out.stdout).trim().to_string())
}

fn main() {
    // Only the Android app uses the cdylib entry point. MinGW otherwise tries
    // to export every Rust symbol in an unoptimized Windows desktop build.
    if std::env::var("TARGET").as_deref() == Ok("x86_64-pc-windows-gnu") {
        println!("cargo:rustc-cdylib-link-arg=-Wl,--exclude-all-symbols");
    }
    println!("cargo:rerun-if-changed=../.git/HEAD");
    println!("cargo:rerun-if-changed=../.git/index");
    let build = match (git(&["rev-list", "--count", "HEAD"]), git(&["rev-parse", "--short", "HEAD"])) {
        (Some(n), Some(hash)) => {
            let dirty = git(&["status", "--porcelain", "--untracked-files=no"]).is_some_and(|s| !s.is_empty());
            format!("build {n} · {hash}{}", if dirty { "+" } else { "" })
        }
        _ => "local".to_string(),
    };
    println!("cargo:rustc-env=TONEX_BUILD={build}");
    // The Raspberry Pi version this app brings along (OPENRIG_PI_IMAGE = its image file), if any.
    println!("cargo:rerun-if-env-changed=OPENRIG_PI_IMAGE");
    let image = std::env::var("OPENRIG_PI_IMAGE").ok().filter(|p| !p.is_empty());
    let code = match &image {
        Some(p) => {
            println!("cargo:rerun-if-changed={p}");
            format!("pub const PI_IMAGE: Option<&[u8]> = Some(include_bytes!({p:?}));")
        }
        None => "pub const PI_IMAGE: Option<&[u8]> = None;".to_string(),
    };
    let out = std::path::Path::new(&std::env::var("OUT_DIR").expect("OUT_DIR")).join("pi_image.rs");
    std::fs::write(out, code).expect("pi_image.rs");
    if std::env::var("CARGO_CFG_TARGET_OS").as_deref() == Ok("windows") {
        println!("cargo:rerun-if-changed=app.manifest");
        println!("cargo:rerun-if-changed=app.rc");
        println!("cargo:rerun-if-changed=../assets/logo/app.ico");
        embed_resource::compile("app.rc", embed_resource::NONE)
            .manifest_optional()
            .expect("linking ToneX One app icon");
    }
}
