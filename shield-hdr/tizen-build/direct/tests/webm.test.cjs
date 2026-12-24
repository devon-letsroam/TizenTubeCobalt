'use strict';
const {test} = require('node:test');
const assert = require('node:assert/strict');
const path = require('node:path');
const {readFileSync} = require('node:fs');
const vm = require('node:vm');
const js = new vm.Script(readFileSync(path.join(__dirname,'../webm.js'),'utf8'));
const codec = 'vp09.02.51.10.01.09.16.09.00';
const type = 'video/webm; codecs="' + codec + '"';
const generic = 'video/webm; codecs="vp9"';

function fixture(accept = t => t === generic) {
  const calls = [], events = new Map(), videos = [];
  const reject = new DOMException('native', 'NotSupportedError');
  const observe = (key, receiver, args) => {
    calls.push({key,receiver,args:Array.from(args)});
    return accept(args[0],key);
  };
  class SourceBuffer {
    changeType(t) {
      if (!(this instanceof SourceBuffer)) throw new TypeError();
      if (!observe('change',this,arguments)) throw reject;
      this.type = t;
    }
    appendBuffer(bytes) { this.bytes = bytes; }
  }
  class MediaSource {
    static isTypeSupported(t) { return observe('probe',this,arguments); }
    addSourceBuffer(t) {
      if (!(this instanceof MediaSource)) throw new TypeError();
      if (!observe('add',this,arguments)) throw reject;
      const out = new SourceBuffer();
      out.type = t;
      return out;
    }
  }
  const handlers = {
    addEventListener(k,f){ events.set(k,f); },
    removeEventListener(k,f){ if (events.get(k) === f) events.delete(k); }
  };
  const w = {MediaSource, SourceBuffer, ...handlers,
    location:{origin:'https://www.youtube.com',pathname:'/tv'},
    document:{...handlers,querySelectorAll(q){assert.equal(q,'video');return videos;}}};
  w.top = w;
  for (const key of ['fetch','XMLHttpRequest','navigator','MediaKeys','HTMLMediaElement','setInterval','setTimeout'])
    Object.defineProperty(w,key,{configurable:true,get(){throw new Error('Unexpected access '+key)}});
  const saved = () => [MediaSource.isTypeSupported, MediaSource.prototype.addSourceBuffer,
    SourceBuffer.prototype.changeType, SourceBuffer.prototype.appendBuffer];
  const start = () => js.runInNewContext({window:w});
  return {w, start, MS:MediaSource, SB:SourceBuffer, reject, calls, events, videos, saved, native:saved()};
}

test('Only the top-level TV page installs the optional extension', () => {
  for (const alter of [s=>s.w.top={}, s=>s.w.location.pathname='/signin',
      s=>s.w.location.origin='http://www.youtube.com',s=>s.w.location.origin='https://www.youtube.com.invalid',
      s=>s.videos.push({mediaKeys:{}}),s=>s.videos.push({webkitKeys:{}})]) {
    const s = fixture();
    alter(s);
    assert.equal(s.start(),false);
    assert.deepEqual(s.saved(),s.native);
  }
});

test('The ordinary WebM demuxer receives the exact original segment and packet objects', () => {
  const {start,MS,SB,native,calls} = fixture();
  assert.equal(start(),true);
  assert.equal(MS.isTypeSupported(type),true);
  const media = new MS(), buffer = media.addSourceBuffer(type);
  const data = new Uint8Array([0x92,0x49,0x83,0x42,0x50,0x77,0xf8,0x43,0x7b]);
  buffer.appendBuffer(data);
  assert.equal(buffer.bytes,data);
  assert.equal(buffer.type,generic);
  assert.equal(SB.prototype.appendBuffer,native[3]);
  buffer.changeType(type);
  assert.equal(buffer.type,generic);
  assert.deepEqual(calls.filter(c=>c.key==='add').map(c=>c.args), [[type],[generic]]);
  assert.deepEqual(calls.filter(c=>c.key==='change').map(c=>c.args), [[type],[generic]]);
  assert.equal(calls.at(-1).receiver,buffer);
});

test('Native type support wins and native errors are preserved', () => {
  const ok = fixture((_t,op) => op==='probe');
  ok.start();
  assert.equal(ok.MS.isTypeSupported(type),true);
  assert.throws(()=>new ok.MS().addSourceBuffer(type),e=>e===ok.reject);
  assert.ok(ok.calls.every(c=>c.args[0]===type));
  const no = fixture(()=>false);
  no.start();
  assert.equal(no.MS.isTypeSupported(type),false);
  assert.throws(()=>new no.MS().addSourceBuffer(type),e=>e===no.reject);
  const bad = fixture((t,op)=>{ if (op==='add') throw new TypeError('bad state'); return t===generic; });
  bad.start();
  assert.throws(()=>new bad.MS().addSourceBuffer(type),TypeError);
  assert.equal(bad.calls.length,1);
  const error = fixture(t=>{ if (t===generic) throw Error('unsupported'); return false; });
  error.start();
  assert.equal(error.MS.isTypeSupported(type),false);
  assert.throws(()=>new error.MS().addSourceBuffer(type),e=>e===error.reject);
});

test('Native adaptive dimensions retain their original limits and the browser can still reject it', () => {
  const s = fixture(t=>t.includes('"vp9"') && !t.includes('bitrate=35500000'));
  s.start();
  for (const [w,h] of [[3840,2160],[2560,1440],[1920,1080],[1280,720],[854,480],[640,360],[426,240],[256,144],
      [3840,2026],[2560,1350],[1920,1012],[1280,676],[1920,800],[1440,1080],[3840,1080],
      [64,64],[3840,64],[64,3840],[480,854],[2026,3840],[65,64],[3839,2026],[1920,801],
      [641,355],[1279,719],[777,1283],[2159,3839]]) {
    const params = '; width='+w+'; height='+h+'; framerate=59.94; bitrate=40000000;';
    assert.equal(s.MS.isTypeSupported(type+params),true);
    assert.equal(new s.MS().addSourceBuffer(type+params).type,generic+params);
  }
  assert.equal(s.MS.isTypeSupported(type+'; bitrate=35500000'),false);
});

