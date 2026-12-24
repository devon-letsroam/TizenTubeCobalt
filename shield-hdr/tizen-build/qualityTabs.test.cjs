const { test } = require('node:test');
const { strict: assert } = require('node:assert');
const { readFileSync } = require('node:fs');
const { runInNewContext } = require('node:vm');
const script = readFileSync(process.env.SCRIPT || require('node:path').join(__dirname, 'qualityTabs.js'),'utf8');

function panel(command) {
  return command.openPopupAction.popup.overlaySectionRenderer.overlay.overlayTwoPanelRenderer
    .actionPanel.overlayPanelRenderer.content.overlayPanelItemListRenderer;
}
function menu(id = 'playback-quality', header = 'Quality', action = 'setVideoQualityCommand') {
  const items = ['Auto','2160p60','1440p60','1080p'].map((text, i) => ({ compactLinkRenderer: {
    title: { runs: [{text}] }, serviceEndpoint: { commandExecutorCommand: {
      commands: [ { [action]: { index: i } } ]
    }}
  }}));
  const overlayPanelRenderer = {
    header: { overlayPanelHeaderRenderer: { title: { simpleText: header } } },
    content: { overlayPanelItemListRenderer: { items, selectedIndex: 1 } }
  };
  return { correlationId: 42, openPopupAction: { uniqueId: id, popup: {
    overlaySectionRenderer: {overlay: {overlayTwoPanelRenderer:{actionPanel:{overlayPanelRenderer}}}}
  }}};
}

// Model the stock popup's own navigation. There is deliberately no DOM available
// to the plugin, so tests also fail if it depends on key or focus hijacking.
function host() {
  let time = 0, focus, rows, back = 0, last;
  const owner = { resolveCommand(cmd, context, extra) {
    assert.equal(this, owner);
    last = { cmd, context, extra, count: arguments.length };
    if (cmd?.openPopupAction?.popup?.overlaySectionRenderer) {
      const data = panel(cmd);
      focus = data.selectedIndex;
      rows = data.items;
    }
    if (cmd?.signalAction?.signal === 'POPUP_BACK') back++;
    return 712;
  }};
  owner.resolveCommand.isPatchedBySubtitleLocalization = true;
  const window = { _yttv: { idle: {}, service: {instance: owner} } };
  const scope = {window, performance: {now: () => time}};
  const install = () => runInNewContext(script,scope);
  install();
  const sync = (...args) => window.__shieldRange.sync(...args);
  const send = (...args) => owner.resolveCommand(...args);
  return { window, owner, install, sync, send, advance:(ms=1250)=>time+=ms,
    get rows(){return rows}, get last(){return last},get focus(){return focus},get back(){return back},
    key(key){
      if(key==='Back')return send({signalAction:{signal:'POPUP_BACK'}});
      if(key==='Up')focus=Math.max(0,focus-1);
      if(key==='Down')focus=Math.min(rows.length-1,focus+1);
      if(key==='OK')return send(rows[focus].compactLinkRenderer.serviceEndpoint);
    }
  };
}

test('keeps native focus and every original endpoint, original cached menu remains unchanged',()=>{
  const h=host(), stock=menu(), src=panel(stock);
  Object.freeze(src.items);Object.freeze(src);
  assert.equal(h.sync(true,false),'');
  assert.equal(h.send(stock,17,'forward'),712);
  assert.equal(h.last.count,3);assert.equal(h.last.context,17);assert.equal(h.last.extra,'forward');
  assert.equal(h.last.cmd.correlationId,42);
  assert.equal(src.items.length,4);assert.equal(src.selectedIndex,1);assert.equal(h.rows.length,6);
  assert.equal(h.focus,1);assert.equal(h.rows[h.focus],src.items[1]);
  src.items.forEach((row,i)=>assert.equal(row,h.rows[i]));
  h.key('Down');h.key('OK');assert.equal(h.last.cmd,src.items[2].compactLinkRenderer.serviceEndpoint);
  assert.equal(h.sync(true,false),'');
  h.key('Back');assert.equal(h.back,1);assert.equal(h.sync(true,false),'');
});

