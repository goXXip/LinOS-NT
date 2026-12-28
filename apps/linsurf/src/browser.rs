//! Chromium tarafı: pencere, istek süzme, YouTube betiği ve başlangıç sayfası.

use crate::adblock::{is_youtube, split_url, AdBlocker};
use crate::page;
use cef::*;
use std::path::PathBuf;
use std::sync::atomic::{AtomicI32, Ordering};
use std::sync::{Arc, Mutex, OnceLock};
use std::time::{Duration, Instant};

const YOUTUBE_GUARD: &str = include_str!("youtube.js");
const CLICK_PREFIX: &str = "__linsurf_trusted_click__ ";
const SCHEME: &str = "linsurf";

static BROWSERS: AtomicI32 = AtomicI32::new(0);
static BLOCKER: OnceLock<Arc<AdBlocker>> = OnceLock::new();

fn data_dir() -> PathBuf {
    std::env::var_os("LOCALAPPDATA").map(PathBuf::from).unwrap_or_else(std::env::temp_dir).join("LinSurf")
}

fn text(s: CefStringUserfree) -> String {
    CefString::from(&s).to_string()
}

fn blocker() -> &'static Arc<AdBlocker> {
    BLOCKER.get_or_init(|| Arc::new(AdBlocker::new(&data_dir().join("filters"))))
}

/// Sekme şeridini sistem temasının vurgu rengine uydurur. Kullanıcı tarayıcıda kendisi renk seçtiyse dokunmaz.
fn follow_system_theme() {
    let Some(context) = request_context_get_global_context() else { return };
    let marker = data_dir().join("sistem-rengi");
    let ours = std::fs::read_to_string(&marker).ok().and_then(|s| s.trim().parse::<u32>().ok());
    let current = context.chrome_color_scheme_color();
    if context.chrome_color_scheme_variant() != ColorVariant::SYSTEM && ours != Some(current) {
        return;
    }
    match crate::theme::palette() {
        Some(p) => {
            let color = u32::from_be_bytes([0xff, p.accent[0], p.accent[1], p.accent[2]]);
            if ours != Some(color) || current != color {
                context.set_chrome_color_scheme(ColorVariant::TONAL_SPOT, color);
                let _ = std::fs::write(&marker, context.chrome_color_scheme_color().to_string());
            }
        }
        None if ours.is_some() => {
            context.set_chrome_color_scheme(ColorVariant::SYSTEM, 0);
            let _ = std::fs::remove_file(&marker);
        }
        None => {}
    }
}

/// Başlangıç sayfasının renkleri
fn page_colors() -> String {
    let Some(p) = crate::theme::palette() else { return String::new() };
    let mix = |t: f32| -> [u8; 3] { std::array::from_fn(|i| (p.window[i] as f32 + (p.text[i] as f32 - p.window[i] as f32) * t) as u8) };
    let hex = |c: [u8; 3]| format!("#{:02x}{:02x}{:02x}", c[0], c[1], c[2]);
    format!(
        ":root:root{{--w:{};--t:{};--s:{};--b:{};--m:{};--n:{};--a:{};--c:{}}}",
        hex(p.window), hex(p.text), hex(p.view), hex(mix(0.2)), hex(mix(0.65)), hex(mix(0.5)), hex(p.accent), hex(p.accent_text)
    )
}

/// `startup`: program yeni açılıyor ve adres verilmedi
fn open_window(url: &str, startup: bool) {
    follow_system_theme();
    let info = WindowInfo { runtime_style: RuntimeStyle::CHROME, ..Default::default() }.set_as_popup(Default::default(), "LinSurf");
    let mut client = LinSurfClient::new(startup, Arc::new(Mutex::new(None)));
    browser_host_create_browser(Some(&info), Some(&mut client), Some(&CefString::from(url)), Some(&BrowserSettings::default()), None, None);
}