function portraitTypes(width=2160,height=3840,bitrate=42000000) {
  const rates='; framerate=60; bitrate='+bitrate;
  const size=(x,y)=>'; width='+x+'; height='+y+rates;
  return {pq:type+size(width,height),plain:generic+size(width,height),
    reversed:generic+size(height,width),container:generic+rates};
}

test('Tall PQ checks the reversed decoder limits but never sends reversed dimensions to MSE',()=>{
  for (const {pq,plain,reversed,container} of [
    portraitTypes(1440,2560,18000000),portraitTypes(2160,3840,30000000),portraitTypes(),
    {pq:type.replace('02.51.10.01','02.50.10.00')+'; height = 2304; eotf=smpte2084;framerate=59.94;width=1296; bitrate=13500000;',
     plain:generic+'; height = 2304;framerate=59.94;width=1296; bitrate=13500000;',
     reversed:generic+'; height = 1296;framerate=59.94;width=2304; bitrate=13500000;',
     container:generic+';framerate=59.94; bitrate=13500000;'}
  ]) {
    const s=fixture((t,op)=>t===container || (op==='probe' && t===reversed));
    assert.equal(s.start(),true);
    assert.equal(s.MS.isTypeSupported(pq),true);
    assert.deepEqual(s.calls.map(c=>c.args[0]),[pq,plain,reversed,container]);
    const ms=new s.MS(), buffer=ms.addSourceBuffer(pq);
    assert.equal(buffer.type,container);
    const init=new Uint8Array([26,69,223,163]);
    buffer.appendBuffer(init);
    assert.equal(buffer.bytes,init);
    buffer.changeType(pq);
    assert.equal(buffer.type,container);
    assert.equal(s.SB.prototype.appendBuffer,s.native[3]);
    for (const op of ['add','change'])
      assert.deepEqual(s.calls.filter(c=>c.key===op).map(c=>c.args[0]),[pq,container]);
    assert.equal(s.w.__shieldWebm.counts(),'3,1,2,0');
  }
});

test('A native or generic portrait answer wins before any orientation check',()=>{
  const {pq,plain}=portraitTypes();
  for (const winner of [pq,plain]) {
    const s=fixture(t=>t===winner);
    s.start();
    assert.equal(s.MS.isTypeSupported(pq),true);
    const buffer=new s.MS().addSourceBuffer(pq);
    buffer.changeType(pq);
    assert.equal(buffer.type,winner);
    assert.ok(s.calls.every(c=>c.args[0]===pq || c.args[0]===winner));
  }
  const s=fixture((t,op)=>op==='probe');
  s.start();
  assert.throws(()=>new s.MS().addSourceBuffer(pq),e=>e===s.reject);
  assert.ok(s.calls.every(c=>c.args[0]===pq));
});

test('Only a definite generic rejection, successful reverse probe and supported container qualify',()=>{
  const {pq,plain,reversed,container}=portraitTypes();
  for (const miss of [plain,reversed,container]) {
    for (const answer of [undefined,0,null,'throw',...(miss===plain?[]:[false])]) {
      const s=fixture(t=>{
        if (t===miss) {
          if (answer==='throw') throw Error('probe failed');
          return answer;
        }
        return t===reversed || t===container;
      });
      s.start();
      assert.equal(s.MS.isTypeSupported(pq),false);
      assert.throws(()=>new s.MS().addSourceBuffer(pq),e=>e===s.reject);
      assert.throws(()=>new s.SB().changeType(pq),e=>e===s.reject);
      assert.ok(s.calls.filter(c=>c.key!=='probe').every(c=>c.args[0]===pq));
      if (miss===plain) assert.ok(!s.calls.some(c=>c.args[0]===reversed));
      if (miss!==container) assert.ok(!s.calls.some(c=>c.args[0]===container));
    }
  }
});

test('Never broaden landscape, short-edge portrait, SDR, HLG, conflicting or over-limit requests',()=>{
  for (const [width,height] of [[720,1280],[1080,1920],[777,1283],[1440,2160],
      [3840,2160],[2161,3840],[2160,3841],[63,3840]]) {
    const {pq,plain,reversed,container}=portraitTypes(width,height);
    const s=fixture(t=>t===reversed || t===container);
    s.start();
    assert.equal(s.MS.isTypeSupported(pq),false);
    assert.ok(s.calls.every(c=>c.args[0]===pq || c.args[0]===plain));
  }
  const {pq,plain}=portraitTypes();
  for (const bad of [plain,pq.replace(codec,'vp9.2'),pq.replace('.16.09.','.18.09.'),
      pq.replace('.09.16.09.','.01.01.01.'),pq.replace('=60','=61'),pq.replace('42000000','42000001'),
      pq+'; width=720',pq+';eotf=bt709',pq+';tunnelmode=true']) {
    const s=fixture(t=>t!==bad);
    s.start();
    assert.equal(s.MS.isTypeSupported(bad),false);
    assert.throws(()=>new s.MS().addSourceBuffer(bad),e=>e===s.reject);
    assert.ok(s.calls.every(c=>c.args[0]===bad));
  }
});