test('native D-pad chooses only one mode and uses native popup back',()=>{
  const h=host();h.sync(true,false);h.send(menu());
  const [hdr,sdr]=h.rows.slice(-2).map(x=>x.compactLinkRenderer);
  assert.equal(hdr.title.simpleText,'HDR');assert.equal(sdr.title.simpleText,'SDR');
  assert.equal(hdr.secondaryIcon.iconType,'RADIO_BUTTON_CHECKED');
  assert.equal(sdr.secondaryIcon.iconType,'RADIO_BUTTON_UNCHECKED');
  assert.equal(sdr.subtitle.simpleText,'Playing now');assert.notEqual(hdr.subtitle.simpleText,'Playing now');
  h.key('Down');h.key('Down');h.key('Down');h.key('Down');assert.equal(h.focus,5);assert.equal(h.key('OK'),712);
  assert.equal(h.back,1);assert.equal(h.sync(true,false),'SDR');assert.equal(h.sync(false,false),'');
  h.send(menu());assert.equal(h.rows[5].compactLinkRenderer.secondaryIcon.iconType,'RADIO_BUTTON_CHECKED');
  h.key('Down');h.key('Down');h.key('Down');h.key('OK');assert.equal(h.back,2);
  assert.equal(h.sync(false,false),'HDR');assert.equal(h.sync(true,true),'');
  h.send(menu());assert.equal(h.rows[4].compactLinkRenderer.subtitle.simpleText,'Playing now');
});

test('no command interception on settings, captions, speeds, malformed or unrelated menus',()=>{
  const h=host();h.sync(true,false);
  const invalid=menu();panel(invalid).items={};
  for(const command of [menu('playback-settings'),menu('tt-preferred-video-quality'),
       menu('CLIENT_OVERLAY_TYPE_CAPTIONS_LANGUAGE'),menu('playback-speed'),menu('custom','Audio','selectAudioCommand'),
       invalid,{},null,{openPopupAction:{uniqueId:'other'}},{signalAction:{signal:'POPUP_BACK',shieldRange:'last'}}]){
    h.send(command);assert.equal(h.last.cmd,command);
  }
  assert.equal(h.sync(true,false),'');
});

test('localized quality via service action or ID, and English header fallback',()=>{
  for(const spec of [['CLIENT_OVERLAY_TYPE_VIDEO_QUALITY','Qualität','unknown'],
                     ['native','Qualité','selectVideoQualityCommand'],['native','Quality','unknown']]){
    const h=host();h.sync(false,null);
    const item=menu(...spec);delete panel(item).selectedIndex;
    h.send(item);assert.equal(h.rows.length,6);assert.equal(h.focus,undefined);
    assert.ok(!h.rows.slice(-2).some(x=>x.compactLinkRenderer.subtitle.simpleText==='Playing now'));
  }
});

test('late resolver and TizenTube rewrapping are idempotent and preserve wrapper properties',()=>{
  const h=host(), orig=h.window._yttv;delete h.window._yttv;h.sync(true,false);
  h.window._yttv={};h.sync(true,false);
  h.window._yttv.service=orig.service;h.advance();h.sync(true,false);h.install();h.sync(true,false);
  const a=h.owner.resolveCommand;
  assert.equal(a.isPatchedBySubtitleLocalization,true);
  h.owner.resolveCommand=function(...args){return a.apply(this,args)};
  h.advance();h.sync(true,false);h.send(menu());assert.equal(h.rows.length,6);
  h.send(h.last.cmd);assert.equal(h.rows.length,6);
  h.key('Down');h.key('Down');h.key('Down');h.key('Down');h.key('OK');
  assert.equal(h.sync(true,false),'SDR');assert.equal(h.sync(false,false),'');
});