wrap_resource_request_handler! {
    struct Filter;

    impl ResourceRequestHandler {
        fn on_before_resource_load(
            &self,
            _browser: Option<&mut Browser>,
            _frame: Option<&mut Frame>,
            request: Option<&mut Request>,
            _callback: Option<&mut Callback>,
        ) -> ReturnValue {
            if let Some(r) = request {
                if blocker().should_block(&text(r.url())) {
                    blocker().note_blocked();
                    return ReturnValue::CANCEL;
                }
            }
            ReturnValue::CONTINUE
        }
    }
}

wrap_request_handler! {
    struct Requests;

    impl RequestHandler {
        fn on_before_browse(
            &self,
            browser: Option<&mut Browser>,
            frame: Option<&mut Frame>,
            request: Option<&mut Request>,
            _user_gesture: ::std::os::raw::c_int,
            _is_redirect: ::std::os::raw::c_int,
        ) -> ::std::os::raw::c_int {
            let (Some(frame), Some(request)) = (frame, request) else { return 0 };
            let url = text(request.url());
            if crate::external::scheme(&url).is_some() {
                // Başka programın bağlantısı: açık sayfa yerinde kalır, izin verilirse program açılır
                let page = browser.and_then(|b| b.main_frame()).map(|f| text(f.url())).unwrap_or_default();
                crate::external::offer(url, split_url(&page).map(|(h, _)| h.to_string()).unwrap_or_default());
                return 1;
            }
            if frame.is_main() != 0 && page::is_new_tab(&text(request.url())) {
                // Gizli pencerenin ayrı bağlamı linsurf:// adresini kendiliğinden tanımaz
                if let Some(context) = browser.and_then(|b| b.host()).and_then(|h| h.request_context()) {
                    context.register_scheme_handler_factory(Some(&CefString::from(SCHEME)), None, Some(&mut StartPageFactory::new()));
                }
                frame.load_url(Some(&CefString::from(page::START_URL)));
                return 1;
            }
            0
        }

        fn resource_request_handler(
            &self,
            _browser: Option<&mut Browser>,
            _frame: Option<&mut Frame>,
            _request: Option<&mut Request>,
            is_navigation: ::std::os::raw::c_int,
            _is_download: ::std::os::raw::c_int,
            _request_initiator: Option<&CefString>,
            _disable_default_handling: Option<&mut ::std::os::raw::c_int>,
        ) -> Option<ResourceRequestHandler> {
            // Kullanıcının kendi açtığı sayfa engellenmez
            (is_navigation == 0).then(Filter::new)
        }
    }
}

wrap_request_context_handler! {
    struct ContextRequests;

    impl RequestContextHandler {
        fn resource_request_handler(
            &self,
            _browser: Option<&mut Browser>,
            _frame: Option<&mut Frame>,
            _request: Option<&mut Request>,
            is_navigation: ::std::os::raw::c_int,
            _is_download: ::std::os::raw::c_int,
            _request_initiator: Option<&CefString>,
            _disable_default_handling: Option<&mut ::std::os::raw::c_int>,
        ) -> Option<ResourceRequestHandler> {
            // Kullanıcının kendi açtığı sayfa engellenmez
            (is_navigation == 0).then(Filter::new)
        }
    }
}