test('Tall portrait support ends immediately on stop, encryption and leaving the TV document',()=>{
  const {pq,reversed,container}=portraitTypes();
  for (const action of ['stop','encrypted','pagehide','navigation','mediaKeys']) {
    const s=fixture(t=>t===reversed || t===container);
    assert.equal(s.start(),true);
    assert.equal(s.MS.isTypeSupported(pq),true);
    const stale=s.saved();
    if (action==='stop') s.w.__shieldWebm.stop();
    else if (action==='navigation') s.w.location.pathname='/other';
    else if (action==='mediaKeys') s.videos.push({mediaKeys:{}});
    else s.events.get(action)();
    assert.equal(stale[0](pq),false);
    assert.throws(()=>stale[1].call(new s.MS(),pq),e=>e===s.reject);
    assert.throws(()=>stale[2].call(new s.SB(),pq),e=>e===s.reject);
    if (action==='stop'||action==='encrypted'||action==='pagehide') assert.deepEqual(s.saved(),s.native);
    if (action==='stop') {
      s.start();
      assert.equal(s.MS.isTypeSupported(pq),true);
      assert.equal(stale[0](pq),false);
    }
  }
});

test('Do not turn incomplete, contradictory or unsupported queries into acceptance', () => {
  const {MS,start,calls} = fixture(t=>typeof t==='string' && t.includes('"vp9"'));
  start();
  for (const bad of [type.replace('02.51','02.61'), type.replace('16.09','18.09'),
      type.replace('.00"', '.01"'),type.replace('.10.01','.10.02'),
      type.replace('10.01.09.16.09.00','10'),type.replace('webm','mp4'),
      type.replace('codecs=', 'codecs=='),type.replace('.00"', '.00,"'),
      ...['width=3840','height=2160','width=3840;height=2162','width=7680;height=4320',
      'width=62;height=64','width=1080;height=62','width=3842;height=2160','width=64;height=3842',
      'width=3841;height=2160','width=2161;height=2161','width=64;height=63',
      'width=1080.5;height=1920','width=641;height=355.5',
      'framerate=60;framerate=120','framerate=60.1','framerate=0','bitrate=42000001',
      'tunnelmode=true','eotf=bt709','eotf=arib-std-b67','eotf=smpte2084; eotf=smpte2084','codecs="vp9.2"',';width=3840;height=2160',
      'framerate=60\n','framerate=60;;','framerate=60; '.repeat(50)].map(p=>type+';'+p),
      undefined, null, {toString:()=>type}]) {
    const before=calls.length;
    assert.equal(MS.isTypeSupported(bad),false,String(bad));
    assert.equal(calls.length,before+1,String(bad));
  }
  assert.equal(MS.isTypeSupported(type,'key system'),false);
  assert.throws(()=>new MS().addSourceBuffer(type,{}),{name:'NotSupportedError'});
});

test('Encrypted playback, navigation and SDR selection revoke capability without stale hooks', () => {
  const s=fixture();
  s.start();
  const installed=s.saved();
  s.start();
  assert.deepEqual(s.saved(),installed);
  s.videos.push({mediaKeys:{}});
  assert.equal(s.MS.isTypeSupported(type),false);
  s.videos.length=0;
  assert.equal(s.MS.isTypeSupported(type),true);
  s.w.__shieldWebm.stop();
  assert.deepEqual(s.saved(),s.native);
  assert.equal(s.events.size,0);
  s.start();
  assert.equal(installed[0](type),false);
  s.w.location.pathname='/signin';
  assert.equal(s.MS.isTypeSupported(type),false);
  s.events.get('pagehide')();
  assert.deepEqual(s.saved(),s.native);
  s.w.location.pathname='/tv/';
  s.start();
  s.events.get('encrypted')();
  assert.deepEqual(s.saved(),s.native);
  assert.equal(s.start(),false);
});

test('Changed browser APIs and later extensions retain their own methods', () => {
  const frozen=fixture();
  Object.freeze(frozen.SB.prototype);
  assert.equal(frozen.start(),false);
  assert.deepEqual(frozen.saved(),frozen.native);
  const later=fixture();
  later.start();
  const extension=()=>false;
  later.MS.isTypeSupported=extension;
  later.w.__shieldWebm.stop();
  assert.equal(later.MS.isTypeSupported,extension);
});

test('a frozen extension property cannot keep type negotiation active on SDR or encryption', () => {
  for (const action of ['stop','encrypted']) {
    const s=fixture();
    assert.equal(s.start(),true);
    const stale=s.MS.isTypeSupported;
    Object.freeze(s.w);
    if (action==='stop') s.w.__shieldWebm.stop();
    else s.events.get('encrypted')();
    assert.equal(stale(type),false);
    assert.deepEqual(s.saved(),s.native);
    assert.equal(s.start(),false);
    assert.equal(s.events.size,0);
  }
});

test('PQ uses the same decoder at different VP9 levels with both supported 4:2:0 signals',()=>{
  const s = fixture();
  s.start();
  for (const level of ['31','40','41','50','51']) {
    for (const chroma of ['00','01']) {
      const t = type.replace('02.51.10.01', '02.'+level+'.10.'+chroma);
      assert.equal(s.MS.isTypeSupported(t), true);
      assert.equal(new s.MS().addSourceBuffer(t).type, generic);
    }
  }
});

function videoFixture() {
  const s = fixture(), id = 'abc-DEF_987', loads = [];
  const raw = {videoDetails:{videoId:id},playabilityStatus:{status:'OK'},
    playerConfig:{mediaCommonConfig:{mediaUstreamerRequestConfig:{},useServerDrivenAbr:true}},
    streamingData:{adaptiveFormats:[{mimeType:generic}],serverAbrStreamingUrl:'original'}};
  const player = {getPlayerResponse:()=>raw, getPlayerState:()=>1, getVideoData:()=>({video_id:id}),
    getCurrentTime:()=>12.5, loadVideoByPlayerVars:args=>loads.push(args)};
  s.w.location.href='https://www.youtube.com/tv#/watch?v='+id;
  s.w.document.querySelector = q => q === '.html5-video-player' ? player : null;
  const tracks = [
    {itag:337,mimeType:'video/webm; codecs="vp9.2"',width:3840,height:2160,
      colorInfo:{transferCharacteristics:'COLOR_TRANSFER_CHARACTERISTICS_SMPTEST2084'},
      url:'https://r1.example.googlevideo.com/videoplayback?itag=337'},
    {itag:251,mimeType:'audio/webm; codecs="opus"',url:'https://r1.example.googlevideo.com/videoplayback?itag=251'}];
  assert.equal(s.start(), true);
  return {...s, id, loads, raw, player, tracks, api:s.w.__shieldWebm};
}