function playback() {
  const cmd=menu('playback-settings','Settings');
  const data=panel(cmd);
  data.items=['Quality','Captions','Speed'].map((title,i)=>({compactLinkRenderer:{
    title:{simpleText:title},icon:{iconType:['VIDEO_QUALITY','CC','SPEEDOMETER'][i]},
    serviceEndpoint:{stock:i}
  }}));
  return cmd;
}
function title(cmd) {
  return cmd.openPopupAction.popup.overlaySectionRenderer.overlay.overlayTwoPanelRenderer
    .actionPanel.overlayPanelRenderer.header.overlayPanelHeaderRenderer;
}
test('settings opens a native range picker and Back discards without changing playback',()=>{
  const h=host(),stock=playback(),old=panel(stock);
  Object.freeze(old.items);Object.freeze(old);
  h.sync(true,false);h.send(stock);
  assert.equal(h.rows.length,4);
  assert.equal(h.focus,1);assert.equal(h.rows[1],old.items[1]);assert.equal(h.rows[2],old.items[2]);
  assert.equal(h.rows[3].compactLinkRenderer.title.simpleText,'HDR / SDR');
  assert.equal(h.rows[3].compactLinkRenderer.subtitle.simpleText,'HDR preferred · Playing SDR');
  assert.equal(old.items.length,3);
  h.send(h.last.cmd);assert.equal(h.rows.length,4);
  h.key('Down');h.key('Down');h.key('OK');
  assert.equal(h.rows.length,2);assert.equal(h.focus,0);
  assert.equal(title(h.last.cmd).title.simpleText,'HDR / SDR');
  assert.equal(title(h.last.cmd).subtitle.simpleText,'HDR preferred · Playing SDR');
  const overlay=h.last.cmd.openPopupAction.popup.overlaySectionRenderer;
  h.send(overlay.overlay.overlayTwoPanelRenderer.backButton.buttonRenderer.command);
  h.send(overlay.dismissalCommand);
  assert.equal(h.back,2);assert.equal(h.sync(true,false),'');
});
test('range picker refreshes cached state and uses stock Up, Down, OK and Back',()=>{
  const h=host();h.sync(true,true);h.send(playback());
  const picker=h.rows[3].compactLinkRenderer.serviceEndpoint;
  h.send(picker);assert.equal(title(h.last.cmd).subtitle.simpleText,'Playing HDR');
  h.key('Down');h.key('OK');
  assert.equal(h.back,1);assert.equal(h.sync(true,true),'SDR');
  h.sync(false,false);h.send(picker);assert.equal(h.focus,1);
  assert.equal(title(h.last.cmd).subtitle.simpleText,'Playing SDR');
  assert.equal(h.rows[1].compactLinkRenderer.secondaryIcon.iconType,'RADIO_BUTTON_CHECKED');
  h.key('Up');h.key('OK');assert.equal(h.sync(false,false),'HDR');
  assert.equal(h.back,2);
});
test('keep existing headers, support translated settings and do not touch unknown settings',()=>{
  const h=host();h.sync(true,null);
  const quality=menu(),orig=title(quality);
  orig.subtitle={simpleText:'Original'};h.send(quality);
  assert.equal(title(h.last.cmd),orig);assert.equal(h.rows.length,6);
  const settings=playback();
  const link=panel(settings).items[0].compactLinkRenderer;
  link.title.simpleText='Calidad';link.icon.iconType='ALT_QUALITY';
  h.send(settings);assert.equal(h.focus,1);
  assert.equal(h.rows[3].compactLinkRenderer.subtitle.simpleText,'HDR preferred');
  panel(settings).items.pop();h.send(settings);assert.equal(h.last.cmd,settings);
});
test('Quality shows output separately and preserves rich headers untouched',()=>{
  const h=host();h.sync(true,false);
  const orig=menu();h.send(orig);
  assert.equal(title(h.last.cmd).subtitle.simpleText,'HDR preferred · Playing SDR');
  assert.equal(title(orig).subtitle,undefined);
  for(const extra of [{style:'CUSTOM'},{tabs:[]},{buttons:[]},{image:{}}]){
    const stock=menu();Object.assign(title(stock),extra);h.send(stock);
    assert.equal(title(h.last.cmd),title(stock));
    assert.equal(h.rows.length,6);
  }
});