wrap_display_handler! {
    struct Display {
        last_click: Arc<Mutex<Option<Instant>>>,
    }

    impl DisplayHandler {
        /// YouTube betiği sahte tıklamalar yok sayıldığı için "Atla" düğmesinin yerini bildirir
        fn on_console_message(
            &self,
            browser: Option<&mut Browser>,
            _level: LogSeverity,
            message: Option<&CefString>,
            _source: Option<&CefString>,
            _line: ::std::os::raw::c_int,
        ) -> ::std::os::raw::c_int {
            let (Some(browser), Some(message)) = (browser, message) else { return 0 };
            let message = message.to_string();
            let Some(rest) = message.strip_prefix(CLICK_PREFIX) else { return 0 };
            let on_youtube = browser.main_frame().and_then(|f| split_url(&text(f.url()))).is_some_and(|(h, _)| is_youtube(&h));
            let mut it = rest.split(' ').filter_map(|v| v.parse::<f64>().ok());
            let (Some(x), Some(y)) = (it.next(), it.next()) else { return 1 };
            let mut last = self.last_click.lock().unwrap();
            if !on_youtube || x < 0.0 || y < 0.0 || last.is_some_and(|t| t.elapsed() < Duration::from_millis(300)) {
                return 1;
            }
            *last = Some(Instant::now());
            if let Some(host) = browser.host() {
                let at = MouseEvent { x: x as i32, y: y as i32, modifiers: 0 };
                host.send_mouse_move_event(Some(&at), 0);
                host.send_mouse_click_event(Some(&at), MouseButtonType::LEFT, 0, 1);
                host.send_mouse_click_event(Some(&at), MouseButtonType::LEFT, 1, 1);
            }
            1
        }
    }
}

wrap_life_span_handler! {
    struct LifeSpan {
        startup: bool,
    }

    impl LifeSpanHandler {
        fn on_after_created(&self, browser: Option<&mut Browser>) {
            BROWSERS.fetch_add(1, Ordering::SeqCst);
            let Some(browser) = browser else { return };
            let mut start = STARTUP.lock().unwrap();
            let now = Instant::now();
            if self.startup && start.is_none() {
                *start = Some((now, Vec::new()));
            }
            let Some((since, tabs)) = start.as_mut() else { return };
            if now.duration_since(*since) > RESTORE_TIME {
                return;
            }
            tabs.push(browser.identifier());
            if tabs.len() == 2 {
                post_delayed_task(ThreadId::UI, Some(&mut DropStartTab::new(12)), 400);
            }
        }

        fn on_before_close(&self, _browser: Option<&mut Browser>) {
            if BROWSERS.fetch_sub(1, Ordering::SeqCst) == 1 {
                quit_message_loop();
            }
        }
    }
}

/// Chromium önceki oturumun sekmelerini geri yüklediyse yanlarında boş bir başlangıç sekmesi kalmaz
const RESTORE_TIME: Duration = Duration::from_secs(5);

/// Program adres verilmeden açıldıysa: ilk sekmenin anı ve o sırada açılan sekmeler
static STARTUP: Mutex<Option<(Instant, Vec<i32>)>> = Mutex::new(None);

wrap_task! {
    struct DropStartTab {
        tries: i32,
    }

    impl Task {
        fn execute(&self) {
            let tabs = STARTUP.lock().unwrap().as_ref().map(|(_, t)| t.clone()).unwrap_or_default();
            // Geri yüklenen sekmeler de aynı istemciyi taşıyabilir: boş sekme numarasından değil adresinden tanınır
            let open: Vec<Browser> = tabs.into_iter().filter_map(browser_host_get_browser_by_identifier).collect();
            let empty = open.iter().find(|b| b.main_frame().is_some_and(|f| text(f.url()).starts_with(page::START_URL)));
            match empty.and_then(|b| b.host()) {
                Some(h) if open.len() > 1 => h.close_browser(1),
                None if self.tries > 0 => {
                    post_delayed_task(ThreadId::UI, Some(&mut DropStartTab::new(self.tries - 1)), 400);
                }
                _ => {}
            }
        }
    }
}

wrap_client! {
    struct LinSurfClient {
        startup: bool,
        last_click: Arc<Mutex<Option<Instant>>>,
    }

    impl Client {
        fn request_handler(&self) -> Option<RequestHandler> {
            Some(Requests::new())
        }

        fn display_handler(&self) -> Option<DisplayHandler> {
            Some(Display::new(self.last_click.clone()))
        }

        fn life_span_handler(&self) -> Option<LifeSpanHandler> {
            Some(LifeSpan::new(self.startup))
        }
    }
}