test('SDR, home previews, paid streams, incomplete responses and ads keep stock playback', () => {
  const s=videoFixture();
  assert.equal(s.api.request(), '');
  assert.equal(s.api.request(true), 'v'+s.id);
  for (const alter of [
    s=>s.raw.videoDetails.videoId='other',
    s=>s.raw.videoDetails.isUpcoming=true,
    s=>s.raw.playabilityStatus.status='LOGIN_REQUIRED',
    s=>s.raw.streamingData.adaptiveFormats[0].drmFamilies=['test'],
    s=>s.raw.streamingData.licenseInfos=[{}],
    s=>s.player.classList={contains:()=>true},
    s=>s.videos.push({mediaKeys:{}}),
    s=>s.w.location.origin='https://www.youtube.com.invalid',
  ]) {
    const guarded=videoFixture();
    alter(guarded);
    assert.equal(guarded.api.request(true),'');
    assert.equal(guarded.api.switchTrack(guarded.id,guarded.tracks),0);
    assert.deepEqual(guarded.loads,[]);
  }
  s.w.location.href='https://www.youtube.com/tv#/';
  assert.equal(s.api.request(true),'home');
  assert.deepEqual(s.loads,[]);
});

test('A checked indexed pair replaces the current source once and leaves the original intact',()=>{
  const s=videoFixture();
  s.raw.streamingData.adaptiveFormats[0].colorInfo={transferCharacteristics:'COLOR_TRANSFER_CHARACTERISTICS_SMPTEST2084'};
  assert.equal(s.api.request(),'V'+s.id);
  assert.equal(s.api.switchTrack(s.id,s.tracks),1);
  assert.equal(s.api.switchTrack(s.id,s.tracks),0);
  assert.equal(s.loads.length,1);
  const replaced=s.loads[0].raw_player_response;
  assert.equal(replaced.streamingData.adaptiveFormats,s.tracks);
  assert.equal(replaced.streamingData.serverAbrStreamingUrl,undefined);
  assert.equal(replaced.playerConfig.mediaCommonConfig.useServerDrivenAbr,false);
  assert.equal(s.raw.streamingData.serverAbrStreamingUrl,'original');
  assert.equal(s.api.rollback(s.id),true);
  assert.equal(s.api.rollback(s.id),false);
  assert.equal(s.loads[1].raw_player_response,s.raw);
  assert.equal(s.loads[1].startSeconds,12.5);
  assert.equal(s.api.request(),'='+s.id);
  assert.equal(s.loads.length,2);
});

test('Only a matching tile can enable a lookup once the watch response arrives',()=>{
  const s=videoFixture();
  s.player.getPlayerResponse=()=>null;
  assert.equal(s.api.request(),'wait');
  s.w.location.href='https://www.youtube.com/tv#/';
  s.w.document.activeElement={closest:()=>({textContent:'An HDR10 test',
    data:{onSelectCommand:{watchEndpoint:{videoId:s.id}}}})};
  s.events.get('keydown')({key:'Enter'});
  s.w.location.href='https://www.youtube.com/tv#/watch?v=xyz-ABC_234';
  s.player.getPlayerResponse=()=>({...s.raw,videoDetails:{videoId:'xyz-ABC_234'}});
  assert.equal(s.api.request(),'');
  s.w.location.href='https://www.youtube.com/tv#/watch?v='+s.id;
  assert.equal(s.api.request(),'wait');
  s.player.getPlayerResponse=()=>({videoDetails:{videoId:s.id},playabilityStatus:{status:'LOGIN_REQUIRED'}});
  assert.equal(s.api.request(),'');
  s.player.getPlayerResponse=()=>s.raw;
  assert.equal(s.api.request(),'v'+s.id);
  assert.deepEqual(s.loads,[]);
});

test('First play waits locally for the matching upload, Short or live response',()=>{
  for (const kind of ['upload','short','live','stock']) {
    const s=kind==='live'?liveFixture():videoFixture();
    if (kind==='short') s.w.location.href='https://www.youtube.com/tv#/shorts/'+s.id;
    let reads=0, data=null;
    s.player.getPlayerResponse=()=>{++reads;return data;};
    assert.equal(s.api.request(kind==='upload'),'wait');
    assert.equal(reads,1);
    data={...s.raw,videoDetails:{videoId:'xyz-ABC_234'}};
    assert.equal(s.api.request(),'wait');
    for (const streamingData of [null,{}, {adaptiveFormats:[]}]) {
      data={...s.raw,streamingData};
      assert.equal(s.api.request(),'wait');
      assert.equal(s.api.switchTrack(s.id,s.tracks),0);
    }
    if (kind==='live') {
      data={...s.raw,videoDetails:{...s.raw.videoDetails,isLiveContent:undefined}};
      assert.equal(s.api.request(),'wait');
    }
    data=s.raw;
    if (kind==='upload') data.streamingData.adaptiveFormats[0].colorInfo=s.tracks[0].colorInfo;
    assert.equal(s.api.request(),{upload:'V'+s.id,short:'s'+s.id,live:'v'+s.id,stock:''}[kind]);
    assert.deepEqual(s.loads,[]);
  }
});