test('TizenTube can insert its own buttons after the picker without moving stock focus',()=>{
  const h=host(),base=h.owner.resolveCommand, stock=playback(), original=panel(stock).items[1];
  // TizenTube's own resolver mutates the item array in place before display.
  h.owner.resolveCommand=function(cmd,...args){
    if(cmd.openPopupAction?.uniqueId==='playback-settings'){
      const items=panel(cmd).items;
      items.splice(2,0,{mini:true});
      items.splice(3,0,{share:true});
      items.splice(3,0,{off:true});
    }
    return base.call(this,cmd,...args);
  };
  h.sync(true,true);h.send(stock);
  assert.equal(h.rows[h.focus],original);
  assert.equal(h.rows.length,7);assert.equal(panel(stock).items.length,3);
  const cached=h.last.cmd;
  h.sync(false,false);h.send(cached);
  assert.equal(h.rows.length,7);assert.equal(h.rows[h.focus],original);
  assert.equal(h.rows[6].compactLinkRenderer.subtitle.simpleText,'Playing SDR');
});

test('reopening a decorated Quality command updates preference and active output together',()=>{
  const h=host();h.sync(true,true);h.send(menu());
  const cached=h.last.cmd;
  h.sync(false,false);h.send(cached);
  assert.equal(h.rows.length,6);assert.equal(h.focus,1);
  assert.equal(title(h.last.cmd).subtitle.simpleText,'Playing SDR');
  assert.equal(h.rows[5].compactLinkRenderer.secondaryIcon.iconType,'RADIO_BUTTON_CHECKED');
  assert.equal(h.rows[5].compactLinkRenderer.subtitle.simpleText,'Playing now');
  assert.notEqual(h.rows[4].compactLinkRenderer.subtitle.simpleText,'Playing now');
});

test('replacing a resolver instance in the same YouTube table restores the picker',()=>{
  const h=host(), fresh=host();h.sync(true,true);
  h.window._yttv.service.instance=fresh.owner;
  h.advance();h.sync(false,false);fresh.send(menu());
  assert.equal(fresh.rows.length,6);
  assert.equal(fresh.rows[5].compactLinkRenderer.subtitle.simpleText,'Playing now');
  fresh.key('Down');fresh.key('Down');fresh.key('Down');fresh.key('OK');
  assert.equal(h.sync(false,false),'HDR');
});

test('slow Java callbacks cannot revert a selection; acknowledged changes stop retrying',()=>{
  const h=host();h.sync(true,true);h.send(playback());
  h.key('Down');h.key('Down');h.key('OK');h.key('Down');h.key('OK');
  assert.equal(h.sync(true,true),'SDR');
  // A second poll can already be queued with the previous host preference.
  assert.equal(h.sync(true,true),'');
  h.send(playback());
  assert.equal(h.rows[3].compactLinkRenderer.subtitle.simpleText,'SDR preferred · Playing HDR');
  h.advance();assert.equal(h.sync(true,true),'SDR'); // callback missed on stop
  assert.equal(h.sync(false,false),'');h.advance();assert.equal(h.sync(false,false),'');
  h.send(playback());
  assert.equal(h.rows[3].compactLinkRenderer.subtitle.simpleText,'Playing SDR');
});

test('reselecting HDR after an SDR fallback sends exactly one retry',()=>{
  const h=host();h.sync(true,false);h.send(playback());
  h.key('Down');h.key('Down');h.key('OK');h.key('OK');
  assert.equal(h.sync(true,false),'HDR');
  assert.equal(h.sync(true,false),'');
  assert.equal(h.sync(true,true),'');
});