wrap_resource_handler! {
    struct StartPage {
        body: Arc<Vec<u8>>,
        offset: Arc<Mutex<usize>>,
    }

    impl ResourceHandler {
        fn open(
            &self,
            _request: Option<&mut Request>,
            handle_request: Option<&mut ::std::os::raw::c_int>,
            _callback: Option<&mut Callback>,
        ) -> ::std::os::raw::c_int {
            if let Some(h) = handle_request {
                *h = 1;
            }
            1
        }

        fn response_headers(
            &self,
            response: Option<&mut Response>,
            response_length: Option<&mut i64>,
            _redirect_url: Option<&mut CefString>,
        ) {
            if let Some(r) = response {
                r.set_status(200);
                r.set_mime_type(Some(&CefString::from("text/html")));
                r.set_charset(Some(&CefString::from("utf-8")));
            }
            if let Some(l) = response_length {
                *l = self.body.len() as i64;
            }
        }

        #[allow(clippy::not_unsafe_ptr_arg_deref)]
        fn read(
            &self,
            data_out: *mut u8,
            bytes_to_read: ::std::os::raw::c_int,
            bytes_read: Option<&mut ::std::os::raw::c_int>,
            _callback: Option<&mut ResourceReadCallback>,
        ) -> ::std::os::raw::c_int {
            let mut offset = self.offset.lock().unwrap();
            let n = (self.body.len() - *offset).min(bytes_to_read.max(0) as usize);
            // data_out en az bytes_to_read bayt tutar
            unsafe { std::ptr::copy_nonoverlapping(self.body.as_ptr().add(*offset), data_out, n) };
            *offset += n;
            if let Some(r) = bytes_read {
                *r = n as i32;
            }
            (n > 0) as i32
        }
    }
}

wrap_scheme_handler_factory! {
    struct StartPageFactory;

    impl SchemeHandlerFactory {
        fn create(
            &self,
            browser: Option<&mut Browser>,
            _frame: Option<&mut Frame>,
            _scheme_name: Option<&CefString>,
            _request: Option<&mut Request>,
        ) -> Option<ResourceHandler> {
            // Gizli pencerenin bağlamı diske yazmaz, önbellek yolu boştur
            let incognito = browser
                .and_then(|b| b.host())
                .and_then(|h| h.request_context())
                .is_some_and(|c| text(c.cache_path()).is_empty());
            let html = page::start_page(incognito, blocker().blocked_count(), blocker().rule_count(), &page_colors());
            Some(StartPage::new(Arc::new(html.into_bytes()), Arc::new(Mutex::new(0))))
        }
    }
}

wrap_browser_process_handler! {
    struct BrowserProcess;

    impl BrowserProcessHandler {
        fn on_context_initialized(&self) {
            std::thread::spawn(|| blocker().update_if_old());
            register_scheme_handler_factory(Some(&CefString::from(SCHEME)), None, Some(&mut StartPageFactory::new()));
            let url = page::argument_url(std::env::args().skip(1));
            open_window(url.as_deref().unwrap_or(page::START_URL), url.is_none());
        }

        /// Program zaten açıkken yeniden çalıştırıldı
        fn on_already_running_app_relaunch(
            &self,
            command_line: Option<&mut CommandLine>,
            _current_directory: Option<&CefString>,
        ) -> ::std::os::raw::c_int {
            let mut list = CefStringList::new();
            if let Some(c) = command_line {
                c.arguments(Some(&mut list));
            }
            let url = page::argument_url(list);
            open_window(url.as_deref().unwrap_or(page::START_URL), false);
            1
        }

        /// Chromium'un kendi açtığı sekme ve pencereler de aynı kurallardan geçer
        fn default_client(&self) -> Option<Client> {
            Some(LinSurfClient::new(false, Arc::new(Mutex::new(None))))
        }

        fn default_request_context_handler(&self) -> Option<RequestContextHandler> {
            Some(ContextRequests::new())
        }
    }
}