test('An autoplay successor keeps its tile only until the retiring codec is idle',()=>{
  const s=videoFixture(), id='xyz-ABC_234';
  assert.equal(s.api.switchTrack(s.id,s.tracks),1);
  s.api.picture(s.id);
  s.w.document.activeElement={closest:()=>({textContent:'A video in HDR10'})};
  s.events.get('keydown')({key:'Enter'});
  s.w.location.href='https://www.youtube.com/tv#/watch?v='+id;
  s.raw.videoDetails.videoId=id;
  s.player.getVideoData=()=>({video_id:id});
  assert.equal(s.api.request(false,false,true),'v'+id);
  assert.equal(s.api.request(),'v'+id);
  assert.equal(s.api.request(),'');
  assert.equal(s.loads.length,1);
});

test('Early hint from the selected tile is consumed once and does not claim picture confirmation',()=>{
  const s=videoFixture();
  s.w.location.href='https://www.youtube.com/tv#/';
  s.w.document.activeElement={closest:()=>({textContent:'A video in 4K HDR10'})};
  s.events.get('keydown')({key:'Enter'});
  s.w.location.href='https://www.youtube.com/tv#/watch?v='+s.id;
  assert.equal(s.api.request(),'v'+s.id);
  assert.equal(s.api.request(),'');
  assert.deepEqual(s.loads,[]);
  s.api.stop();
  assert.equal(s.events.size,0);
});

test('Paused, unmatched and changed selections cannot be restarted by a delayed handoff',()=>{
  const s=videoFixture();
  s.player.getPlayerState=()=>2;
  assert.equal(s.api.switchTrack(s.id,s.tracks),0);
  s.player.getPlayerState=()=>1;
  assert.equal(s.api.switchTrack('xyz-ABC_234',s.tracks),0);
  assert.equal(s.api.switchTrack(s.id,s.tracks.slice(0,1)),0);
  assert.equal(s.api.switchTrack(s.id,[s.tracks[0],{...s.tracks[1],url:'https://example.com/'}]),0);
  assert.equal(s.api.switchTrack(s.id,s.tracks),1);
  s.w.location.href='https://www.youtube.com/tv#/watch?v=xyz-ABC_234';
  assert.equal(s.api.rollback(s.id),false);
  assert.equal(s.loads.length,1);
});

function overlayFixture() {
  const s=videoFixture(), idle={type:'idle'}, transitions=[];
  let timeout, frame, resume;
  const node={};
  const ui=node.__instance={el:node,props:{isActive:true,focused:true,isPlaying:true},
    state:{overlay:idle},transition(value){ transitions.push(value);this.state.overlay=value; }};
  s.w.document.querySelector=key=>key==='ytlr-watch-default'?node:key==='.html5-video-player'?s.player:null;
  Object.defineProperty(s.w,'setTimeout',{value:fn=>{timeout=fn;return 7;}});
  s.w.clearTimeout=token=>{if(token===7)timeout=null;};
  s.w.requestAnimationFrame=fn=>{frame=fn;};
  s.player.addEventListener=(name,fn)=>{assert.equal(name,'onStateChange');resume=fn;};
  s.player.removeEventListener=(name,fn)=>{if(fn===resume)resume=null;};
  return {...s,node,ui,idle,transitions,ready(){resume?.();},paint(){frame?.();},
    expire(){timeout?.();},open(){
      assert.equal(s.api.switchTrack(s.id,s.tracks),1);
      ui.state.overlay={type:'control',item:'progress'};
    }};
}

test('Only an idle full-screen watch page without subtitles can cover the empty control layer',()=>{
  const s=overlayFixture(), video={paused:false,readyState:4,textTracks:[]};
  s.videos.push(video);
  assert.equal(s.api.unobstructed(),false); // Unknown caption state
  s.player.isSubtitlesOn=()=>false;
  assert.equal(s.api.unobstructed(),true);
  s.open();
  assert.equal(s.api.unobstructed(),false);
  s.ui.state.overlay=s.idle;
  assert.equal(s.api.unobstructed(),true);
  s.w.__shieldRange={popupVisible:()=>true};
  assert.equal(s.api.unobstructed(),false);
  s.w.__shieldRange.popupVisible=()=>false;
  assert.equal(s.api.unobstructed(),true);
  for(const [obj,key,value] of [
      [s.ui.props,'focused',false],[s.ui.props,'errorMetadata',{}],
      [s.ui.props,'isPlaying',false],[s.ui.props,'isAudioOnlyPlayback',true],
      [s.ui.state,'overlay',{type:'control'}],[s.ui.state,'other',{type:'idle'}],
      [s.ui.state,'overlay',{type:'idle',item:'overlay'}],
      [s.player,'classList',{contains:x=>x==='ad-showing'}],
      [s.player,'getVideoData',()=>({video_id:'xyz-ABC_234'})],
      [s.player,'getPlayerState',()=>3],[s.player,'isSubtitlesOn',()=>true],
      [video,'paused',true],[video,'seeking',true],[video,'error',{}],
      [video,'readyState',2],[video,'textTracks',[{mode:'showing'}]],
      [s.w.document,'hidden',true],[s.w.location,'href','https://www.youtube.com/tv#/shorts/'+s.id],
      [video,'mediaKeys',{}],[s.node,'__instance',null],
  ]) {
    const prior=obj[key];
    obj[key]=value;
    assert.equal(s.api.unobstructed(),false,key);
    obj[key]=prior;
    assert.equal(s.api.unobstructed(),true,key);
  }
  s.videos.push({...video});
  assert.equal(s.api.unobstructed(),false);
  s.videos.pop();
  const query=s.w.document.querySelector;
  s.w.document.querySelector=k=>k.includes('.caption-window')?{}:query(k);
  assert.equal(s.api.unobstructed(),false);
  const stats = {style:{}};
  s.w.document.querySelector=k=>k==='.ytp-sfn'?stats:query(k);
  assert.equal(s.api.unobstructed(),false);
  stats.style.display='none';
  assert.equal(s.api.unobstructed(),true);
  s.player.isVideoInfoVisible=()=>true;
  assert.equal(s.api.unobstructed(),false);
  stats.style.display='block';
  s.player.isVideoInfoVisible=()=>false;
  assert.equal(s.api.unobstructed(),false);
  s.w.document.querySelector=query;
  s.api.stop();
  assert.equal(s.api.unobstructed(),false);
  assert.equal(s.loads.length,1);
  assert.deepEqual(s.transitions,[]);
});