test('sign-in status and actual playback refresh on the same cached quality menu',()=>{
  const h=host(), cached=menu();
  h.sync(true,false,true);h.send(cached);
  assert.equal(h.rows[4].compactLinkRenderer.subtitle.simpleText,'YouTube requires sign-in');
  assert.equal(h.rows[5].compactLinkRenderer.subtitle.simpleText,'Playing now');
  h.sync(true,false,false);h.send(cached);
  assert.equal(h.rows[4].compactLinkRenderer.subtitle.simpleText,'When available');
  h.sync(true,true,true);h.send(cached);
  assert.equal(h.rows[4].compactLinkRenderer.subtitle.simpleText,'Playing now');
  h.sync(false,false,true);h.send(cached);
  assert.equal(h.rows[4].compactLinkRenderer.subtitle.simpleText,'When available');
});

test('source size is bound to the active picture and never follows a stale Quality command',()=>{
  const h=host(),cmd=menu();
  for(const [playing,source,detail] of [
    [true,'2160p60 HDR10 test','Playing now · 2160p60'],
    [false,'2160p60 HDR10 test','When available'],
    [true,'1440p60 HDR10','Playing now · 1440p60'],
    [true,'1080p HDR10','Playing now · 1080p'],
    [true,'2160p600 HDR','Playing now'],
    [null,'1440p60 HDR10','When available']]){
    h.sync(true,playing,false,false,source);h.send(cmd);
    assert.equal(h.rows[4].compactLinkRenderer.subtitle.simpleText,detail);
    assert.equal(h.focus,1);
  }
});
test('native codec shows its startup and deferred SDR preference in the same picker',()=>{
  const h=host(),cmd=menu();
  h.sync(true,null,false,true);h.send(cmd);
  assert.equal(h.rows[4].compactLinkRenderer.subtitle.simpleText,'Starting HDR');
  assert.equal(h.rows[5].compactLinkRenderer.subtitle.simpleText,'Applies to the next video');
  h.key('Down');h.key('Down');h.key('Down');h.key('Down');h.key('OK');
  assert.equal(h.sync(true,true,false,true),'SDR');
  h.sync(false,true,false,true);h.send(cmd);
  assert.equal(h.rows[4].compactLinkRenderer.subtitle.simpleText,'Playing now');
  assert.equal(h.rows[5].compactLinkRenderer.secondaryIcon.iconType,'RADIO_BUTTON_CHECKED');
  h.sync(false,false,false,false);h.send(cmd);
  assert.equal(h.rows[5].compactLinkRenderer.subtitle.simpleText,'Playing now');
});

