// The host loads this only for a supported HDR track and detaches on exit.
// Preference and the actual picture are separate.
// Use the same popup renderer as TizenTube. The TV owns all keys and focus.
(() => {
  if (window.__shieldRange) return;
  const path = ['openPopupAction', 'popup', 'overlaySectionRenderer', 'overlay',
    'overlayTwoPanelRenderer', 'actionPanel', 'overlayPanelRenderer', 'content',
    'overlayPanelItemListRenderer'];
  let blocked = false, nativeCodec = false, sourceSize = '';
  let preferred = 'HDR', playing = '', pending = '', owner, slot, wrapper, registry, retry = 0;
  // Rebuild cached popups from their original commands. This also prevents
  // TizenTube from splicing its own playback shortcuts into the same copy twice.
  const originals = new WeakMap();
  let requested = '', retryChoiceAt = 0, previous, watch = '';
  let toastUntil = 0, modalUntil = 0;
  const watchId = () =>
    window.location?.href?.match(/(?:[?&]v=|[/]shorts[/])([a-zA-Z0-9_-]{11})(?=[&#?/]|$)/)?.[1];
  const nativeHdr = () => watch && nativeCodec && playing === 'HDR' && preferred === 'HDR';

  // TizenTube can open a SponsorBlock toast without a remote event or a
  // change to the watch controller. Only bridge the opening interval. The
  // normal UI and transparency checks decide when video can return on top.
  function notePopup(action) {
    if (!nativeHdr()) return;
    if (action.popupType === 'TOAST' && action.popup?.overlayToastRenderer)
      toastUntil = performance.now() + 2500;
    if (action.popupType === 'MODAL' && action.popup?.overlaySectionRenderer)
      modalUntil = performance.now() + 700;
  }
  function popupVisible() {
    if (!toastUntil && !modalUntil) return false;
    try {
      if (nativeHdr() && watchId() === watch && performance.now() < Math.max(toastUntil, modalUntil))
        return true;
    } catch (_) { /* The document or its clock is no longer available. */ }
    toastUntil = modalUntil = 0;
    return false;
  }

  const text = label => label?.simpleText || label?.content || label?.runs?.map(run => run.text).join('') || '';
  const selected = endpoint => {
    const a = endpoint?.signalAction;
    return a?.signal === 'POPUP_BACK' && (a.shieldRange === 'HDR' || a.shieldRange === 'SDR')
      ? a.shieldRange : '';
  };
  function choice(mode) {
    const active = playing === mode, checked = preferred === mode;
    const current = mode === 'HDR' && sourceSize ? 'Playing now · ' + sourceSize : 'Playing now';
    const detail = active ? current : mode === 'SDR'
      ? (nativeCodec ? 'Applies to the next video' : 'Standard dynamic range')
      : nativeCodec ? 'Starting HDR' : blocked ? 'YouTube requires sign-in' : 'When available';
    return { compactLinkRenderer: {
      title: { simpleText: mode },
      subtitle: { simpleText: detail },
      secondaryIcon: { iconType: checked ? 'RADIO_BUTTON_CHECKED' : 'RADIO_BUTTON_UNCHECKED' },
      serviceEndpoint: { signalAction: { signal: 'POPUP_BACK', shieldRange: mode } }
    }};
  }
  const rangeId = 'shield-range';
  const status = () => !playing ? preferred + ' preferred'
    : playing === preferred ? 'Playing ' + (sourceSize ? sourceSize + ' ' : '') + playing
    : preferred + ' preferred · Playing ' + playing;
  const back = () => ({ signalAction: { signal: 'POPUP_BACK' } });
  // This is the same two-panel modal used by TizenTube's settings. Opening
  // the command again refreshes the state even when the parent was cached.
  function rangePanel() {
    const header = { overlayPanelHeaderRenderer: {
      title: { simpleText: 'HDR / SDR' }, subtitle: { simpleText: status() }
    }};
    const content = { overlayPanelItemListRenderer: {
      items: [choice('HDR'), choice('SDR')], selectedIndex: preferred === 'HDR' ? 0 : 1
    }};
    const overlayTwoPanelRenderer = {
      actionPanel: { overlayPanelRenderer: { header, content } },
      backButton: { buttonRenderer: {
        accessibilityData: { accessibilityData: { label: 'Back' } }, command: back()
      }}
    };
    return { openPopupAction: { uniqueId: rangeId, popupType: 'MODAL', popup: {
      overlaySectionRenderer: { overlay: { overlayTwoPanelRenderer }, dismissalCommand: back() }
    }}};
  }
  function hdrLabel(original) {
    if (!nativeCodec || playing !== 'HDR' || /\bHDR(?:10)?\b/i.test(text(original))) return original;
    if (!original || typeof original.simpleText === 'string') {
      return { ...original, simpleText: (text(original).trim() + ' HDR').trim() };
    }
    if (Array.isArray(original.runs)) return { ...original, runs: [...original.runs, {text:' HDR'}] };
    return original;
  }
  function settings(items, node) {
    const links = items.map(item => item?.compactLinkRenderer);
    if (links.some(link => link?.serviceEndpoint?.openPopupAction?.uniqueId === rangeId)) return node;
    const quality = links.findIndex(link => link?.icon?.iconType === 'VIDEO_QUALITY' ||
        /^(?:video )?quality$/i.test(text(link?.title).trim()));
    // The speed icon is a second stable marker for translated TV menus.
    if (quality < 0 && !links.some(link =>
        ['SPEEDOMETER', 'SLOW_MOTION_VIDEO'].includes(link?.icon?.iconType))) return node;
    // Leave every stock row at its original position. Show the encoded
    // size only on the active picture and preserve complex localized labels.
    const rows = items.slice();
    const link = links[quality];
    if (sourceSize && link && (!link.subtitle || typeof link.subtitle.simpleText === 'string')) {
      rows[quality] = { ...items[quality], compactLinkRenderer: { ...link,
        subtitle: { ...link.subtitle, simpleText: sourceSize + ' HDR' } } };
    }
    if (nativeCodec && playing === 'HDR' && link) {
      const subtitle = hdrLabel(link.subtitle);
      if (subtitle !== link.subtitle) rows[quality] = { ...items[quality],
        compactLinkRenderer: { ...link, subtitle } };
    }
    const row = { compactLinkRenderer: {
      title: { simpleText: 'HDR / SDR' }, subtitle: { simpleText: status() },
      icon: { iconType: 'VIDEO_QUALITY' }, secondaryIcon: { iconType: 'CHEVRON_RIGHT' },
      serviceEndpoint: rangePanel()
    }};
    const next = { ...node, items: [...rows, row] };
    const i = node.selectedIndex;
    if (Number.isInteger(i) && i >= 0 && i < items.length) {
      // The TizenTube resolver may still splice its shortcuts into this list.
      // Resolve the focused row by identity when the native renderer reads it.
      let current = rows[i], fallback = i;
      Object.defineProperty(next, 'selectedIndex', {
        configurable: true, enumerable: true,
        get() {
          const index = this.items.indexOf(current);
          return index >= 0 ? index : fallback;
        },
        set(value) { fallback = value; current = this.items[value]; }
      });
    }
    return next;
  }
  function decorate(command) {
    const popup = command?.openPopupAction;
    if (!popup) return command;
    const id = popup.uniqueId || '';
    if (id === rangeId) return rangePanel();
    if (/^tt-|caption|subtitle|speed/i.test(id)) return command;
    let node = command;
    const parents = [];
    for (const key of path) {
      parents.push(node);
      node = node[key];
      if (!node) return command;
    }
    const items = node.items;
    if (!Array.isArray(items) || !items.length || items.some(item =>
        selected(item?.compactLinkRenderer?.serviceEndpoint))) return command;
    const rebuild = value => {
      for (let j = path.length - 1; j >= 0; j--) value = { ...parents[j], [path[j]]: value };
      return value;
    };
    if (id === 'playback-settings') {
      const next = settings(items, node);
      return next === node ? command : rebuild(next);
    }
    const panelIndex = path.length - 2;
    const panel = parents[panelIndex];
    const h = panel.header?.overlayPanelHeaderRenderer;
    const header = text(h?.title);
    const resolution = /(?:^|\s)(?:144|240|360|480|720|1080|1440|2160|4320)p(?:24|25|30|48|50|60)?(?:\s|$)/i;
    const hasSize = items.some(item => resolution.test(text(item?.compactLinkRenderer?.title)));
    const hasQualityAction = items.some(item => {
      const ep = item?.compactLinkRenderer?.serviceEndpoint;
      return [ep, ...(ep?.commandExecutorCommand?.commands || [])].some(c =>
        c && Object.keys(c).some(k => /^(?:select|set)(?:video|playback)?quality(?:command|endpoint)$/i.test(k)));
    });
    if (!hasQualityAction && !(hasSize && (/quality/i.test(id) || /^\s*(?:video )?quality\s*$/i.test(header)))) return command;
    // Copy only the popup path. Preserve each stock item, tracking field and endpoint.
    // Focus can move to any row. Only the checked entry represents actual playback.
    const choices = nativeCodec && playing === 'HDR' ? items.map(item => {
      const link = item?.compactLinkRenderer;
      if (!link?.title || !(link.secondaryIcon?.iconType === 'RADIO_BUTTON_CHECKED' ||
          link.secondaryIcon?.iconType === 'CHECK' || link.selected === true)) return item;
      const title = hdrLabel(link.title);
      return title === link.title ? item : { ...item, compactLinkRenderer: { ...link, title } };
    }) : items;
    node = { ...node, items: [...choices, choice('HDR'), choice('SDR')] };
    if (header && !h.subtitle && !h.image && !h.style && !h.tabs && !h.buttons) {
      parents[panelIndex] = { ...panel, header: { ...panel.header, overlayPanelHeaderRenderer:
        { ...h, subtitle: { simpleText: status() } } } };
    }
    return rebuild(node);
  }
  function unhook() {
    toastUntil = modalUntil = 0;
    // Never overwrite a downstream extension that wrapped us after installation.
    if (owner && wrapper && owner.resolveCommand === wrapper) owner.resolveCommand = previous;
    owner = wrapper = previous = null;
    retry = 0;
  }
  function attach() {
    const table = window._yttv;
    if (!table || (registry === table && wrapper &&
        table[slot]?.instance === owner && owner.resolveCommand === wrapper)) return;
    if (registry !== table || (owner && table[slot]?.instance !== owner)) {
      unhook();
      registry = table;
    }
    if (performance.now() < retry) return;
    retry = performance.now() + 1000;
    for (const key in table) {
      const target = table[key]?.instance;
      const base = target?.resolveCommand;
      if (typeof base !== 'function') continue;
      const next = function(command) {
        // Another plugin can wrap this function and trigger reattachment.
        // Only the newest wrapper should rebuild or consume a command.
        if (wrapper !== next) return base.apply(this, arguments);
        try {
          const mode = selected(command);
          if (command?.signalAction?.signal === 'POPUP_BACK') modalUntil = 0;
          if ((mode || command?.openPopupAction) && watch && watchId() !== watch) {
            // A cached popup can still carry the previous picture's HDR label.
            if (originals.has(command)) arguments[0] = originals.get(command);
            unhook();
          } else if (mode) {
            preferred = pending = mode;
            if (mode === 'SDR') toastUntil = 0;
          } else if (command?.openPopupAction) {
            notePopup(command.openPopupAction);
            const source = originals.get(command) || command;
            const result = decorate(source);
            if (result !== source) originals.set(result, source);
            arguments[0] = result;
          }
        } catch (_) { /* A changed menu schema leaves the original command intact. */ }
        return base.apply(this, arguments);
      };
      Object.assign(next, base);
      target.resolveCommand = next;
      previous = base;
      owner = target;
      slot = key;
      wrapper = next;
      break;
    }
  }
  window.__shieldRange = {
    popupVisible,
    detach() {
      unhook();
      requested = pending = watch = '';
      registry = null;
      delete window.__shieldRange;
      delete window.__shieldRangeNext;
    },
    sync(preferHdr, playingHdr, loginRequired, direct, source, id) {
      if (watch !== id || !preferHdr || playingHdr !== true || direct !== true) toastUntil = modalUntil = 0;
      watch = id || '';
      // A second WebContents poll can already be queued with the previous
      // preference. Hold the choice until the host acknowledges it. Retry a
      // missed callback after a pause, never an acknowledged or same-mode tap.
      const confirmed = preferHdr ? 'HDR' : 'SDR';
      if (pending) requested = pending;
      if (requested === confirmed) requested = '';
      if (requested && (pending || performance.now() >= retryChoiceAt)) {
        pending = requested;
        retryChoiceAt = performance.now() + 1000;
      }
      const result = pending;
      pending = '';
      preferred = requested || confirmed;
      nativeCodec = direct === true;
      blocked = !nativeCodec && preferred === 'HDR' && !playingHdr && loginRequired === true;
      // Show the track's encoded size and rate only with a confirmed picture.
      // The native codec has its own Quality list and can switch tracks.
      sourceSize = !nativeCodec && playingHdr && typeof source === 'string'
        ? (/^(?:720|1080|1440|2160)p(?:24|25|30|48|50|60)?\b/.exec(source)?.[0] || '') : '';
      playing = playingHdr == null ? '' : playingHdr ? 'HDR' : 'SDR';
      try { attach(); } catch (_) { /* Unsupported app revisions keep their stock menu. */ }
      return result;
    }
  };
})();