test('Restore a hidden TV overlay once after confirmed playback and buffering',()=>{
  for (const state of [1,3]) {
    const s=overlayFixture();
    s.open();
    s.player.getPlayerState=()=>state;
    s.api.picture(s.id);
    assert.deepEqual(s.transitions,[]);
    s.player.getPlayerState=()=>1;
    s.ready();
    s.paint();
    assert.equal(s.transitions[0],s.idle);
    s.api.picture(s.id);
    s.paint();
    assert.equal(s.transitions.length,1);
    assert.equal(s.api.rollback(s.id),false);
    assert.equal(s.events.has('pointerdown'),false);
  }
});

test('TV controls can catch up with playback, but a remote key always wins',()=>{
  for (const key of [false,true]) {
    const s=overlayFixture();
    s.open();
    s.player.getPlayerState=()=>1;
    s.ui.props.isPlaying=false;
    s.api.picture(s.id);
    s.paint();
    assert.equal(s.transitions.length,0);
    if (key) s.events.get('keydown')({key:'ArrowUp'});
    s.ui.props.isPlaying=true;
    s.paint();
    assert.equal(s.transitions.length,key ? 0 : 1);
  }
});

test('Never dismiss manually opened controls or a changed TV overlay',()=>{
  for(const alter of [
    s=>s.events.get('keydown')({key:'ArrowUp'}),
    s=>s.events.get('pointerdown')(),
    s=>s.player.getPlayerState=()=>2,
    s=>s.ui.props.focused=false,
    s=>s.ui.state.overlay={type:'control',item:'seek'},
    s=>s.ui.state.overlay={type:'control',item:'progress',more:true},
    s=>s.node.__instance={},
    s=>s.player.classList={contains:()=>true},
    s=>s.w.location.href='https://www.youtube.com/tv#/watch?v=xyz-ABC_234',
    s=>s.expire(),s=>s.api.stop(),s=>s.events.get('encrypted')(),
  ]) {
    const s=overlayFixture();
    s.open();
    s.api.picture(s.id);
    alter(s);
    s.paint();
    assert.deepEqual(s.transitions,[]);
  }
  const s=overlayFixture();
  s.ui.state.overlay={type:'control',item:'progress'};
  s.open();
  s.api.picture(s.id);
  s.paint();
  assert.deepEqual(s.transitions,[]);
});

test('Only a menu with no active video or pending watch route can retire the last picture',()=>{
  const s=videoFixture();
  s.api.switchTrack(s.id,s.tracks);
  assert.equal(s.api.atMenu(),false);
  s.w.location.href='https://www.youtube.com/tv#/watch?v=';
  assert.equal(s.api.atMenu(),false);
  s.w.location.href='https://www.youtube.com/tv#/';
  s.videos.push({paused:false,readyState:4});
  assert.equal(s.api.atMenu(),false);
  s.videos[0].paused=true;
  assert.equal(s.api.atMenu(),true);
  assert.equal(s.api.rollback(s.id),false);
  s.w.location.href='https://www.youtube.com/tv#/watch?v='+s.id;
  assert.equal(s.api.request(true),'v'+s.id);
});

test('A Short uses its original dimensions and selected quality instead of a 4K hint',()=>{
  for (const [width,height] of [[720,1280],[1080,1920],[1440,2560],[2160,3840],[1080,1080],[777,1283],[719,719]]) {
    const s=fixture(t=>t.startsWith(generic+';width='));
    s.start();
    assert.equal(s.MS.isTypeSupported(type+';width='+width+';height='+height),true);
    assert.equal(s.MS.isTypeSupported(type+';width='+width+';height=3841'),false);
  }
  const s=videoFixture();
  s.w.location.href='https://www.youtube.com/tv#/shorts/'+s.id;
  assert.equal(s.api.request(),'s'+s.id);
  assert.equal(s.api.request(true),'s'+s.id);
  Object.assign(s.tracks[0],{itag:335,width:1080,height:1920,quality:'hd1080',
    url:'https://r1.example.googlevideo.com/videoplayback?itag=335'});
  assert.equal(s.api.switchTrack(s.id,s.tracks),1);
  assert.equal(s.loads[0].suggestedQuality,'hd1080');
  assert.equal(s.api.rollback(s.id),true);
  assert.equal('suggestedQuality' in s.loads[1],false);
});

test('An HDR hint may request tracks but cannot enable HDR without PQ',()=>{
  const s=videoFixture();
  s.raw.videoDetails.title='Demo Dolby Vision';
  assert.equal(s.api.request(),'v'+s.id);
  s.tracks[0].colorInfo.transferCharacteristics='COLOR_TRANSFER_CHARACTERISTICS_BT709';
  assert.equal(s.api.switchTrack(s.id,s.tracks),0);
  assert.deepEqual(s.loads,[]);
});

test('Try again can recheck the same video after a confirmed PQ player stops',()=>{
  const s=videoFixture();
  assert.equal(s.api.switchTrack(s.id,s.tracks),1);
  assert.equal(s.api.request(false,true),'='+s.id);
  s.api.picture(s.id);
  assert.equal(s.api.request(false,false),'='+s.id);
  s.player.getPlayerState=()=>2;
  assert.equal(s.api.request(true,true),'='+s.id);
  s.player.getPlayerState=()=>3;
  s.player.getPlayerResponse=()=>s.loads[0].raw_player_response;
  assert.equal(s.api.request(true,true),'='+s.id);
  s.player.getPlayerResponse=()=>s.raw;
  assert.equal(s.api.request(false,true),'v'+s.id);
  assert.equal(s.api.switchTrack(s.id,s.tracks),1);
  assert.equal(s.loads.length,2);
  assert.equal(s.api.request(true,true),'='+s.id);
});

