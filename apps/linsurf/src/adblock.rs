//! Reklam ve izleyici engelleme: LinSurf 0.9 ile aynı kurallar (EasyList + EasyPrivacy alan adları).

use std::collections::HashSet;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::RwLock;
use std::time::{Duration, SystemTime};

const UPDATE_INTERVAL: Duration = Duration::from_secs(24 * 60 * 60);
const LISTS: [(&str, &str); 2] = [
    ("easylist.txt", "https://easylist.to/easylist/easylist.txt"),
    ("easyprivacy.txt", "https://easylist.to/easylist/easyprivacy.txt"),
];

/// Liste indirilemese de geçerli olan kurallar
const BUILT_IN: &[&str] = &[
    "doubleclick.net", "googlesyndication.com", "googleadservices.com", "adservice.google.com", "adnxs.com",
    "adsrvr.org", "criteo.com", "criteo.net", "taboola.com", "outbrain.com", "scorecardresearch.com",
    "quantserve.com", "hotjar.com", "clarity.ms", "amazon-adsystem.com", "rubiconproject.com", "pubmatic.com",
    "openx.net", "casalemedia.com", "moatads.com",
];

/// Google girişi ve YouTube altyapısı genel listeyle engellenmesin
const ESSENTIAL: &[&str] = &[
    "accounts.google.com", "google.com", "youtube.com", "googlevideo.com", "ytimg.com", "gstatic.com",
    "googleusercontent.com", "ggpht.com", "googleapis.com",
];

const YOUTUBE_PATHS: &[&str] = &["/api/stats/ads", "/pagead/", "/ptracking", "/get_midroll_info", "/pcs/activeview"];

/// Kuralı belli bir siteye ya da davranışa bağlayan seçenekler: bu motor uygulayamaz, kural atlanır
const UNSUPPORTED: &[&str] = &[
    "popup", "popunder", "document", "doc", "badfilter", "csp", "removeparam", "redirect", "redirect-rule", "elemhide",
    "ehide", "generichide", "ghide", "specifichide", "shide", "genericblock", "first-party", "1p", "content",
    "inline-script", "inline-font",
];

#[derive(Default)]
struct Rules {
    blocked: HashSet<String>,
    exceptions: HashSet<String>,
}

pub struct AdBlocker {
    rules: RwLock<Rules>,
    count: AtomicU64,
    dir: PathBuf,
}

fn parents(host: &str) -> impl Iterator<Item = &str> {
    std::iter::successors(Some(host), |h| h.split_once('.').map(|(_, rest)| rest))
}

fn in_set(host: &str, set: &HashSet<String>) -> bool {
    parents(host).any(|h| set.contains(h))
}

fn in_list(host: &str, list: &[&str]) -> bool {
    parents(host).any(|h| list.contains(&h))
}

fn unsupported(options: &str) -> bool {
    options.split(',').map(|o| o.trim().to_ascii_lowercase()).filter(|o| !o.is_empty()).any(|o| {
        o.starts_with('~') || o.contains('=') || UNSUPPORTED.contains(&o.as_str())
    })
}

/// (alan adı, istisna mı) — yalnızca "||alan.adi^" biçimi
fn parse_rule(line: &str) -> Option<(String, bool)> {
    let line = line.trim();
    if line.is_empty() || line.starts_with(['!', '[']) {
        return None;
    }
    let (line, exception) = line.strip_prefix("@@").map_or((line, false), |l| (l, true));
    if ["##", "#@#", "#?#", "#$#", "#%#"].iter().any(|m| line.contains(m)) {
        return None;
    }
    let line = line.strip_prefix("||")?;
    let (pattern, options) = line.split_once('$').unwrap_or((line, ""));
    if unsupported(options) {
        return None;
    }
    let pattern = pattern.strip_suffix('|').unwrap_or(pattern);
    let pattern = pattern.strip_suffix('^').unwrap_or(pattern);
    let plain = !pattern.is_empty() && pattern.chars().all(|c| c.is_alphanumeric() || matches!(c, '.' | '-' | '_'));
    let domain = pattern.trim_matches('.').to_lowercase();
    (plain && domain.contains('.')).then_some((domain, exception))
}

/// (küçük harfli sunucu adı, küçük harfli yol)
pub fn split_url(url: &str) -> Option<(String, String)> {
    let (scheme, rest) = url.split_once("://")?;
    if !matches!(scheme.to_ascii_lowercase().as_str(), "http" | "https" | "ws" | "wss") {
        return None;
    }
    let end = rest.find(['/', '?', '#']).unwrap_or(rest.len());
    let (authority, tail) = rest.split_at(end);
    let host = authority.rsplit('@').next()?;
    let host = if host.starts_with('[') { host } else { host.split(':').next()? };
    let path = tail.split(['?', '#']).next().unwrap_or("");
    Some((host.trim_end_matches('.').to_lowercase(), path.to_lowercase()))
}

pub fn is_youtube(host: &str) -> bool {
    in_list(host, &["youtube.com", "youtube-nocookie.com"])
}