test('HDR choices never shift any native Quality row or a cached focus index',()=>{
  for(let index=0;index<4;index++){
    const h=host(),cmd=menu(),original=panel(cmd);
    original.selectedIndex=index;
    h.sync(true,true,false,false,'2160p60 HDR10');
    h.send(cmd);
    assert.equal(title(h.last.cmd).subtitle.simpleText,'Playing 2160p60 HDR');
    for(let i=0;i<10;i++){
      assert.equal(h.focus,index);
      assert.equal(h.rows.length,6);
      original.items.forEach((item,i)=>assert.equal(item,h.rows[i]));
      h.send(h.last.cmd);
    }
    h.key('OK');
    assert.equal(h.last.cmd,original.items[index].compactLinkRenderer.serviceEndpoint);
  }
});
test('Quality subtitle describes the confirmed source only and keeps the same command',()=>{
  const h=host(),cmd=playback(),stock=panel(cmd);
  stock.selectedIndex=0;
  const old=stock.items[0].compactLinkRenderer;
  old.subtitle={simpleText:'Auto',tracking:123};
  h.sync(true,true,false,false,'2160p60 HDR10');h.send(cmd);
  const cached=h.last.cmd,link=h.rows[0].compactLinkRenderer;
  assert.equal(link.subtitle.simpleText,'2160p60 HDR');
  assert.equal(link.subtitle.tracking,123);
  assert.equal(old.subtitle.simpleText,'Auto');
  assert.equal(h.focus,0);h.key('OK');assert.equal(h.last.cmd,old.serviceEndpoint);
  h.sync(false,false);h.send(cached);
  assert.equal(h.rows[0],stock.items[0]);assert.equal(h.focus,0);
  old.subtitle={runs:[{text:'Original'}]};
  h.sync(true,true,false,false,'1440p60 HDR10');h.send(cmd);
  assert.equal(h.rows[0],stock.items[0]);
});
test('leaving an HDR watch page restores the exact stock resolver and pending keys cannot leak',()=>{
  const h=host(),orig=h.owner.resolveCommand;
  h.window.location={href:'https://www.youtube.com/tv#/watch?v=abcdefghijk'};
  h.sync(true,true,false,false,'2160p60 HDR10','abcdefghijk');
  h.send(menu());assert.equal(h.rows.length,6);
  const prev=h.window.__shieldRange;
  h.send(h.rows[5].compactLinkRenderer.serviceEndpoint);
  prev.detach();
  assert.equal(h.owner.resolveCommand,orig);
  assert.equal(h.window.__shieldRange,undefined);
  const stock=playback();h.send(stock);assert.equal(h.last.cmd,stock);
  h.install();assert.equal(h.sync(true,true),'');
});
test('navigation beats a delayed host reply and never replaces another extension',()=>{
  const h=host(),stock=menu();
  h.window.location={href:'https://www.youtube.com/tv#/watch?v=abcdefghijk'};
  h.sync(true,true,false,false,'2160p60 HDR10','abcdefghijk');
  const old=h.owner.resolveCommand;
  const later=function(...args){return old.apply(this,args)};
  h.owner.resolveCommand=later;
  h.window.location.href='https://www.youtube.com/tv#/watch?v=lmnopqrstuv';
  h.send(stock);assert.equal(h.last.cmd,stock);
  h.window.__shieldRange.detach();
  assert.equal(h.owner.resolveCommand,later);
  h.send(stock);assert.equal(h.last.cmd,stock);
});

test('native HDR labels only the active picture and a checked quality without changing focus',()=>{
  const h=host(),cmd=menu(),original=panel(cmd),settings=playback();
  const picked=original.items[2].compactLinkRenderer;
  picked.secondaryIcon={iconType:'RADIO_BUTTON_CHECKED'};
  panel(settings).items[0].compactLinkRenderer.subtitle={simpleText:'Auto (1440p60)'};
  h.sync(true,null,false,true);h.send(cmd);
  assert.equal(h.rows[2],original.items[2]);
  h.sync(true,true,false,true);h.send(cmd);
  const cached=h.last.cmd,active=h.rows[2].compactLinkRenderer;
  assert.equal(active.title.runs.map(x=>x.text).join(''),'1440p60 HDR');
  assert.equal(h.focus,1);assert.equal(h.rows[1],original.items[1]);
  assert.equal(active.serviceEndpoint,picked.serviceEndpoint);
  h.send(settings);
  assert.equal(h.rows[0].compactLinkRenderer.subtitle.simpleText,'Auto (1440p60) HDR');
  h.sync(true,false,false,true);h.send(cached);
  assert.equal(h.rows[2],original.items[2]);
  picked.title={simpleText:'1440p60 HDR'};
  h.sync(true,true,false,true);h.send(cmd);
  assert.equal(h.rows[2],original.items[2]);
});


const toast = () => ({openPopupAction:{popupType:'TOAST',popup:{
  overlayToastRenderer:{title:{simpleText:'SponsorBlock'}}
}}});
function hdrWatch() {
  const h=host();
  h.window.location={href:'https://www.youtube.com/tv#/watch?v=abcdefghijk'};
  h.sync(true,true,false,true,'','abcdefghijk');
  return h;
}