test('Try again cannot restart a timed-out handoff or promote a regular SDR video',()=>{
  const s=videoFixture();
  assert.equal(s.api.request(false,true),'');
  assert.equal(s.api.switchTrack(s.id,s.tracks),1);
  assert.equal(s.api.rollback(s.id),true);
  assert.equal(s.api.request(true,true),'='+s.id);
  assert.equal(s.loads.length,2);
});

test('Navigating through a playing preview permits the same video to be opened again',()=>{
  const s=videoFixture();
  assert.equal(s.api.switchTrack(s.id,s.tracks),1);
  s.api.picture(s.id);
  s.w.location.href='https://www.youtube.com/tv#/';
  s.videos.push({paused:false,ended:false,readyState:4});
  assert.equal(s.api.request(),'home');
  assert.equal(s.api.atMenu(),false);
  s.w.location.href='https://www.youtube.com/tv#/watch?v='+s.id;
  assert.equal(s.api.request(true),'v'+s.id);
});

function liveFixture() {
  const s=videoFixture();
  Object.assign(s.raw.videoDetails,{isLive:true,isLiveContent:true,isLiveDvrEnabled:true});
  const live=s.raw.playerConfig.livePlayerConfig={isLiveHeadPlayable:true};
  s.raw.streamingData.hlsFormats=[{itag:95}];
  s.raw.streamingData.probeUrl='unused';
  s.player.getCurrentTime=()=>{throw Error('Unexpected VOD clock read');};
  s.player.isAtLiveHead=()=>true;
  for (const track of s.tracks) Object.assign(track,{targetDurationSec:5,maxDvrDurationSec:14400});
  Object.assign(s.tracks[0],{itag:336,width:2560,height:1440,quality:'hd1440',
    url:'https://r1.example.googlevideo.com/videoplayback?itag=336'});
  return {...s,live};
}

test('Unlabelled live streams check for a PQ pair without changing the playing source',()=>{
  const s=liveFixture();
  s.raw.videoDetails.title='Live gameplay';
  assert.equal(s.api.request(),'v'+s.id);
  assert.deepEqual(s.loads,[]);
  s.raw.videoDetails.isLive=false;
  assert.equal(s.api.request(),'');
});

test('One native live source keeps the original edge, audio, timing and 1440p tier',()=>{
  const s=liveFixture();
  assert.equal(s.api.request(true),'v'+s.id);
  assert.equal(s.api.switchTrack(s.id,s.tracks),1);
  const [load]=s.loads;
  const cfg=load.raw_player_response;
  assert.equal(cfg.streamingData.adaptiveFormats,s.tracks);
  assert.equal(cfg.playerConfig.livePlayerConfig,s.live);
  assert.equal(cfg.streamingData.hlsFormats,undefined);
  assert.equal(cfg.streamingData.probeUrl,undefined);
  assert.equal(cfg.playerConfig.playbackStartConfig,undefined);
  assert.equal(load.suggestedQuality,'hd1440');
  assert.equal(s.api.rollback(s.id),true);
  assert.equal(s.loads[1].raw_player_response,s.raw);
  assert.equal(s.raw.streamingData.hlsFormats[0].itag,95);
  for (const args of s.loads) {
    assert.equal('start' in args,false);
    assert.equal('startSeconds' in args,false);
  }
});

test('DVR, mixed or partial segments and a stale live edge stay in stock playback',()=>{
  for(const alter of [
    s=>s.player.isAtLiveHead=()=>false,s=>delete s.player.isAtLiveHead,
    s=>s.live.isLiveHeadPlayable=false,s=>s.live.hasSubfragmentedWebm=true,
    s=>s.raw.videoDetails.isLowLatencyLiveStream=true,
    s=>s.raw.videoDetails.latencyClass='MDE_STREAM_OPTIMIZATIONS_RENDERER_LATENCY_LOW',
    s=>s.raw.videoDetails.isLiveContent=false,s=>s.raw.videoDetails.isLive=false,
    s=>s.tracks[1].targetDurationSec=4,s=>s.tracks[0].maxDvrDurationSec=3600,
    s=>s.tracks[0].indexRange={},s=>s.tracks[1].initRange={},
    s=>delete s.tracks[0].targetDurationSec,
  ]) {
    const s=liveFixture();
    alter(s);
    assert.equal(s.api.switchTrack(s.id,s.tracks),0);
    assert.deepEqual(s.loads,[]);
  }
});

test('A native VP9 PQ offer owns both tracks even without direct media URLs',()=>{
  for (const mimeType of [type,'video/webm; codecs="vp9.2"']) {
    const s=videoFixture();
    const {url,...video}=s.tracks[0];
    s.raw.streamingData.adaptiveFormats=[{...video,mimeType,fps:60,bitrate:24000000},
      {mimeType:'audio/webm; codecs="opus"',itag:251}];
    assert.equal(s.api.request(true),'');
    assert.equal(s.api.switchTrack(s.id,s.tracks),0);
    assert.equal(s.raw.playerConfig.mediaCommonConfig.useServerDrivenAbr,true);
    assert.equal(s.raw.streamingData.serverAbrStreamingUrl,'original');
    assert.deepEqual(s.loads,[]);
  }
});

test('Native PQ arriving during the lookup keeps the original player and audio selection',()=>{
  const s=videoFixture();
  assert.equal(s.api.request(true),'v'+s.id);
  s.raw.streamingData.adaptiveFormats.push({...s.tracks[0],mimeType:type});
  assert.equal(s.api.switchTrack(s.id,s.tracks),0);
  assert.deepEqual(s.loads,[]);
});

