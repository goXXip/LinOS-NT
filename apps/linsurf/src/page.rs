//! Başlangıç sayfası (linsurf://ana/) — LinSurf 0.9 ile aynı görünüm; açık/koyu tema sisteme uyar.

pub const START_URL: &str = "linsurf://ana/";

/// `colors`: sistem temasının renkleri (CSS değişkenleri) ya da boş
pub fn start_page(incognito: bool, blocked: u64, rules: usize, colors: &str) -> String {
    let (suffix, sub, note) = if incognito {
        (
            " <span style=\"color:#7c4dff\">Gizli</span>",
            "Bu penceredeki geçmiş, çerezler ve site verileri pencere kapanınca silinir.",
            "İndirdiğiniz dosyalar ve eklediğiniz yer imleri kalır. Gizli pencere sizi internet sağlayıcınıza veya sitelere karşı gizlemez.",
        )
    } else {
        ("", "Hızlı, sade, gereksiz yük olmadan.", "Ctrl+L adres çubuğu · Ctrl+T yeni sekme · Ctrl+D yer imi · Ctrl+Shift+N gizli pencere")
    };
    let version = env!("CARGO_PKG_VERSION");
    format!(
        r##"<!doctype html><html lang="tr"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>LinSurf</title><style>
:root{{color-scheme:light dark;--w:#f3f4f6;--t:#1f2328;--s:#fff;--b:#d5d8dd;--m:#6b7078;--n:#80868b;--a:#3d5afe;--g:#0000001f}}
@media(prefers-color-scheme:dark){{:root{{--w:#15171b;--t:#e8eaed;--s:#202329;--b:#353a43;--m:#9298a3;--n:#707782;--a:#667cff;--g:#00000055}}}}
{colors}
*{{box-sizing:border-box}}body{{margin:0;background:var(--w);color:var(--t);font:16px system-ui,sans-serif;display:grid;place-items:center;min-height:100vh}}
main{{width:min(720px,90vw);text-align:center;margin-top:-8vh}}h1{{font-size:44px;margin:0 0 6px;letter-spacing:-1px}}.sub{{color:var(--m);margin-bottom:30px}}
form{{display:flex;background:var(--s);border:1px solid var(--b);border-radius:18px;overflow:hidden;box-shadow:0 14px 45px var(--g)}}
input{{flex:1;min-width:0;background:transparent;border:0;color:var(--t);padding:17px 20px;font-size:17px;outline:none}}input::placeholder{{color:var(--m)}}
form:focus-within{{border-color:var(--a)}}button{{border:0;background:var(--a);color:var(--c,#fff);padding:0 25px;font:650 16px system-ui,sans-serif;cursor:pointer}}
.note{{margin-top:22px;color:var(--n);font-size:13px;line-height:1.7}}
</style></head><body><main><h1>LinSurf{suffix}</h1><div class="sub">{sub}</div>
<form action="https://www.google.com/search" method="get"><input name="q" autofocus aria-label="Ara" placeholder="Web'de ara veya yukarıya adres yaz"><button>Ara</button></form>
<div class="note">{note}<br>Bu oturumda {blocked} reklam ve izleyici isteği engellendi · {rules} kural · LinSurf {version}</div></main></body></html>"##
    )
}

/// Chromium'un yeni sekme sayfası yerine LinSurf'ünki açılır
pub fn is_new_tab(url: &str) -> bool {
    ["chrome://newtab", "chrome://new-tab-page", "chrome-search://local-ntp"].iter().any(|p| url.starts_with(p))
}

/// Komut satırından gelen adres
pub fn argument_url(args: impl IntoIterator<Item = String>) -> Option<String> {
    args.into_iter().find(|a| !a.starts_with('-') && !a.is_empty()).map(|a| {
        if a.contains("://") {
            return a;
        }
        let path = std::path::Path::new(&a);
        if path.is_file() {
            let full = path.canonicalize().unwrap_or(path.to_path_buf()).display().to_string();
            let full = full.trim_start_matches(r"\\?\").replace('\\', "/").replace('%', "%25").replace('#', "%23").replace('?', "%3F");
            return format!("file:///{}", full.trim_start_matches('/'));
        }
        format!("https://{a}")
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn urls() {
        assert!(is_new_tab("chrome://newtab/"));
        assert!(!is_new_tab("chrome://settings/"));
        let a = |v: &[&str]| argument_url(v.iter().map(|s| s.to_string()));
        assert_eq!(a(&["--x", "example.com"]).as_deref(), Some("https://example.com"));
        assert_eq!(a(&["http://a/"]).as_deref(), Some("http://a/"));
        assert_eq!(a(&["--x"]), None);
        assert!(start_page(true, 3, 9, "").contains("Gizli"));
    }
}
