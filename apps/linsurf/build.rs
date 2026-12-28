//! Windows'ta libcef'e bağlanır. CEF_DIR: açılmış cef_binary_*_minimal klasörü.
fn main() {
    println!("cargo:rerun-if-env-changed=CEF_DIR");
    if std::env::var("CARGO_CFG_TARGET_OS").as_deref() == Ok("windows") {
        let dir = std::env::var("CEF_DIR").expect("CEF_DIR ayarlanmalı");
        println!("cargo:rustc-link-arg={dir}/Release/libcef.lib");
    }
}