test('An AV1-only offer or unusable VP9 item does not suppress a genuine candidate',()=>{
  for (const change of [
      {mimeType:'video/mp4; codecs="av01.0.13M.10.0.110.09.16.09.0"'},
      {mimeType:'video/webm; codecs="vp09.00.51.08.01.01.01.01.00"'},
      {bitDepth:8},{fps:120},{width:7680,height:4320},{colorInfo:{transferCharacteristics:'HLG'}}]) {
    const s=videoFixture();
    s.raw.streamingData.adaptiveFormats.push({...s.tracks[0],...change});
    assert.match(s.api.request(true),/^[Vv]/);
  }
});

test('A timed-out source never overrides a native error, pause, ended state or changed eligibility',()=>{
  for (const alter of [
      s=>s.player.getPlayerState=()=>-1, s=>s.player.getPlayerState=()=>2,
      s=>s.player.getPlayerState=()=>0, s=>s.player.querySelector=()=>({error:{code:3}}),
      s=>s.raw.playabilityStatus.status='LOGIN_REQUIRED',
      s=>s.raw.streamingData.adaptiveFormats[0].drmFamilies=['test'],
      s=>s.raw.videoDetails.videoId='other',
      s=>s.raw.playerConfig.daiConfig={enableDai:true},
      s=>s.events.get('keydown')({key:'Enter'}),
  ]) {
    const s=videoFixture();
    assert.equal(s.api.switchTrack(s.id,s.tracks),1);
    alter(s);
    assert.equal(s.api.rollback(s.id),false);
    assert.equal(s.loads.length,1);
    assert.equal(s.api.rollback(s.id),false);
  }
});

test('A stalled approved player can still return to its original source once',()=>{
  const s=videoFixture();
  s.player.getPlayerState=()=>3;
  assert.equal(s.api.switchTrack(s.id,s.tracks),1);
  assert.equal(s.api.rollback(s.id),true);
  assert.equal(s.loads.length,2);
  assert.equal(s.api.rollback(s.id),false);
});

test('Moving straight into a different stock video retires the old HDR lease once',()=>{
  for (const pending of [true,false]) {
    for (const native of [true,false]) {
      const s=videoFixture();
      assert.equal(s.api.request(true),'v'+s.id);
      if (!pending) {
        assert.equal(s.api.switchTrack(s.id,s.tracks),1);
        s.api.picture(s.id);
      }
      const id='xyz-ABC_234';
      s.w.location.href='https://www.youtube.com/tv#/watch?v='+id;
      s.raw.videoDetails.videoId=id;
      s.player.getVideoData=()=>({video_id:id});
      if (native) s.raw.streamingData.adaptiveFormats.push({...s.tracks[0],mimeType:type});
      assert.equal(s.api.request(),'stock');
      assert.equal(s.api.request(),'');
      assert.equal(s.api.request(false,true),'');
      assert.equal(s.loads.length,pending?0:1);
    }
  }
});

test('A delayed player cannot feed the next upload or Short its old playback position',()=>{
  for (const short of [false,true]) {
    const s=videoFixture(), old='xyz-ABC_234';
    if(short) s.w.location.href='https://www.youtube.com/tv#/shorts/'+s.id;
    s.player.getVideoData=()=>({video_id:old});
    s.player.getCurrentTime=()=>42;
    assert.equal(s.api.request(true),'wait');
    assert.equal(s.api.switchTrack(s.id,s.tracks),0);
    assert.deepEqual(s.loads,[]);
    s.player.getVideoData=()=>({video_id:s.id});
    s.player.getCurrentTime=()=>0;
    assert.equal(s.api.request(true),(short?'s':'v')+s.id);
    assert.equal(s.api.switchTrack(s.id,s.tracks),1);
    assert.equal(s.loads[0].startSeconds,0);
  }
});

test('An unconfirmed video row must arrive before using a selected HDR card',()=>{
  const s=videoFixture(), next='xyz-ABC_234';
  s.w.document.activeElement={closest:()=>({textContent:'A video in HDR10'})};
  s.events.get('keydown')({key:'Enter'});
  s.w.location.href='https://www.youtube.com/tv#/watch?v='+next;
  s.raw.videoDetails.videoId=next;
  s.player.getVideoData=()=>({video_id:next});
  s.raw.streamingData.adaptiveFormats=[s.tracks[1]];
  assert.equal(s.api.request(),'wait');
  assert.equal(s.api.switchTrack(next,s.tracks),0);
  s.raw.streamingData.adaptiveFormats.push({mimeType:generic});
  assert.equal(s.api.request(),'v'+next);
  assert.equal(s.api.request(),'');
  assert.deepEqual(s.loads,[]);
});

test('A stale clock or audio-only metadata never wakes a lookup for ordinary SDR',()=>{
  const s=videoFixture();
  s.player.getVideoData=()=>({video_id:'xyz-ABC_234'});
  s.raw.streamingData.adaptiveFormats=[s.tracks[1]];
  assert.equal(s.api.request(),'');
  assert.deepEqual(s.loads,[]);
});

test('Native 720p and 2160p portrait PQ can arrive while the response is still partial',()=>{
  for (const [width,height] of [[720,1280],[2160,3840]]) {
    const s=videoFixture();
    s.w.location.href='https://www.youtube.com/tv#/shorts/'+s.id;
    s.raw.streamingData.adaptiveFormats=[s.tracks[1]];
    assert.equal(s.api.request(),'wait');
    s.raw.streamingData.adaptiveFormats.push({...s.tracks[0],width,height,fps:60,bitrate:42000000});
    assert.equal(s.api.request(),'');
    assert.equal(s.api.switchTrack(s.id,s.tracks),0);
    assert.deepEqual(s.loads,[]);
  }
});
