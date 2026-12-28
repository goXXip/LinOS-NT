//! LinSurf'ün Windows / LinOS NT sürümü (Chromium Embedded Framework üzerinde).
//!
//! Chromium'un kum havuzu için program CEF'in başlatıcısıdır (bootstrap.exe → linsurf.exe);
//! başlatıcı bu kitaplığı yükler ve RunWinMain'i çağırır.

pub mod adblock;
pub mod external;
pub mod page;

#[cfg(windows)]
mod browser;
#[cfg(windows)]
mod display;
#[cfg(windows)]
mod theme;
