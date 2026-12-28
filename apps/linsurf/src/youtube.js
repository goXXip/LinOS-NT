(() => {
  'use strict';
  // Betik profil genelinde her sayfaya enjekte edilir; yalnızca YouTube'da çalış.
  if (!/(^|\.)youtube(-nocookie)?\.com$/i.test(location.hostname)) return;
  if (window.__linSurfYouTubeAdGuard) return;
  window.__linSurfYouTubeAdGuard = true;

  const PRUNE_AD_DATA = true;
  // Sayfa betikleri console'u değiştirebilir; orijinali şimdiden sakla.
  const sendToLinSurf = console.debug.bind(console);

  // -------------------------------------------------------------------
  // 1. katman: reklam verisini oynatıcıya ulaşmadan sil.
  // Reklam planı (adPlacements / playerAds / adSlots) yoksa oynatıcı
  // reklam başlatmaz. YouTube reklamı videoya sunucuda gömerse bu katman
  // işe yaramaz; o zaman 2. ve 3. katman devreye girer.
  // -------------------------------------------------------------------
  if (PRUNE_AD_DATA) {
    const AD_KEYS = ['adPlacements', 'adSlots', 'playerAds'];
    const pruneOne = (o) => {
      if (!o || typeof o !== 'object') return;
      for (const k of AD_KEYS) if (k in o) delete o[k];
      const pr = o.playerResponse;
      if (pr && typeof pr === 'object')
        for (const k of AD_KEYS) if (k in pr) delete pr[k];
    };
    const prune = (o) => {
      try {
        if (Array.isArray(o)) o.forEach(pruneOne); else pruneOne(o);
      } catch (_) {}
      return o;
    };

    // Proxy sayesinde fonksiyonlar dışarıdan yine "native code" görünür.
    JSON.parse = new Proxy(JSON.parse, {
      apply(target, thisArg, args) { return prune(Reflect.apply(target, thisArg, args)); }
    });
    Response.prototype.json = new Proxy(Response.prototype.json, {
      apply(target, thisArg, args) { return Reflect.apply(target, thisArg, args).then(prune); }
    });

    let initialPlayerResponse;
    try {
      Object.defineProperty(window, 'ytInitialPlayerResponse', {
        configurable: true,
        get: () => initialPlayerResponse,
        set: (v) => { initialPlayerResponse = prune(v); }
      });
    } catch (_) {}
  }

  // -------------------------------------------------------------------
  // 2. katman: reklam gelirse görüntüyü gizle.
  // Yalnızca oynatıcı "ad-showing" durumundayken uygulanır; normal video
  // katmanına dokunulmaz. pointer-events:none sayesinde perde "Atla"
  // tıklamasını engellemez.
  // -------------------------------------------------------------------
  const installAdCurtain = () => {
    if (!document.documentElement) return setTimeout(installAdCurtain, 20);
    const style = document.createElement('style');
    style.id = 'linsurf-ad-curtain';
    style.textContent =
      '#movie_player.ad-showing video{opacity:0!important}' +
      '#movie_player.ad-showing::after{content:"Reklam geçiliyor…";position:absolute;inset:0;' +
      'display:flex;align-items:center;justify-content:center;background:#000;color:#9aa0a6;' +
      'font:15px system-ui,sans-serif;z-index:60;pointer-events:none}';
    document.documentElement.appendChild(style);
  };
  installAdCurtain();

  // 0.4.3'te çalışan reklam gizleme seçicileri aynen korunuyor.
  const hideSelector = [
    'ytd-ad-slot-renderer','ytd-display-ad-renderer','ytd-promoted-sparkles-web-renderer',
    'ytd-promoted-video-renderer','ytd-in-feed-ad-layout-renderer','ytd-banner-promo-renderer',
    'ytd-action-companion-ad-renderer','ytd-companion-slot-renderer',
    '.ytp-ad-overlay-container','.ytp-ad-message-container','.ytp-ad-player-overlay',
    '.ytp-ad-image-overlay','#masthead-ad','#player-ads'
  ].join(',');

  const skipSelector = [
    '.ytp-skip-ad-button',
    '.ytp-skip-ad-button-modern',
    '.ytp-ad-skip-button',
    '.ytp-ad-skip-button-modern',
    '.videoAdUiSkipButton',
    '.ytp-ad-skip-button-container button',
    '.ytp-ad-skip-button-container',
    '[class*="ytp-ad-skip"]'
  ].join(',');

  const isHidden = (el) =>
    el.style.getPropertyValue('display') === 'none' &&
    el.style.getPropertyPriority('display') === 'important';

  const removeVisualAds = () => {
    document.querySelectorAll(hideSelector).forEach(el => {
      if (isHidden(el)) return;
      el.style.setProperty('display','none','important');
      el.style.setProperty('visibility','hidden','important');
    });
  };

  // -------------------------------------------------------------------
  // 3. katman: reklamı sona sar ve "Atla"ya bas.
  // YouTube, button.click() ile üretilen sahte tıklamaları yok sayıyor.
  // Bu yüzden düğmenin konumu LinSurf'e bildirilir; LinSurf oraya gerçek
  // fare tıklaması gönderir.
  // -------------------------------------------------------------------
  const isVisible = (el) => {
    const r = el.getBoundingClientRect();
    if (r.width < 4 || r.height < 4) return null;
    const cs = getComputedStyle(el);
    if (cs.display === 'none' || cs.visibility === 'hidden') return null;
    return r;
  };

  const findSkipButtons = (player) => {
    const found = Array.from(document.querySelectorAll(skipSelector));
    // YouTube class adını değiştirirse yalnızca player içindeki butonları
    // metin/aria-label üzerinden tara. Sayfanın diğer butonlarına dokunma.
    if (player) {
      player.querySelectorAll('button,[role="button"]').forEach(button => {
        const label = (
          (button.getAttribute('aria-label') || '') + ' ' +
          (button.getAttribute('title') || '') + ' ' +
          (button.textContent || '')
        ).replace(/\s+/g, ' ').trim().toLowerCase();
        if (label.includes('skip') || label.includes('atla') ||
            label.includes('reklamı geç') || label.includes('reklami gec'))
          found.push(button);
      });
    }
    return found;
  };

  const clickSkip = (player) => {
    let target = null;
    for (const button of findSkipButtons(player)) {
      try { button.click(); } catch (_) {}
      // Gerçek tıklama için en içteki görünür button'u tercih et.
      const r = isVisible(button);
      if (r && (!target || button.tagName === 'BUTTON')) target = { button, r };
    }
    if (!target) return;
    const x = target.r.left + target.r.width / 2;
    const y = target.r.top + target.r.height / 2;
    if (x < 0 || y < 0 || x > innerWidth || y > innerHeight) return;
    sendToLinSurf('__linsurf_trusted_click__ ' + x.toFixed(1) + ' ' + y.toFixed(1));
  };

  const adIsShowing = (player) =>
    player.classList.contains('ad-showing') ||
    player.classList.contains('ad-interrupting') ||
    !!player.querySelector('.ytp-ad-player-overlay,.ytp-ad-text,.ytp-ad-preview-container');

  // Reklam ve asıl video aynı <video> öğesini kullanır. Reklam sırasında
  // değiştirdiğimiz ses/hızı reklam bitince geri ver; aksi halde asıl video
  // sessiz veya 16x hızda başlayabiliyordu.
  let adActive = false;
  let savedMuted = false;
  let savedRate = 1;

  const finishAd = () => {
    const player = document.querySelector('#movie_player');
    if (!player) return;
    const video = player.querySelector('video');

    if (!adIsShowing(player)) {
      if (adActive) {
        adActive = false;
        if (video) {
          try {
            video.muted = savedMuted;
            if (video.playbackRate === 16) video.playbackRate = savedRate;
          } catch (_) {}
        }
      }
      return;
    }

    if (!adActive) {
      adActive = true;
      if (video) {
        savedMuted = video.muted;
        savedRate = video.playbackRate === 16 ? 1 : video.playbackRate;
      }
    }

    if (video) {
      try {
        video.muted = true;
        video.playbackRate = 16;
        const d = Number(video.duration);
        if (Number.isFinite(d) && d > 0.2)
          video.currentTime = Math.max(video.currentTime, d - 0.02);
      } catch (_) {}
    }

    clickSkip(player);
  };

  const run = () => {
    removeVisualAds();
    finishAd();
  };

  // MutationObserver YouTube'da saniyede yüzlerce kez tetiklenir; işi en
  // fazla ~30 ms'de bir yapacak şekilde birleştir.
  let pending = false;
  const schedule = () => {
    if (pending) return;
    pending = true;
    setTimeout(() => { pending = false; run(); }, 30);
  };

  const start = () => {
    if (!document.documentElement) return setTimeout(start, 20);

    new MutationObserver(schedule).observe(document.documentElement, {
      childList: true,
      subtree: true,
      attributes: true,
      attributeFilter: ['class', 'aria-label', 'disabled']
    });

    document.addEventListener('yt-navigate-start', run, true);
    document.addEventListener('yt-navigate-finish', run, true);
    document.addEventListener('yt-page-data-updated', run, true);
    document.addEventListener('visibilitychange', run, true);

    let tick = 0;
    setInterval(() => {
      finishAd();
      if (++tick % 10 === 0) removeVisualAds();
    }, 50);
    run();
  };

  start();
})();