test('automatic toasts reveal native HDR controls without consuming or changing the command',()=>{
  const h=hdrWatch(), visible=h.window.__shieldRange.popupVisible, cmd=toast();
  assert.equal(visible(),false);
  assert.equal(h.send(cmd,17,'untouched'),712);
  assert.equal(h.last.cmd,cmd);assert.equal(h.last.context,17);assert.equal(h.last.extra,'untouched');
  assert.equal(visible(),true);
  h.advance(2000);
  h.sync(true,true,false,true,'','abcdefghijk');
  assert.equal(visible(),true);
  h.send(toast());
  h.advance(2499);assert.equal(visible(),true);
  h.advance(1);assert.equal(visible(),false);
});

test('modal hold ends on native Back or timeout without dismissing an independent toast',()=>{
  const h=hdrWatch(), visible=h.window.__shieldRange.popupVisible, cmd=menu();
  cmd.openPopupAction.popupType='MODAL';
  h.send(cmd);assert.equal(visible(),true);
  h.key('Back');assert.equal(visible(),false);
  h.send(cmd);h.advance(700);assert.equal(visible(),false);
  h.send(toast());h.send(cmd);h.key('Back');assert.equal(visible(),true);
  h.advance(2500);assert.equal(visible(),false);
});

test('popup holds cannot cross navigation, a detached resolver, or a change to ordinary playback',()=>{
  const h=hdrWatch(), api=h.window.__shieldRange;
  h.send(toast());assert.equal(api.popupVisible(),true);
  h.window.location.href='https://www.youtube.com/tv#/watch?v=lmnopqrstuv';
  assert.equal(api.popupVisible(),false);
  h.window.location.href='https://www.youtube.com/tv#/watch?v=abcdefghijk';
  assert.equal(api.popupVisible(),false);
  for(const flags of [[true,false,true],[true,null,true],[true,true,false],[false,true,true]]){
    h.send(toast());assert.equal(api.popupVisible(),true);
    h.sync(flags[0],flags[1],false,flags[2],'','abcdefghijk');
    assert.equal(api.popupVisible(),false);
    h.send(toast());
    h.sync(true,true,false,true,'','abcdefghijk');
    assert.equal(api.popupVisible(),false);
  }
  h.send(toast());
  h.window.location.href='https://www.youtube.com/tv#/watch?v=lmnopqrstuv';
  h.sync(true,true,false,true,'','lmnopqrstuv');
  assert.equal(api.popupVisible(),false);
  h.send(toast());assert.equal(api.popupVisible(),true);
  api.detach();assert.equal(api.popupVisible(),false);
});

test('unknown popups and unavailable watch context create no hold',()=>{
  const h=hdrWatch(), api=h.window.__shieldRange;
  for (const cmd of [{}, {openPopupAction:{popupType:'TOAST'}},
      {openPopupAction:{popupType:'UNKNOWN',popup:{overlayToastRenderer:{}}}}]) {
    h.send(cmd);assert.equal(h.last.cmd,cmd);assert.equal(api.popupVisible(),false);
  }
  h.send(toast());delete h.window.location;
  assert.equal(api.popupVisible(),false);
  const other=host();other.sync(true,true,false,true);other.send(toast());
  assert.equal(other.window.__shieldRange.popupVisible(),false);
});

test('Navigation restores the original stock command even when a decorated popup was cached',()=>{
  for(const original of [menu(),playback()]) {
    const h=hdrWatch();
    h.send(original);
    const cached=h.last.cmd;
    assert.notEqual(cached,original);
    h.window.location.href='https://www.youtube.com/tv#/shorts/lmnopqrstuv';
    h.send(cached);
    assert.equal(h.last.cmd,original);
    assert.equal(h.last.cmd.correlationId,original.correlationId);
    assert.equal(h.window.__shieldRange.popupVisible(),false);
  }
});