impl AdBlocker {
    pub fn new(dir: &Path) -> Self {
        let b = Self { rules: RwLock::default(), count: AtomicU64::new(0), dir: dir.to_path_buf() };
        b.load(BUILT_IN);
        b
    }

    fn load(&self, built_in: &[&str]) {
        let mut r = Rules::default();
        for (name, _) in LISTS {
            let Ok(text) = std::fs::read(self.dir.join(name)) else { continue };
            for (domain, exception) in String::from_utf8_lossy(&text).lines().filter_map(parse_rule) {
                if exception { r.exceptions.insert(domain) } else { r.blocked.insert(domain) };
            }
        }
        for d in built_in {
            r.blocked.insert(d.to_string());
            r.exceptions.remove(*d);
        }
        *self.rules.write().unwrap() = r;
    }

    pub fn should_block(&self, url: &str) -> bool {
        let Some((host, path)) = split_url(url) else { return false };
        if in_list(&host, &["youtube.com"]) && YOUTUBE_PATHS.iter().any(|p| path.contains(p)) {
            return true;
        }
        if !in_list(&host, &["adservice.google.com"]) && in_list(&host, ESSENTIAL) {
            return false;
        }
        let r = self.rules.read().unwrap();
        !in_set(&host, &r.exceptions) && in_set(&host, &r.blocked)
    }

    pub fn note_blocked(&self) {
        self.count.fetch_add(1, Ordering::Relaxed);
    }

    pub fn blocked_count(&self) -> u64 {
        self.count.load(Ordering::Relaxed)
    }

    pub fn rule_count(&self) -> usize {
        self.rules.read().unwrap().blocked.len()
    }

    /// Son indirmenin üzerinden bir gün geçtiyse listeleri yeniler (arka plan iş parçacığında çağrılır)
    pub fn update_if_old(&self) {
        let _ = std::fs::create_dir_all(&self.dir);
        let mut changed = false;
        for (name, url) in LISTS {
            let path = self.dir.join(name);
            let fresh = std::fs::metadata(&path)
                .and_then(|m| m.modified())
                .is_ok_and(|t| SystemTime::now().duration_since(t).is_ok_and(|d| d < UPDATE_INTERVAL));
            if fresh {
                continue;
            }
            if let Some(text) = download(url) {
                let tmp = path.with_extension("yeni");
                changed |= std::fs::write(&tmp, text).and_then(|_| std::fs::rename(&tmp, &path)).is_ok();
            }
        }
        if changed {
            self.load(BUILT_IN);
        }
    }
}

fn download(url: &str) -> Option<String> {
    let agent: ureq::Agent = ureq::Agent::config_builder()
        .timeout_global(Some(Duration::from_secs(60)))
        .user_agent(format!("LinSurf/{} FilterUpdater", env!("CARGO_PKG_VERSION")))
        .build()
        .into();
    let text = agent.get(url).call().ok()?.body_mut().with_config().limit(32 << 20).read_to_string().ok()?;
    // Giriş sayfası gibi HTML yanıtları liste sanma
    let head: String = text.chars().take(512).collect();
    (text.len() > 1024 && (head.contains("[Adblock") || head.contains("! Title:"))).then_some(text)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn rules() {
        assert_eq!(parse_rule("||Reklam.example.com^"), Some(("reklam.example.com".into(), false)));
        assert_eq!(parse_rule("@@||iyi.example.com^|"), Some(("iyi.example.com".into(), true)));
        assert_eq!(parse_rule("||ads.example^$third-party"), Some(("ads.example".into(), false)));
        for skipped in ["! yorum", "||facebook.com/tr/", "||a.com^$domain=b.com", "||a.com^$~third-party", "site.com##.ad", "||com^", "||a*.com^"] {
            assert_eq!(parse_rule(skipped), None, "{skipped}");
        }
    }

    #[test]
    fn blocking() {
        let dir = std::env::temp_dir().join(format!("linsurf-test-{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        std::fs::write(dir.join("easylist.txt"), "||izle.example^\n@@||cdn.izle.example^\n||google.com^\n@@||doubleclick.net^\n").unwrap();
        let b = AdBlocker::new(&dir);
        for url in ["https://izle.example/a.js", "https://x.izle.example:8443/", "http://ad.doubleclick.net/x", "https://adservice.google.com/a",
                    "https://www.youtube.com/pagead/x?y", "https://www.youtube.com/api/stats/ads?x=1", "wss://user@izle.example/"] {
            assert!(b.should_block(url), "{url}");
        }
        for url in ["https://cdn.izle.example/a", "https://www.google.com/search?q=doubleclick.net", "https://www.youtube.com/watch?v=/pagead/",
                    "https://example.com/izle.example", "data:text/html,x", "linsurf://ana/", "https://notizle.example/"] {
            assert!(!b.should_block(url), "{url}");
        }
        std::fs::remove_dir_all(&dir).unwrap();
    }
}
