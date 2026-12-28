//! Ekran kartının sürücüsü yokken (temel ekran sürücüsü) Chromium'a donanım hızlandırma denetilmez:
//! hızlandırma yolu böyle bilgisayarlarda pencereyi boş bırakabiliyor, yazılımla çizim her yerde çalışır.

use std::ffi::c_void;

#[repr(C)]
struct DisplayDevice {
    size: u32,
    name: [u16; 32],
    text: [u16; 128],
    state: u32,
    id: [u16; 128],
    key: [u16; 128],
}

#[link(name = "user32")]
extern "system" {
    fn EnumDisplayDevicesW(device: *const c_void, index: u32, out: *mut DisplayDevice, flags: u32) -> i32;
}

/// Hiçbir gerçek ekran kartı sürücüsü çalışmıyorsa true
pub fn basic_only() -> bool {
    const ATTACHED: u32 = 1;
    let mut found = false;
    for index in 0..16 {
        let mut d = DisplayDevice { size: std::mem::size_of::<DisplayDevice>() as u32, name: [0; 32], text: [0; 128], state: 0, id: [0; 128], key: [0; 128] };
        if unsafe { EnumDisplayDevicesW(std::ptr::null(), index, &mut d, 0) } == 0 {
            break;
        }
        if d.state & ATTACHED == 0 {
            continue;
        }
        let end = d.text.iter().position(|&c| c == 0).unwrap_or(d.text.len());
        if !is_basic(&String::from_utf16_lossy(&d.text[..end])) {
            return false;
        }
        found = true;
    }
    found
}

/// "LinOS Basic Display Adapter", "Microsoft Basic Display Adapter", "Microsoft Basic Render Driver"
pub fn is_basic(name: &str) -> bool {
    let n = name.to_ascii_lowercase();
    n.contains("basic display") || n.contains("basic render")
}

#[cfg(test)]
mod tests {
    use super::is_basic;

    #[test]
    fn names() {
        assert!(is_basic("LinOS Basic Display Adapter"));
        assert!(is_basic("Microsoft Basic Render Driver"));
        assert!(!is_basic("Intel(R) UHD Graphics"));
        assert!(!is_basic("NVIDIA GeForce RTX 5060 Laptop GPU"));
    }
}