wrap_render_process_handler! {
    struct RenderProcess;

    impl RenderProcessHandler {
        /// Sayfanın kendi betiklerinden önce çalışır
        fn on_context_created(
            &self,
            _browser: Option<&mut Browser>,
            frame: Option<&mut Frame>,
            _context: Option<&mut V8Context>,
        ) {
            let Some(frame) = frame else { return };
            let url = text(frame.url());
            if split_url(&url).is_some_and(|(h, _)| is_youtube(&h)) {
                frame.execute_java_script(Some(&CefString::from(YOUTUBE_GUARD)), Some(&CefString::from("linsurf://youtube.js")), 0);
            }
        }
    }
}

wrap_app! {
    struct LinSurfApp;

    impl App {
        fn on_before_command_line_processing(&self, process_type: Option<&CefString>, command_line: Option<&mut CommandLine>) {
            let main_process = process_type.is_none_or(|t| t.to_string().is_empty());
            if let (true, Some(c)) = (main_process, command_line) {
                for s in ["no-first-run", "no-default-browser-check", "hide-crash-restore-bubble"] {
                    c.append_switch(Some(&CefString::from(s)));
                }
                if crate::display::basic_only() {
                    c.append_switch(Some(&CefString::from("disable-gpu")));
                }
            }
        }

        fn on_register_custom_schemes(&self, registrar: Option<&mut SchemeRegistrar>) {
            use cef::sys::cef_scheme_options_t::*;
            if let Some(r) = registrar {
                let options = CEF_SCHEME_OPTION_STANDARD as i32 | CEF_SCHEME_OPTION_SECURE as i32;
                r.add_custom_scheme(Some(&CefString::from(SCHEME)), options);
            }
        }

        fn browser_process_handler(&self) -> Option<BrowserProcessHandler> {
            Some(BrowserProcess::new())
        }

        fn render_process_handler(&self) -> Option<RenderProcessHandler> {
            Some(RenderProcess::new())
        }
    }
}

/// CEF başlatıcısının çağırdığı giriş noktası (her Chromium süreci için)
#[no_mangle]
pub extern "C" fn RunWinMain(
    instance: *mut std::ffi::c_void,
    _command_line: *mut u16,
    _show: i32,
    sandbox_info: *mut std::ffi::c_void,
    _version: *mut std::ffi::c_void,
) -> i32 {
    // Kitaplığın sürümünü bildirir; diğer çağrılardan önce yapılmalı
    let _ = api_hash(cef::sys::CEF_API_VERSION_LAST, 0);
    let args = MainArgs { instance: cef::sys::HINSTANCE(instance.cast()) };
    let mut app = LinSurfApp::new();
    let code = execute_process(Some(&args), Some(&mut app), sandbox_info.cast());
    if code >= 0 {
        return code;
    }
    let root = data_dir().join("Veri");
    let settings = Settings {
        no_sandbox: sandbox_info.is_null() as i32,
        root_cache_path: CefString::from(root.to_string_lossy().as_ref()),
        cache_path: CefString::from(root.join("Default").to_string_lossy().as_ref()),
        persist_session_cookies: 1,
        chrome_app_icon_id: 1,
        locale: CefString::from("tr"),
        accept_language_list: CefString::from("tr-TR,tr,en-US,en"),
        log_file: CefString::from(data_dir().join("linsurf.log").to_string_lossy().as_ref()),
        log_severity: LogSeverity::ERROR,
        ..Default::default()
    };
    if initialize(Some(&args), Some(&settings), Some(&mut app), sandbox_info.cast()) == 0 {
        // Zaten çalışan LinSurf isteği aldıysa bu beklenen durumdur
        return get_exit_code();
    }
    run_message_loop();
    shutdown();
    0
}
