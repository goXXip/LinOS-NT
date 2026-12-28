//! LinOS NT'de seçili temanın renkleri: sekme şeridi ve başlangıç sayfası sistemin geri kalanına uyar.
//! Windows'ta (tema anahtarı yokken) None döner ve Chromium'un kendi renkleri kalır.

use std::ffi::c_void;

#[derive(Clone, Copy, PartialEq, Debug)]
pub struct Palette {
    pub window: [u8; 3],
    pub view: [u8; 3],
    pub text: [u8; 3],
    pub accent: [u8; 3],
    pub accent_text: [u8; 3],
}

#[link(name = "user32")]
extern "system" {
    fn GetSysColor(index: i32) -> u32;
}

#[link(name = "advapi32")]
extern "system" {
    fn RegGetValueW(key: *mut c_void, sub: *const u16, value: *const u16, flags: u32, kind: *mut u32, data: *mut c_void, size: *mut u32) -> i32;
}

pub fn palette() -> Option<Palette> {
    const HKEY_CURRENT_USER: isize = 0x8000_0001_u32 as i32 as isize;
    const RRF_RT_REG_SZ: u32 = 2;
    let wide = |s: &str| s.encode_utf16().chain([0]).collect::<Vec<u16>>();
    let (sub, value) = (wide("Software\\LiberNT\\Theme"), wide("ColorScheme"));
    let mut name = [0u16; 260];
    let mut size = std::mem::size_of_val(&name) as u32;
    let rc = unsafe {
        RegGetValueW(HKEY_CURRENT_USER as *mut c_void, sub.as_ptr(), value.as_ptr(), RRF_RT_REG_SZ, std::ptr::null_mut(), name.as_mut_ptr().cast(), &mut size)
    };
    if rc != 0 || name[0] == 0 {
        return None;
    }
    let color = |i| {
        let c = unsafe { GetSysColor(i) };
        [c as u8, (c >> 8) as u8, (c >> 16) as u8]
    };
    Some(Palette { window: color(15), view: color(5), text: color(8), accent: color(13), accent_text: color(14) })
}
