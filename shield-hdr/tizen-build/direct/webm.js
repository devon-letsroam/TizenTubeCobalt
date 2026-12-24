// Clear PQ WebM extension for the verified Cobalt 2.0.3 decoder.
// The activity installs this only after checking both the running HDMI mode and
// its private GPU worker. The browser still selects tracks and keys.
(function installShieldWebm(w) {
  'use strict';
  const onTvPage = () => w === w.top && w.location.origin === 'https://www.youtube.com' &&
      /^\/tv\/?$/.test(w.location.pathname);
  if (!onTvPage() || w.__shieldEncrypted) return false;
  if (w.__shieldWebm) return w.__shieldWebm.active === true;
  const MS = w.MediaSource, SB = w.SourceBuffer;
  if (!MS?.prototype || !SB?.prototype) return false;
  const nativeSupport = MS.isTypeSupported;
  const installed = [];
  // The level can change with the selected resolution. Keep every signal
  // field explicit, including limited range, 4:2:0, BT.2020 NCL and PQ.
  const profile = /^codecs="(vp09\.02\.(?:10|11|20|21|30|31|40|41|50|51)\.10\.0[01]\.09\.16\.09\.00)"$/;
  let queries = 0, accepted = 0, appends = 0, otherPq = 0;
  let active = false;

  function parsePq(type) {
    // Check the original spelling before the browser parser can discard any
    // conflicting range, rate, bit depth, chroma or transfer fields.
    if (typeof type !== 'string' || type.length > 320 || !type.includes('vp09.02.') ||
        /[^\t\x20-\x7e]/.test(type)) return;
    const [container, codecs, ...params] = type.split(';');
    if (container.trim() !== 'video/webm' || !codecs) return;
    const found = profile.exec(codecs.trim().replace(/\s*=\s*/, '='));
    if (!found) {
      if (codecs.includes('.09.16.09.')) ++otherPq;
      return;
    }
    ++queries;
    const codec = found[1];
    if (params[params.length - 1]?.trim() === '') params.pop();
    const values = Object.create(null);
    let transfer = false;
    for (const param of params) {
      if (param.trim() === 'eotf=smpte2084') {
        if (transfer) return;
        transfer = true;
        continue;
      }
      const m = /^(width|height|framerate|bitrate)\s*=\s*([1-9]\d{0,8}(?:\.\d{1,6})?)$/.exec(param.trim());
      if (!m || m[1] in values || (m[1] !== 'framerate' && m[2].includes('.'))) return;
      values[m[1]] = Number(m[2]);
    }
    const {width, height, framerate, bitrate} = values;
    if (width !== undefined || height !== undefined) {
      if (!Number.isInteger(width) || !Number.isInteger(height)) return;
      const shorter = Math.min(width, height);
      if (shorter < 64 || shorter > 2160 || Math.max(width, height) > 3840) return;
    }
    if (framerate > 60 || bitrate > 42000000) return;
    const vp9 = type.replace(codec, 'vp9');
    const fallback = transfer ? vp9.replace(/;\s*eotf=smpte2084\s*(?=;|$)/, '') : vp9;
    return {fallback, width, height};
  }

  function stop() {
    active = false;
    resumeCues = null;
    forgetAttempt();
    hint = null;
    w.removeEventListener('keydown', rememberTile, true);
    w.removeEventListener('pagehide', stop);
    w.document.removeEventListener('encrypted', protectedMedia, true);
    for (const [object, key, original, ours] of installed) {
      try {
        if (Object.getOwnPropertyDescriptor(object, key)?.value === ours)
          Object.defineProperty(object, key, original);
      } catch (_) { /* A later owner may have frozen the prototype. */ }
    }
    // A page can freeze the property after installation. A stale handle
    // must stay inactive even if the browser refuses to remove it.
    if (w.__shieldWebm === api) Reflect.deleteProperty(w, '__shieldWebm');
  }
  function protectedMedia() {
    Reflect.set(w, '__shieldEncrypted', true);
    stop();
  }
  function clearPage() {
    if (!onTvPage() || w.__shieldEncrypted) return false;
    for (const video of w.document.querySelectorAll('video')) {
      if (video.mediaKeys || video.webkitKeys) return false;
    }
    return true;
  }
  function candidate(type, rejected) {
    if (!active) return;
    const pq = parsePq(type);
    if (!pq) return;
    const {fallback, width, height} = pq;
    try {
      if (!clearPage() || (!rejected && nativeSupport.call(MS, type) !== false)) return;
      const supported = nativeSupport.call(MS, fallback);
      if (supported === true) return fallback;
      if (supported !== false || !(height > 2160)) return;
      // Android's VP9 size query rejects tall frames the PQ decoder can play.
      // Probe the same load in landscape, keeping rate and bitrate unchanged.
      const landscape = fallback.replace(/(;\s*(width|height)\s*=\s*)\d+/g,
          (_, prefix, name) => prefix + (name === 'width' ? height : width));
      if (nativeSupport.call(MS, landscape) !== true) return;
      // Never pass landscape dimensions to the demuxer. The original WebM
      // initialization segment supplies the real portrait geometry.
      const demux = fallback.replace(/;\s*(?:width|height)\s*=\s*\d+\s*(?=;|$)/g, '');
      if (nativeSupport.call(MS, demux) === true && active && clearPage()) return demux;
    } catch (_) { /* Keep the original response on a failed probe. */ }
  }
  function patch(object, key, make) {
    const original = Object.getOwnPropertyDescriptor(object, key);
    if (typeof original?.value !== 'function' || !original.writable) throw new TypeError(key);
    const ours = make(original.value);
    Object.defineProperty(object, key, { ...original, value: ours });
    installed.push([object, key, original, ours]);
  }
  const retry = native => function(type) {
    try { return Reflect.apply(native, this, arguments); }
    catch (error) {
      if (arguments.length !== 1 || error?.name !== 'NotSupportedError') throw error;
      const fallback = candidate(type, false);
      if (!fallback) throw error;
      // Only the MIME hint changes. The original initialization segment,
      // color metadata and packets reach Cobalt and the checked VP9 decoder.
      const value = Reflect.apply(native, this, [fallback]);
      ++appends;
      return value;
    }
  };
  // A title is only a lookup hint. The decoder requires a verified, limited
  // BT.2020 PQ track. Never infer HDR from a title, menu or video resolution.
  let attempt = null, hint = null, preparing = null, resumeCues = null;
  const hdr = /\b(?:HDR(?:10)?|Dolby\s+Vision)\b/i;
  const watchId = () => (w.location.href || '').match(/(?:[?&]v=|\/shorts\/)([\w-]{11})(?=[&#?/]|$)/)?.[1];
  const fixedStart = () => /(?:[?&#](?:t|start|time_continue)=|\/shorts\/)/.test(w.location.href);
  function rememberTile(ev) {
    if (attempt) {
      if (ev.key !== 'Enter' && ev.keyCode !== 13) attempt.retryAt = null;
      if (attempt.switched && !attempt.confirmed &&
          (ev.key === 'ArrowLeft' || ev.key === 'ArrowRight' || ev.keyCode === 37 || ev.keyCode === 39))
        attempt.seekKey = true;
      attempt.input = true;
      attempt.cancelControls?.();
    } else if (preparing) preparing.input = true;
    if (!active || ev.repeat || (ev.key !== 'Enter' && ev.keyCode !== 13)) return;
    // The Android media title can arrive seconds after a selection. Keep
    // only a short-lived hint from the focused card, never its title.
    try {
      const d = w.document;
      const tile = d.activeElement?.closest?.('ytlr-tile-renderer,ytlr-compact-video-renderer,ytlr-video-renderer') ||
          d.querySelector('ytlr-tile-renderer[focused],ytlr-tile-renderer.ytlr-focus,ytlr-tile-renderer.focused');
      if (!tile) return;
      hint = null;
      const text = tile.getAttribute?.('aria-label') || tile.textContent;
      if (!text || text.length > 1500 || !hdr.test(text)) return;
      const id = tile.data?.onSelectCommand?.watchEndpoint?.videoId;
      hint = {id:typeof id === 'string' ? id : '', before:watchId(), until:Date.now()+4500};
    } catch (_) { hint = null; }
  }
  function snapshot(pending) {
    if (!active || !clearPage()) return;
    const id = watchId();
    if (!id) return;
    const p = w.document.querySelector('.html5-video-player');
    if (p?.classList?.contains('ad-showing')) return;
    if (!p || typeof p.getPlayerResponse !== 'function') return pending;
    const r = p.getPlayerResponse?.(), f = r?.streamingData?.adaptiveFormats, details = r?.videoDetails;
    const status = r?.playabilityStatus?.status;
    if ((status != null && status !== 'OK') || details?.isUpcoming || details?.isPostLiveDvr ||
        r?.streamingData?.licenseInfos || r?.playerConfig?.daiConfig?.enableDai ||
        (Array.isArray(f) && f.some(t => t.drmFamilies || t.drmTrackType || t.isEncrypted || t.encryptionScheme))) return;
    // The watch route can change one event before its player or response.
    // Only request() may ask Android to check again, never a pending handoff.
    if (details?.videoId && !/^[\w-]{11}$/.test(details.videoId)) return;
    if (!status || details?.videoId !== id || !Array.isArray(f) || !f.length ||
        typeof p.loadVideoByPlayerVars !== 'function') return pending;
    if (details.isLive) {
      const live = r.playerConfig?.livePlayerConfig;
      if (details.isLowLatencyLiveStream ||
          /_LATENCY_(?:ULTRA_)?LOW$/.test(details.latencyClass) ||
          live?.hasSubfragmentedWebm || live?.hasSubfragmentedFmp4 ||
          live?.defraggedFromSubfragments || live?.isLiveHeadPlayable === false) return;
      if (details.isLiveContent == null) return pending;
      if (details.isLiveContent !== true) return;
    }
    return {id, p, r, f, details};
  }

  // If YouTube already offers compatible clear VP9 PQ, let the original
  // session manage its audio, adaptation and transport. A browser-managed
  // representation does not require an exposed URL.
  function offersNativePq(formats) {
    return formats.some(t => {
      const {mimeType:m,width,height,colorInfo:c} = t;
      if (typeof m !== 'string' || !m.startsWith('video/webm;') ||
          !Number.isInteger(width) || !Number.isInteger(height) || Math.min(width,height) < 64 ||
          Math.min(width,height) > 2160 || Math.max(width,height) > 3840 ||
          (t.fps != null && !(t.fps > 0 && t.fps <= 60)) || t.bitrate > 42000000 ||
          (t.bitDepth != null && t.bitDepth !== 10) || t.fullRange ||
          (c?.primaries && c.primaries !== 'COLOR_PRIMARIES_BT2020') ||
          (c?.matrixCoefficients && c.matrixCoefficients !== 'COLOR_MATRIX_COEFFICIENTS_BT2020_NCL'))
        return false;
      const pq = c?.transferCharacteristics === 'COLOR_TRANSFER_CHARACTERISTICS_SMPTEST2084';
      if (m === 'video/webm; codecs="vp9.2"') return pq;
      return (!c?.transferCharacteristics || pq) && profile.test(m.slice(11).trim());
    });
  }

  // The route and response can lead the actual player clock. An audio-only
  // partial response also cannot tell us whether native VP9 PQ is available.
  function currentVideo(id, data, formats) {
    return (!data?.video_id || data.video_id === id) &&
        formats.some(t => t.mimeType?.startsWith('video/'));
  }

  function bookmark(config) {
    return Number(config?.startPosition?.streamTimeMillis)/1000 || Number(config?.startSeconds) || 0;
  }

  function resumeFailure(at, duration, current, saved) {
    // The TV may restart at zero or return a slightly stale bookmark.
    // Respect newer progress and distant targets even during buffering.
    const stale = pos => pos <= 1 || (pos <= at && at - pos <= 10);
    return Number.isFinite(at) && at > 1 && at < duration && stale(current) && stale(saved);
  }

  function request(hdrHint = false, reselected = false, busy = false) {
    try {
      const retrying = reselected === true && attempt?.confirmed && attempt.playbackFailed &&
          Number.isFinite(attempt.retryAt) && !fixedStart() && watchId() === attempt.id;
      const now = snapshot('wait');
      if (now === 'wait') {
        // A gap in an existing handoff is not a new selection. Only an
        // explicit retry of confirmed failed playback may wait on that ID.
        return attempt?.id === watchId() && !retrying ? '' : now;
      }
      if (!now) {
        // A playing home preview can keep the shared SurfaceView busy.
        // End the old lookup here, but only atMenu() may retire the view.
        if (outsideWatch()) {
          forgetAttempt();
          return 'home';
        }
        return '';
      }
      const {id, p, f, details} = now;
      // Autoplay may move directly into an ordinary video without passing
      // through Home. Retire the previous Android lookup and retry state once.
      const prior = attempt || preparing;
      const stock = prior && prior.id !== id ? 'stock' : '';
      if (preparing && preparing.id !== id) preparing = null;
      const replay = attempt?.id === id && attempt.confirmed && reselected === true &&
          [1,3].includes(p.getPlayerState?.()) &&
          !f.some(t => t.mimeType === 'video/webm; codecs="vp9.2"' || t.mimeType?.includes('vp09.02.'));
      if (retrying && !replay && [-1,1,3,5].includes(p.getPlayerState?.())) return 'wait';
      if (attempt?.id === id && !replay) return '='+id;
      const retryAt = replay ? attempt.retryAt : null;
      const recovery = replay && attempt.playbackFailed === true;
      if (recovery && attempt.retried && !details.isLive && !fixedStart()) {
        // YouTube already started its normal session for this selection.
        // Leave it in charge after the first explicit HDR retry failed.
        // No automatic reload, re-request or third handoff on this visit.
        forgetAttempt();
        hint = null;
        attempt = {id};
        try {
          const current = Number(p.getCurrentTime?.());
          const saved = bookmark(now.r.playerConfig?.playbackStartConfig);
          if (p.getVideoData?.()?.video_id === id && Number.isFinite(current) &&
              resumeFailure(retryAt, Number(details.lengthSeconds), current, saved))
            p.seekTo?.(retryAt, true);
        } catch (_) { /* Keep YouTube's own position if seeking is unavailable. */ }
        return 'stock';
      }
      if (attempt) forgetAttempt();
      const selected = hint && hint.until > Date.now() && hint.before !== id && (!hint.id || hint.id === id);
      // Shorts and live broadcasts often lack an HDR label, and this TV
      // client may list only SDR versions. Ask once for a verified native
      // pair, leaving the current source playing until one is available.
      const short = w.location.href.includes('/shorts/');
      const pq = f.some(t => t.colorInfo?.transferCharacteristics?.endsWith('2084') ||
            /\.09\.16\.09\./.test(t.mimeType));
      const native = pq && offersNativePq(f);
      const data = native ? null : p.getVideoData?.();
      const wanted = short || details.isLive || replay || selected || hdrHint || pq ||
          hdr.test(details.title || '') || (data?.video_id === id && hdr.test(data.title || ''));
      if (!native && wanted && !replay && !currentVideo(id, data, f)) {
        if (selected) hint.id = id;
        return 'wait';
      }
      // Preserve a one-use card hint for this ID while the prior codec closes.
      if (selected && busy && !native) hint.id = id;
      else if (hint && (selected || hint.until <= Date.now())) hint = null;
      if (native) { preparing = null; return stock; }
      if (!wanted) return stock;
      // Keep input across repeated playback events while native track selection is pending.
      if (!preparing && !details.isLive && !fixedStart())
        preparing = {id,input:false,retryAt,initial:!replay,recovery};
      // Upper case means the current response itself signals PQ. A title
      // or thumbnail may start a lookup but cannot hide ordinary playback.
      return (pq ? (short ? 'S' : 'V') : (short ? 's' : 'v'))+id;
    } catch (_) { return ''; }
  }

  function outsideWatch() {
    return active && clearPage() && !/(?:[?&]v=|\/shorts\/)/.test(w.location.href || '');
  }

  function atMenu() {
    if (!outsideWatch()) return false;
    for (const v of w.document.querySelectorAll('video')) {
      if (v.paused === false && !v.ended && v.readyState > 0) return false;
    }
    forgetAttempt();
    return true;
  }

  function forgetAttempt() {
    preparing = null;
    if (attempt?.failed) {
      try { attempt.p.removeEventListener('onError', attempt.failed); } catch (_) {}
    }
    attempt?.lookup?.abort();
    attempt?.cancelControls?.();
    attempt = null;
  }

  function focusedWatch(node, ui) {
    return !!node && node.__instance === ui && ui?.el === node &&
        ui.props?.isActive === true && ui.props.focused === true &&
        !ui.props.isHidden && !ui.props.errorMetadata && !ui.props.isAudioOnlyPlayback;
  }

  // The native side only asks while this player has a queued PQ picture.
  // A playing video alone says nothing about the TV's separate watch overlay.
  // Only an unambiguous idle controller can yield its place above the video.
  function unobstructed() {
    try {
      const d = w.document, id = watchId();
      if (!id || !active || !clearPage() || d.hidden || w.location.href.includes('/shorts/')) return false;
      if (w.__shieldRange?.popupVisible?.()) return false;
      const node = d.querySelector('ytlr-watch-default'), ui = node?.__instance;
      if (!focusedWatch(node, ui) || ui.props.isPlaying !== true) return false;
      const states = Object.values(ui.state).filter(x => x?.type === 'idle');
      if (states.length !== 1 || Object.keys(states[0]).length !== 1) return false;
      const p = d.querySelector('.html5-video-player');
      if (!p || p.classList?.contains('ad-showing') || p.getPlayerState() !== 1 ||
          p.getVideoData()?.video_id !== id || p.isSubtitlesOn() !== false ||
          (attempt && (attempt.p !== p || attempt.id !== id || attempt.playbackFailed))) return false;
      if (d.querySelector('.caption-window, [aria-modal="true"]')) return false;
      // The TV player keeps its Stats for nerds node after closing it.
      // Avoid forcing layout. Unknown visibility keeps the UI in front.
      const stats = d.querySelector('.ytp-sfn');
      if (stats && (stats.style?.display !== 'none' || p.isVideoInfoVisible?.() === true))
        return false;
      let playing = false;
      for (const v of d.querySelectorAll('video')) {
        if (v.paused || v.ended) continue;
        if (playing || v.seeking || v.error || !(v.readyState >= 3)) return false;
        for (const track of v.textTracks || []) if (track.mode === 'showing') return false;
        playing = true;
      }
      return playing;
    } catch (_) { return false; }
  }

  // YouTube TV owns a watch overlay separate from the HTML5 player.
  // Restore its prior state once, and only if the handoff exposed it.
  function armControls(a) {
    try {
      const {p, id} = a;
      const node = w.document.querySelector('ytlr-watch-default'), ui = node?.__instance;
      const focused = () => focusedWatch(node, ui);
      if (!focused() || typeof ui.transition !== 'function') return;
      // Kabuki's state field name is minified. Reuse its own idle object only
      // if this exact controller was idle before the programmatic source change.
      const slots = Object.keys(ui.state).filter(k => ui.state[k]?.type === 'idle');
      if (slots.length !== 1) return;
      const key = slots[0], idle = ui.state[key];
      if (Object.keys(idle).length !== 1) return;
      const inputs = ['pointerdown', 'touchstart', 'wheel'];
      let timer, listening = false, queued = false, paints = 0;
      function cancel() {
        a.cancelControls = a.finishControls = null;
        for (const type of inputs) w.removeEventListener(type, cancel, true);
        w.clearTimeout(timer);
        if (listening) try { p.removeEventListener('onStateChange', ready); } catch (_) {}
      }
      function restore() {
        if (!a.finishControls) return;
        try {
          if (attempt !== a || a.input || !active || !clearPage() || watchId() !== id ||
              w.document.querySelector('.html5-video-player') !== p ||
              p.classList?.contains('ad-showing') || p.getPlayerState() !== 1 ||
              p.getPlayerResponse?.()?.videoDetails?.videoId !== id ||
              w.document.querySelector('ytlr-watch-default') !== node || node.__instance !== ui ||
              ui.el !== node || !focused()) return cancel();
          // The player can announce PLAYING before the TV overlay sees it.
          // Allow a few paints for the component to catch up. A remote key
          // still cancels immediately, including between those paints.
          if (ui.props.isPlaying !== true && ++paints < 8)
            return w.requestAnimationFrame(restore);
          cancel();
          const now = ui.state[key];
          if (ui.props.isPlaying === true && idle.type === 'idle' && now?.type === 'control' &&
              Object.keys(now).length === 2 && Object.values(now).includes('progress'))
            ui.transition(idle);
        } catch (_) { cancel(); }
      }
      function ready() {
        if (!a.finishControls || queued) return;
        try {
          const state = p.getPlayerState();
          if (attempt !== a || a.input || (state !== 1 && state !== 3)) return cancel();
          if (state === 1) {
            queued = true;
            w.requestAnimationFrame(restore);
          } else if (!listening) {
            listening = true;
            p.addEventListener('onStateChange', ready);
          }
        } catch (_) { cancel(); }
      }
      a.cancelControls = cancel;
      a.finishControls = ready;
      // Cover the host's bounded startup and decode-only resume window.
      // This is cleanup only. Restoration runs on the first confirmed frame.
      timer = w.setTimeout(cancel, 11500);
      for (const type of inputs) w.addEventListener(type, cancel, {capture:true, passive:true});
    } catch (_) { a.cancelControls?.(); }
  }

  function picture(id) {
    const a = attempt;
    if (!a || a.id !== id || !a.original || a.confirmed) return;
    a.confirmed = true;
    a.finishControls?.();
    // A confirmed picture cannot subsequently time out. Release the old
    // streaming response and never switch back just because frames are late.
    a.original = null;
    // YouTube's Retry can restart at zero or at a stale watch-history bookmark.
    // Keep its time for one explicit retry. Never trigger a reload here.
    if (a.start == null || fixedStart() || typeof a.p.addEventListener !== 'function' ||
        typeof a.p.removeEventListener !== 'function') return;
    a.failed = e => {
      try {
        if (attempt !== a) return;
        a.retryAt = null;
        a.playbackFailed = false;
        if (Number(e?.data ?? e?.errorCode ?? e?.code ?? e) !== 5 ||
            watchId() !== id || !clearPage() || fixedStart() || a.p.classList?.contains('ad-showing') ||
            w.document.querySelector('.html5-video-player') !== a.p) return;
        const shown = a.p.getVideoData?.()?.video_id;
        if (shown && shown !== id) return;
        a.playbackFailed = true;
        const at = Number(a.p.getCurrentTime?.());
        if (Number.isFinite(at) && at > 1) a.retryAt = at;
      } catch (_) {}
    };
    try { a.p.addEventListener('onError', a.failed); } catch (_) { a.failed = null; }
  }

  function play(p, id, response, start, quality) {
    const args = {videoId:id,video_id:id,raw_player_response:response,autoplay:1};
    if (start != null) Object.assign(args,{startSeconds:start,start:String(start)});
    if (quality) args.suggestedQuality = quality;
    p.loadVideoByPlayerVars(args);
  }
  function rollback(id) {
    const prev = attempt;
    if (prev?.id !== id || !prev.original) return false;
    forgetAttempt();
    if (!prev.switched) return false;
    attempt = {id};
    try {
      // A late timer must never replay a stale response over a native error,
      // a pause, an eligibility change or the viewer's fresh selection.
      const now = snapshot();
      if (!now || now.id !== id || now.p !== prev.p || prev.original.playabilityStatus?.status !== 'OK' ||
          ![1,3].includes(prev.p.getPlayerState?.()) || prev.p.querySelector?.('video')?.error ||
          (prev.input && !now.f.some(t => t.mimeType === 'video/webm; codecs="vp9.2"' ||
            t.mimeType?.includes('vp09.02.')))) return false;
      const shown = prev.p.getVideoData?.()?.video_id;
      if (shown && shown !== id) return false;
      let start = prev.start, response = prev.original;
      // A remote seek can happen while the new source is still buffering.
      // Only accept a new target when Cobalt and the element agree.
      if (prev.seekKey && start != null && !fixedStart()) {
        const v = prev.p.querySelector?.('video'), at = Number(prev.p.getCurrentTime?.());
        if (v?.seeking === true && Number.isFinite(v.currentTime) && at >= 0 &&
            at < Number(now.details.lengthSeconds) && Math.abs(at - v.currentTime) < 0.2) {
          start = at;
          const cfg = response.playerConfig || {};
          response = {...response, playerConfig:{...cfg, playbackStartConfig:{
            ...cfg.playbackStartConfig, startSeconds:at,
            startPosition:{streamTimeMillis:String(Math.round(at*1000))}}}};
        }
      }
      play(prev.p,id,response,start);
      return true;
    } catch (_) { return false; }
  }
  // Only call during the initial handoff of an already approved, clear HDR recording.
  // The caller owns cancellation, rechecks the player, and retains start for rollback.
  async function hdrResume(track, start, {initial, vod, header, signal, memo} = {}) {
    if (initial !== true || vod !== true || !Number.isFinite(start) || start <= 0.45 ||
        !track || signal?.aborted) return start;
    const t = track, color = t.colorInfo;
    if (!Number.isInteger(t.itag) || t.itag < 330 || t.itag > 337 ||
        (t.mimeType !== 'video/webm; codecs="vp9.2"' &&
         t.mimeType !== 'video/webm; codecs="vp09.02.51.10.01.09.16.09.00"') ||
        color?.primaries !== 'COLOR_PRIMARIES_BT2020' ||
        color.matrixCoefficients !== 'COLOR_MATRIX_COEFFICIENTS_BT2020_NCL' ||
        color.transferCharacteristics !== 'COLOR_TRANSFER_CHARACTERISTICS_SMPTEST2084' ||
        (t.bitDepth != null && t.bitDepth !== 10) || t.isLive || t.isUpcoming || t.isPostLiveDvr ||
        t.targetDurationSec != null || t.isEncrypted || t.drmFamilies || t.drmTrackType ||
        t.drmParams || t.licenseInfos || t.encryptionScheme || t.cipher || t.signatureCipher) return start;

    const decimal = s => typeof s === 'string' && /^\d{1,15}$/.test(s) ? Number(s) : NaN;
    const length = decimal(t.contentLength), duration = decimal(t.approxDurationMs);
    const split = decimal(t.indexRange?.start), count = decimal(t.indexRange?.end) + 1;
    if (!(start < duration / 1000 && decimal(t.initRange?.start) === 0 && split > 0 &&
          decimal(t.initRange?.end) + 1 === split && split < count && count <= 65536 &&
          count < length)) return start;

    function choose(cue) {
      // A variable-length cluster can extend well past the saved position.
      // Limit how far playback rewinds, regardless of the next keyframe.
      const target = (cue + 1) / 1000;
      return cue >= 0 && target <= start && start - target <= 5.25
        ? target : start;
    }
    let key;
    // Read only the narrow, one-track indexed WebM layout used by these streams.
    // Never truncate a segment size or cluster offset to a 32-bit bitwise operand.
    function align(bytes) {
      if (!(bytes instanceof Uint8Array) || bytes.length !== count) return start;
      let pos = 0;
      function check(ok) { if (!ok) throw Error('Unsupported WebM index'); }
      function number(n, value = 0) {
        check(n >= 0 && n <= 8 && pos + n <= count);
        while (n-- > 0) value = value * 256 + bytes[pos++];
        check(Number.isSafeInteger(value));
        return value;
      }
      function vint(id) {
        const first = bytes[pos++], n = Math.clz32(first) - 24;
        check(first && n <= (id ? 3 : 7));
        const value = number(n, id ? first : first - 2 ** (7 - n));
        check(id || value !== 2 ** (7 * (n + 1)) - 1);
        return value;
      }
      function bound(limit) {
        const size = vint(false);
        check(size > 0 && pos + size <= limit);
        return pos + size;
      }
      function box(id, limit) { check(vint(true) === id); return bound(limit); }
      function uint(id, limit) { return number(box(id, limit) - pos); }
      // Search siblings only. Never search arbitrary bytes for an element marker.
      function find(id, limit) {
        while (pos < limit) {
          const tag = vint(true), end = bound(limit);
          if (tag === id) return end;
          pos = end;
        }
        throw Error('Missing WebM field');
      }
      const ebml = box(0x1a45dfa3, split);
      check(number(find(0x4282, ebml) - pos) === 0x7765626d); // webm
      pos = ebml;
      check(box(0x18538067, length) === length);
      const base = pos, info = find(0x1549a966, split);
      let scale;
      while (pos < info) {
        const id = vint(true), end = bound(info);
        check(id !== 0x2ad7b2);
        if (id === 0x2ad7b1) {
          check(scale == null);
          scale = number(end - pos);
        }
        pos = end;
      }
      check(scale === 1000000);
      const tracks = find(0x1654ae6b, split), entry = box(0xae, tracks);
      check(entry === tracks);
      const trackId = number(find(0xd7, entry) - pos);
      check(trackId > 0 && number(find(0x83, entry) - pos) === 1 &&
            number(find(0x86, entry) - pos) === 0x565f565039); // V_VP9
      pos = split;
      check(box(0x1c53bb6b, count) === count);
      let previous = -1, offset = -1, cue = -1;
      const times = key ? [] : null;
      while (pos < count) {
        const point = box(0xbb, count), time = uint(0xb3, point);
        check(box(0xb7, point) === point && uint(0xf7, point) === trackId);
        const cluster = base + uint(0xf1, point);
        check(pos === point && time > previous && time < duration && cluster > offset &&
              cluster < length && (previous !== -1 || (time === 0 && cluster === count)));
        times?.push(time);
        previous = time;
        offset = cluster;
        if (time / 1000 <= start) cue = time;
      }
      if (times?.length && times.length <= 4096) memo.pending = [key,new Uint32Array(times)];
      return choose(cue);
    }

    let controller, timer, cancel;
    try {
      if (header != null) return align(header instanceof ArrayBuffer ? new Uint8Array(header) : header);
      if (!signal || typeof signal.addEventListener !== 'function' ||
          typeof signal.removeEventListener !== 'function' || typeof fetch !== 'function' ||
          typeof AbortController !== 'function' || typeof ReadableStream !== 'function' ||
          typeof ReadableStream.prototype.getReader !== 'function' ||
          typeof t.url !== 'string' || t.url.length > 8192) return start;
      const u = new URL(t.url);
      if (u.protocol !== 'https:' || !u.hostname.endsWith('.googlevideo.com') ||
          u.port || u.username || u.password || u.hash || u.pathname !== '/videoplayback' ||
          u.searchParams.has('range') || u.searchParams.getAll('itag').length !== 1 ||
          u.searchParams.get('itag') !== String(t.itag)) return start;
      // Reuse only validated timing data from this page. Preserve the
      // decimal revision as text since it can exceed JS integer precision.
      if (memo && /^[\w-]{11}$/.test(memo.id) && duration <= 0xffffffff &&
          typeof t.lastModified === 'string' && /^[1-9]\d{0,17}$/.test(t.lastModified)) {
        key = [memo.id,t.itag,t.lastModified,length,duration,split,count].join(':');
        const times = memo.entries?.get(key);
        if (times) {
          let lo = 0, hi = times.length;
          while (lo < hi) {
            const mid = (lo + hi) >> 1;
            if (times[mid] / 1000 <= start) lo = mid + 1;
            else hi = mid;
          }
          return choose(lo ? times[lo-1] : -1);
        }
      }
      controller = new AbortController();
      const stopped = new Promise(resolve => {
        cancel = () => { resolve(null); controller.abort(); };
        signal.addEventListener('abort', cancel, {once:true});
        timer = setTimeout(cancel, 250);
      });
      async function read() {
        const response = await fetch(t.url, {method:'GET', credentials:'omit', redirect:'error',
          referrerPolicy:'no-referrer', signal:controller.signal, headers:{Range:'bytes=0-' + (count - 1)}});
        if (controller.signal.aborted || response.status !== 206 || response.redirected ||
            (response.headers.has('Content-Range') &&
             response.headers.get('Content-Range') !== 'bytes 0-' + (count - 1) + '/' + length) ||
            response.headers.get('Content-Length') !== String(count) ||
            (response.headers.get('Content-Encoding') || 'identity') !== 'identity') return null;
        const reader = response.body.getReader(), data = new Uint8Array(count);
        let at = 0;
        for (;;) {
          const {value, done} = await reader.read();
          if (controller.signal.aborted) return null;
          if (done) return at === count ? data : null;
          if (!(value instanceof Uint8Array) || !value.length || value.length > count - at) return null;
          data.set(value, at);
          at += value.length;
        }
      }
      const bytes = await Promise.race([read(), stopped]);
      return !signal.aborted && bytes ? align(bytes) : start;
    } catch (_) {
      return start;
    } finally {
      if (timer != null) clearTimeout(timer);
      if (cancel) signal.removeEventListener('abort', cancel);
      controller?.abort();
    }
  }

  function switchTrack(id, tracks) {
    try {
      const cur = snapshot();
      if (!cur || cur.id !== id || attempt?.id === id || offersNativePq(cur.f) ||
          !Array.isArray(tracks) ||
          tracks.length < 2 || tracks.length > 9 || !tracks.every(t =>
            typeof t.url === 'string' && /^https:\/\/[a-z0-9.-]+\.googlevideo\.com\/videoplayback\?/.test(t.url)) ||
          !tracks.some(t => t.mimeType === 'video/webm; codecs="vp9.2"' &&
            t.colorInfo?.transferCharacteristics === 'COLOR_TRANSFER_CHARACTERISTICS_SMPTEST2084') ||
          !tracks.some(t => t.mimeType?.startsWith('audio/'))) return 0;
      const {p,r} = cur;
      // A confirmed, explicit retry retains its existing recovery rules.
      const fresh = preparing?.id !== id || preparing.initial;
      if (fresh && !currentVideo(id, p.getVideoData?.(), cur.f)) return 0;
      const live = cur.details.isLive === true;
      if (live) {
        // Leave DVR playback where the viewer put it. The native player
        // calculates the head and requests matching numbered segments.
        if (p.isAtLiveHead?.() !== true || tracks.length !== 2 || !tracks.every(t =>
            Number.isInteger(t.targetDurationSec) && t.targetDurationSec >= 1 &&
            t.targetDurationSec <= 30 && t.targetDurationSec === tracks[0].targetDurationSec &&
            t.maxDvrDurationSec === tracks[0].maxDvrDurationSec &&
            t.indexRange == null && t.initRange == null && t.contentLength == null)) return 0;
      } else if (tracks.some(t => t.targetDurationSec != null)) return 0;
      if (p.getPlayerState?.() === 2 || p.getPlayerState?.() === 0) return 0;
      const start = live ? 0 : Math.max(0, Number(p.getCurrentTime?.()) || 0);
      const config = r.playerConfig || {};
      const {serverAbrStreamingUrl, hlsManifestUrl, dashManifestUrl, ...data} = r.streamingData;
      if (live) {
        delete data.hlsFormats;
        delete data.probeUrl;
      }
      const {mediaUstreamerRequestConfig, sabrContextUpdates, ...options} = config.mediaCommonConfig || {};
      const indexed = {...r, playerConfig:{...config,mediaCommonConfig:{...options,useServerDrivenAbr:false}},
        streamingData:{...data,formats:[],adaptiveFormats:tracks}};
      const saved = config.playbackStartConfig;
      const position = bookmark(saved);
      const initial = preparing?.id === id && preparing.initial;
      const manual = !live && preparing?.id === id && preparing.input;
      const duration = Number(cur.details.lengthSeconds);
      const retryAt = preparing?.id === id ? preparing.retryAt : null;
      const retried = preparing?.id === id && preparing.recovery === true;
      const retry = retried && !live && !manual && !fixedStart() &&
          resumeFailure(retryAt, duration, start, position);
      preparing = null;
      const seconds = retry ? retryAt : Math.max(0, manual || start > 1 ? start : position);
      const seek = Number.isFinite(seconds) && (!duration || seconds < duration) ? seconds : 0;
      const video = tracks.find(t => t.mimeType?.startsWith('video/'));
      if (attempt) forgetAttempt();
      const session = attempt = {id,p,original:r,start:live ? null : seek,input:manual,retried};
      const apply = at => {
        if (attempt !== session) return;
        session.lookup = null;
        if (!live) indexed.playerConfig.playbackStartConfig = {...saved, startSeconds:at,
          startPosition:{streamTimeMillis:String(Math.round(at*1000))}};
        armControls(session);
        session.switched = true;
        play(p,id,indexed,at,video.quality);
      };
      // Only the initial resume can move to the preceding keyframe. A
      // timestamp link, manual seek, live edge or Short keeps its target.
      if (initial && !live && !manual && !fixedStart() && seek > 0.45 && video?.indexRange &&
          typeof AbortController === 'function') {
        const handle = session.lookup = new AbortController();
        const memo = {id,entries:resumeCues};
        hdrResume(video,seek,{initial,vod:true,signal:handle.signal,memo}).then(at => {
          if (attempt !== session || handle.signal.aborted) return;
          const now = snapshot(), state = p.getPlayerState?.();
          const current = Number(p.getCurrentTime?.()) || 0;
          // YouTube may still be advancing its startup clock near zero
          // while a saved position is pending. Crossing 1 s during the
          // index read is normal. A jump or a remote seek still wins.
          const starting = start <= 1 && current >= start && current - start <= 1;
          if (!now || now.p !== p || now.id !== id || now.details.isLive || offersNativePq(now.f) ||
              !currentVideo(id, p.getVideoData?.(), now.f) || fixedStart() ||
              state === 2 || state === 0 || session.input ||
              (!starting && Math.abs(current - seek) > 1)) {
            forgetAttempt();
            return;
          }
          // Keep at most four cue arrays (64 KiB total). Commit only after
          // rechecking the active clear recording, account state and input.
          if (memo.pending) {
            if (!resumeCues) resumeCues = new Map();
            if (resumeCues.size >= 4) resumeCues.delete(resumeCues.keys().next().value);
            resumeCues.set(...memo.pending);
          }
          apply(at);
        }).catch(() => { if (attempt === session) rollback(id); });
      } else apply(session.start);
      return 1;
    } catch (_) { rollback(id); return -1; }
  }

  const api = Object.freeze({stop, atMenu, picture, request, switchTrack, rollback, unobstructed,
    // No attempt, loaded, or still waiting for the bounded resume read.
    handoff(id) {
      if (!active || !attempt || attempt.id !== id) return 0;
      return attempt.lookup ? 2 : attempt.switched ? 1 : 0;
    },
    get active() { return active; },
    // Only counters. No media identifiers, page text, URLs or requests.
    counts: () => [queries, accepted, appends, otherPq].join(',')
  });
  try {
    if (!clearPage()) return false;
    patch(MS, 'isTypeSupported', native => function isTypeSupported(type) {
      const result = Reflect.apply(native, this, arguments);
      if (arguments.length === 1 && result === false && candidate(type, true)) {
        ++accepted;
        return true;
      }
      return result;
    });
    patch(MS.prototype, 'addSourceBuffer', retry);
    if ('changeType' in SB.prototype) patch(SB.prototype, 'changeType', retry);
    w.addEventListener('pagehide', stop, {once:true});
    w.addEventListener('keydown', rememberTile, {passive:true, capture:true});
    w.document.addEventListener('encrypted', protectedMedia, true);
    Object.defineProperty(w, '__shieldWebm', {configurable:true, value:api});
    active = true;
    return true;
  } catch (_) {
    stop();
    return false;
  }
})(window);
