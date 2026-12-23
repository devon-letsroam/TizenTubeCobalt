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
    Object.defineProperty(w,key,{get(){throw new Error('Unexpected access '+key)}});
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

test('Every proven adaptive size retains its original limits and the browser can still reject it', () => {
  const s = fixture(t=>t.includes('"vp9"') && !t.includes('bitrate=35500000'));
  s.start();
  for (const [w,h] of [[3840,2160],[2560,1440],[1920,1080],[1280,720],[854,480],[640,360],[426,240],[256,144]]) {
    const params = '; width='+w+'; height='+h+'; framerate=59.94; bitrate=40000000;';
    assert.equal(s.MS.isTypeSupported(type+params),true);
    assert.equal(new s.MS().addSourceBuffer(type+params).type,generic+params);
  }
  assert.equal(s.MS.isTypeSupported(type+'; bitrate=35500000'),false);
});

test('Do not turn incomplete, contradictory or unsupported queries into acceptance', () => {
  const {MS,start,calls} = fixture(t=>typeof t==='string' && t.includes('"vp9"'));
  start();
  for (const bad of [type.replace('02.51','02.61'), type.replace('16.09','18.09'),
      type.replace('.00"', '.01"'),type.replace('.10.01','.10.02'),
      type.replace('10.01.09.16.09.00','10'),type.replace('webm','mp4'),
      type.replace('codecs=', 'codecs=='),type.replace('.00"', '.00,"'),
      ...['width=3840','height=2160','width=3840;height=1080','width=7680;height=4320',
      'framerate=60;framerate=120','framerate=60.1','framerate=0','bitrate=42000001',
      'tunnelmode=true','eotf=smpte2084','codecs="vp9.2"',';width=3840;height=2160',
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
