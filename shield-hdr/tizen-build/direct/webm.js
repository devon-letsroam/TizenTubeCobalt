// Clear PQ WebM extension for the verified Cobalt 2.0.3 decoder.
// The activity installs this only after checking both the running HDMI mode and
// the signature-matched GPU worker. The browser still selects tracks and keys.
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
  const sizes = new Map([[3840,2160],[2560,1440],[1920,1080],[1280,720],
    [854,480],[640,360],[426,240],[256,144]]);
  let active = false;

  function generic(type) {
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
    for (const param of params) {
      const m = /^(width|height|framerate|bitrate)\s*=\s*([1-9]\d{0,8}(?:\.\d{1,6})?)$/.exec(param.trim());
      if (!m || m[1] in values || (m[1] !== 'framerate' && m[2].includes('.'))) return;
      values[m[1]] = Number(m[2]);
    }
    const {width, height, framerate, bitrate} = values;
    if ((width || height) && (!width || !height || sizes.get(width) !== height)) return;
    if (framerate > 60 || bitrate > 42000000) return;
    return type.replace(codec, 'vp9');
  }

  function stop() {
    active = false;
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
    const fallback = generic(type);
    if (!fallback) return;
    try {
      if (!clearPage() || (!rejected && nativeSupport.call(MS, type) !== false)) return;
      if (nativeSupport.call(MS, fallback) === true) return fallback;
    } catch (_) { /* Keep the original response on a failed second probe. */ }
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
      // Only the demuxer label changes. The original initialization segment,
      // color metadata and packets reach Cobalt and the checked VP9 decoder.
      const value = Reflect.apply(native, this, [fallback]);
      ++appends;
      return value;
    }
  };
  const api = Object.freeze({stop, get active() { return active; },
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
    w.document.addEventListener('encrypted', protectedMedia, true);
    Object.defineProperty(w, '__shieldWebm', {configurable:true, value:api});
    active = true;
    return true;
  } catch (_) {
    stop();
    return false;
  }
})(window);
