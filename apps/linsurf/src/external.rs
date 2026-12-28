//! Tarayıcının açamadığı bağlantılar (mailto:, claude: …): sorar, izin verilirse sistemdeki programa verir.

use std::sync::atomic::{AtomicBool, Ordering};

/// Bir web sayfasından hiçbir zaman programa verilmeyecek şemalar
const NEVER: &[&str] = &[
    "about", "afp", "blob", "data", "devtools", "disk", "disks", "file", "filesystem", "hcp", "http",
    "https", "ie.http", "javascript", "linsurf", "mk", "ms-help", "ms-msdt", "nntp", "res", "search", "search-ms", "shell", "vbscript",
    "view-source", "vnd.ms.radio",
];

/// Programa verilebilecek adresin şeması (küçük harf); verilemeyecekse None
pub fn scheme(url: &str) -> Option<String> {
    let (s, _) = url.split_once(':')?;
    let s = s.to_ascii_lowercase();
    let good = s.starts_with(|c: char| c.is_ascii_lowercase())
        && s.len() <= 64
        && s.chars().all(|c| c.is_ascii_alphanumeric() || matches!(c, '+' | '-' | '.'))
        && !s.starts_with("chrome")
        && !NEVER.contains(&s.as_str());
    good.then_some(s)
}

/// Komut satırında yeni bir seçenek başlatabilecek karakterleri yüzdeyle yazar
pub fn safe_url(url: &str) -> String {
    url.chars()
        .map(|c| match c {
            '"' => "%22".into(),
            c if c <= ' ' || c == '\u{7f}' => format!("%{:02X}", c as u32),
            c => c.to_string(),
        })
        .collect()
}

static ASKING: AtomicBool = AtomicBool::new(false);

/// Sayfa beklemesin diye ayrı iş parçacığında sorar; aynı anda tek soru
#[cfg(windows)]
pub fn offer(url: String, site: String) {
    let Some(scheme) = scheme(&url) else { return };
    if url.len() > 8192 || ASKING.swap(true, Ordering::AcqRel) {
        return;
    }
    std::thread::spawn(move || {
        if let Some(program) = win::handler(&scheme) {
            if win::ask(&scheme, &program, &site) {
                win::open(&safe_url(&url));
            }
        }
        ASKING.store(false, Ordering::Release);
    });
}

#[cfg(windows)]
mod win {
    use std::ffi::c_void;
    use std::ptr::{null, null_mut};

    #[link(name = "user32")]
    extern "system" {
        fn GetForegroundWindow() -> *mut c_void;
        fn MessageBoxW(hwnd: *mut c_void, text: *const u16, caption: *const u16, kind: u32) -> i32;
    }
    #[link(name = "shell32")]
    extern "system" {
        fn ShellExecuteW(hwnd: *mut c_void, verb: *const u16, file: *const u16, args: *const u16, dir: *const u16, show: i32) -> isize;
    }
    #[link(name = "advapi32")]
    extern "system" {
        fn RegGetValueW(key: isize, sub: *const u16, value: *const u16, flags: u32, kind: *mut u32, data: *mut c_void, size: *mut u32) -> i32;
    }
    #[link(name = "shlwapi")]
    extern "system" {
        fn AssocQueryStringW(flags: u32, what: u32, assoc: *const u16, extra: *const u16, out: *mut u16, size: *mut u32) -> i32;
    }
    #[link(name = "ole32")]
    extern "system" {
        fn CoInitializeEx(reserved: *mut c_void, model: u32) -> i32;
        fn CoUninitialize();
    }
    #[link(name = "kernel32")]
    extern "system" {
        fn GetUserDefaultUILanguage() -> u16;
    }

    const HKEY_CLASSES_ROOT: isize = 0x8000_0000u32 as i32 as isize;
    const RRF_RT_ANY: u32 = 0xFFFF;
    const ASSOCSTR_EXECUTABLE: u32 = 2;
    const ASSOCSTR_FRIENDLYAPPNAME: u32 = 4;
    const MB_YESNO_QUESTION_NO: u32 = 0x4 | 0x20 | 0x100 | 0x1_0000;

    fn wide(s: &str) -> Vec<u16> {
        s.encode_utf16().chain([0]).collect()
    }

    fn assoc(scheme: &str, what: u32) -> Option<String> {
        let mut buf = [0u16; 520];
        let mut n = buf.len() as u32;
        let hr = unsafe { AssocQueryStringW(0, what, wide(scheme).as_ptr(), null(), buf.as_mut_ptr(), &mut n) };
        let end = buf.iter().position(|c| *c == 0)?;
        (hr == 0 && end > 0).then(|| String::from_utf16_lossy(&buf[..end]))
    }

    /// Şemayı üstlenen programın adı; kayıtlı değilse None
    pub fn handler(scheme: &str) -> Option<String> {
        let known = unsafe {
            RegGetValueW(HKEY_CLASSES_ROOT, wide(scheme).as_ptr(), wide("URL Protocol").as_ptr(), RRF_RT_ANY, null_mut(), null_mut(), null_mut())
        };
        if known != 0 {
            return None;
        }
        let file = assoc(scheme, ASSOCSTR_EXECUTABLE).and_then(|p| p.rsplit('\\').next().map(str::to_string));
        Some(assoc(scheme, ASSOCSTR_FRIENDLYAPPNAME).or(file).unwrap_or_else(|| scheme.to_string()))
    }

    pub fn ask(scheme: &str, program: &str, site: &str) -> bool {
        let turkish = unsafe { GetUserDefaultUILanguage() } & 0x3FF == 0x1F;
        let text = match (turkish, site.is_empty()) {
            (true, false) => format!("{site} sitesi \"{scheme}\" bağlantısını şu programla açmak istiyor:\n\n{program}\n\nAçılsın mı?"),
            (true, true) => format!("\"{scheme}\" bağlantısı şu programla açılacak:\n\n{program}\n\nAçılsın mı?"),
            (false, false) => format!("{site} wants to open a \"{scheme}\" link with this program:\n\n{program}\n\nOpen it?"),
            (false, true) => format!("A \"{scheme}\" link will be opened with this program:\n\n{program}\n\nOpen it?"),
        };
        unsafe { MessageBoxW(GetForegroundWindow(), wide(&text).as_ptr(), wide("LinSurf").as_ptr(), MB_YESNO_QUESTION_NO) == 6 }
    }

    pub fn open(url: &str) {
        unsafe {
            let com = CoInitializeEx(null_mut(), 2);
            ShellExecuteW(null_mut(), wide("open").as_ptr(), wide(url).as_ptr(), null(), null(), 1);
            if com >= 0 {
                CoUninitialize();
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn yalniz_dis_semalar() {
        assert_eq!(scheme("claude://login/ok?x=1").as_deref(), Some("claude"));
        assert_eq!(scheme("MAILTO:a@b.c").as_deref(), Some("mailto"));
        for u in ["file:///c:/x", "JavaScript:alert(1)", "https://a", "search-ms:x", "ms-msdt:/id", "chrome://version", "chrome-untrusted://print/", "yok", "1a:x", "a b:x", ":x"] {
            assert_eq!(scheme(u), None, "{u}");
        }
    }

    #[test]
    fn tirnak_ve_bosluk_kacar() {
        assert_eq!(safe_url("claude://a\" --x\ny"), "claude://a%22%20--x%0Ay");
    }
}
