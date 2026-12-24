'use strict';
const {test} = require('node:test');
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');

// Always shadow fetch. No tests can fall through to a network implementation.
const webm = fs.readFileSync(path.join(__dirname,'../webm.js'),'utf8');
const source = webm.slice(webm.indexOf('  async function hdrResume('),webm.indexOf('  function switchTrack('));
const compile = Function('fetch', 'ReadableStream', 'setTimeout', 'clearTimeout', source + '\nreturn hdrResume;');
const local = compile(undefined, undefined, undefined, undefined);
const options = {initial:true, vod:true};
const signal = () => new AbortController().signal;
const url = 'https://media.googlevideo.com/videoplayback?itag=337';
const track = {
  itag:337, mimeType:'video/webm; codecs="vp9.2"', url,
  colorInfo:{primaries:'COLOR_PRIMARIES_BT2020', matrixCoefficients:'COLOR_MATRIX_COEFFICIENTS_BT2020_NCL',
    transferCharacteristics:'COLOR_TRANSFER_CHARACTERISTICS_SMPTEST2084'},
};

// Build small, self-contained headers with five-byte cluster offsets.
function fixture({times = [0, 5000, 10000, 15000], offsets = [0, 2**31+11, 2**32+12, 2**34+17],
                  duration = 20000, scale = 1000000, extra = [], number = 1, codec = 'V_VP9'} = {}) {
  const hex = s => Buffer.from(s, 'hex');
  const int = (value, width = 1) => {
    const b = Buffer.alloc(width);
    b.writeUIntBE(value, 0, width);
    return b;
  };
  const tag = (id, ...parts) => {
    const b = Buffer.concat(parts);
    assert.ok(b.length < 127);
    return Buffer.concat([hex(id), int(128 + b.length), b]);
  };
  const ebml = tag('1a45dfa3', tag('4282', Buffer.from('webm')));
  const base = ebml.length + 4 + 6;
  const length = 2**35 + 123;
  const info = tag('1549a966', ...extra.map(hex), tag('2ad7b1', int(scale, 3)));
  const tracks = tag('1654ae6b', tag('ae', tag('d7', int(1)), tag('83', int(1)), tag('86', Buffer.from(codec))));
  const init = Buffer.concat([ebml, hex('18538067'), int(2**42 + length - base, 6), info, tracks]);
  const cues = first => tag('1c53bb6b', ...times.map((ms,i) => tag('bb', tag('b3', int(ms, 3)),
    tag('b7', tag('f7', int(number)), tag('f1', int(i ? offsets[i] : first + offsets[0], 5))))));
  const header = Buffer.concat([init, cues(init.length + cues(0).length - base)]);
  const video = {...track, contentLength:String(length), approxDurationMs:String(duration),
    initRange:{start:'0', end:String(init.length - 1)}, indexRange:{start:String(init.length), end:String(header.length - 1)}};
  return {video, header};
}

test('exact boundaries never jump forward and later seeks stay untouched', async () => {
  const {video, header} = fixture();
  const bytes = Uint8Array.from(header).buffer;
  for (const [start, expected] of [[0,0], [.45,.45], [.5,.001], [5,5], [5.0001,5.0001],
    [5.002,5.001], [12,10.001], [19.9,15.001], [20,20]]) {
    assert.equal(await local(video, start, {...options,header:bytes}), expected);
  }
  assert.equal(await local(video, 12, {initial:false,vod:true,header}), 12);
  assert.equal(await local(video, 12, {initial:true,vod:false,header}), 12);
});

test('bound the actual rewind inside a long variable-length cluster', async () => {
  // A 59.94 fps WebM has adjacent cues at 188.755 s and 195.328 s.
  // Keep the header synthetic and omit earlier points unrelated to this resume.
  const {video,header} = fixture({times:[0,183784,188755,195328],duration:313780});
  for (const [start,expected] of [[188.755,188.755],[193,188.756],[194.006,188.756],
    [194.007,194.007],[195.327,195.327],[195.328,195.328]]) {
    assert.equal(await local(video,start,{...options,header}),expected);
  }
});

test('reject broken timelines, invalid cluster addresses, unsupported scales and mismatched tracks', async () => {
  for (const variant of [{times:[1,5000,10000,15000]}, {times:[0,5000,5000,15000]},
    {times:[0,5000,10000,20001]}, {offsets:[1,500,1000,2000]}, {offsets:[0,600,500,2000]},
    {offsets:[0,500,1000,2**36]}, {scale:1000}, {extra:['2ad7b28101']},
    {extra:['2ad7b1830f4240']}, {number:2}, {codec:'A_OPUS'}]) {
    const {video,header} = fixture(variant);
    assert.equal(await local(video,12,{...options,header}),12);
  }
  const {video,header} = fixture();
  const broken = Buffer.from(header);
  broken[Number(video.indexRange.start)+4] = 0xff;
  for (const bytes of [broken, header.subarray(1), Buffer.alloc(header.length), Buffer.alloc(65537)]) {
    assert.equal(await local(video,12,{...options,header:bytes}),12);
  }
});

test('unsupported inputs, cached headers and stale attempts never fetch', async () => {
  const {video, header} = fixture();
  let calls = 0;
  const fetch = () => { calls++; throw Error('unexpected fetch'); };
  const run = compile(fetch, ReadableStream, setTimeout, clearTimeout);
  const config = {...options,signal:signal()};
  for (const change of [{itag:313}, {mimeType:'video/webm; codecs="vp9"'}, {colorInfo:{}},
    {bitDepth:8}, {isLive:true}, {isEncrypted:true}, {targetDurationSec:5}, {drmFamilies:[]},
    {initRange:{start:'1',end:'10'}}, {indexRange:{...video.indexRange,end:'65536'}},
    {contentLength:'9007199254740993'}, {url:url.replace('https:', 'http:')},
    {url:url.replace('media.', 'user@media.')}, {url:url.replace('.com/', '.com.invalid/')},
    {url:url.replace('337', '336')}, {url:url+'&range=0-5'}, {url:url+'&itag=337'}]) {
    assert.equal(await run({...video,...change},12,config),12);
  }
  const stale = new AbortController();
  stale.abort();
  assert.equal(await run(video,12,{...options,signal:stale.signal}),12);
  assert.equal(await run(video,12,{...config,initial:false}),12);
  assert.equal(await run(video,12,{...config,vod:false}),12);
  assert.equal(await run(video,0.45,config),0.45);
  assert.equal(await run(video,12,options),12);
  assert.equal(await run(video,12,{...config,header}),10.001);
  assert.equal(await compile(fetch,undefined,setTimeout,clearTimeout)(video,12,config),12);
  assert.equal(calls,0);
});

function response(video, chunks, overrides = {}) {
  return new Response(new ReadableStream({start(c) {
    for (const chunk of chunks) c.enqueue(chunk);
    c.close();
  }}), {status:206, headers:{'Content-Length':String(Number(video.indexRange.end)+1),
    'Content-Range':'bytes 0-' + video.indexRange.end + '/' + video.contentLength}, ...overrides});
}

test('one credential-free bounded GET supports a streamed 206 and never retries on a bad response', async () => {
  const {video, header} = fixture();
  const calls = [];
  const replies = [
    response(video,[header.subarray(0,9),header.subarray(9)]),
    response(video,[header],{status:200}),
    response(video,[header],{headers:{'Content-Range':'bytes 0-1/2','Content-Length':String(header.length)}}),
    response(video,[header.subarray(1)]), response(video,[header, Buffer.alloc(1)]), null
  ];
  const run = compile(async (addr, init) => {
    calls.push({addr,init});
    const item = replies.shift();
    if (!item) throw Error('offline');
    return item;
  }, ReadableStream,setTimeout,clearTimeout);
  const config = {...options,signal:signal()};
  assert.equal(await run(video,12,config),10.001);
  assert.equal(calls.length,1);
  const {addr,init} = calls[0];
  assert.equal(addr,video.url);
  assert.equal(init.method,'GET');
  assert.equal(init.credentials,'omit');
  assert.equal(init.redirect,'error');
  assert.equal(init.referrerPolicy,'no-referrer');
  assert.deepEqual(init.headers,{Range:'bytes=0-' + video.indexRange.end});
  for (let i=0; i<5; i++) assert.equal(await run(video,12,config),12);
  assert.equal(calls.length,6);
});

test('timeout and stale attempts cancel outstanding requests even when fetch never settles', async () => {
  const {video} = fixture();
  for (const expire of [false,true]) {
    let pending, timer, delay, cleared = false, calls = 0;
    const stop = new AbortController();
    const run = compile((_, init) => {
      calls++;
      pending = init.signal;
      return new Promise(() => {});
    },ReadableStream,(fn,ms) => {timer=fn; delay=ms; return 7;},id => {cleared=id===7;});
    const result = run(video,12,{...options,signal:stop.signal});
    assert.equal(delay,250);
    assert.equal(pending.aborted,false);
    if (expire) timer(); else stop.abort();
    assert.equal(await result,12);
    assert.equal(pending.aborted,true);
    assert.equal(calls,1);
    assert.equal(cleared,true);
  }
});

// Load the entire installed extension, with the same fetch and typed-array globals
// on window and in the script. Only the Cobalt APIs and network are simulated.
const extension = new vm.Script(webm, {filename:'webm.js'});
function playerFixture({current = 12.5, saved = 12.5, suffix = '', short = false} = {}) {
  const {video, header} = fixture();
  const id = 'abc-DEF_987', loads = [], requests = [], events = new Map(), timers = new Map();
  const tracks = [{...video, quality:'hd2160', width:3840, height:2160},
    {itag:251, mimeType:'audio/webm; codecs="opus"', url:url.replace('337','251')}];
  const original = {
    videoDetails:{videoId:id, lengthSeconds:'20'}, playabilityStatus:{status:'OK'},
    playerConfig:{mediaCommonConfig:{useServerDrivenAbr:true},
      playbackStartConfig:{startSeconds:saved, startPosition:{streamTimeMillis:String(saved*1000)}}},
    streamingData:{adaptiveFormats:[{mimeType:'video/webm; codecs="vp9"'}], serverAbrStreamingUrl:'original'}
  };
  const player = {current, getCurrentTime:()=>player.current, getPlayerState:()=>1,
    getPlayerResponse:()=>original, getVideoData:()=>({video_id:id}),
    loadVideoByPlayerVars:args=>loads.push(args)};
  const listeners = {
    addEventListener(name,fn) { events.set(name,fn); },
    removeEventListener(name,fn) { if (events.get(name) === fn) events.delete(name); }
  };
  const origin = 'https://www.youtube.com';
  const w = {
    ...listeners, URL, Uint8Array, ArrayBuffer, ReadableStream, AbortController,
    location:{origin,pathname:'/tv',href:origin+'/tv#'+(short?'/shorts/':'/watch?v=')+id+suffix},
    document:{...listeners, querySelectorAll:()=>[],
      querySelector:k=>k === '.html5-video-player' ? player : null},
    MediaSource:class { static isTypeSupported() { return false; } addSourceBuffer() {} },
    SourceBuffer:class {},
    setTimeout(fn,ms) { timers.set(fn,ms); return fn; },
    clearTimeout(fn) { timers.delete(fn); },
    fetch(addr,init) { return new Promise(resolve=>requests.push({addr,init,resolve})); }
  };
  w.window = w.top = w;
  assert.equal(extension.runInNewContext(w),true);
  const api = w.__shieldWebm;
  function begin() {
    assert.equal(api.request(true),(short?'s':'v')+id);
    assert.equal(api.switchTrack(id,tracks),1);
  }
  async function complete(overrides) {
    assert.equal(requests.length,1);
    requests[0].resolve(response(video,[header.subarray(0,9),header.subarray(9)],overrides));
    await new Promise(setImmediate);
    assert.equal(timers.size,0);
  }
  return {api,w,id,original,player,tracks,loads,requests,events,timers,begin,complete};
}

function assertPosition(args, seconds) {
  assert.equal(args.startSeconds,seconds);
  assert.equal(args.start,String(seconds));
  const saved = args.raw_player_response.playerConfig.playbackStartConfig;
  assert.equal(saved.startSeconds,seconds);
  assert.equal(saved.startPosition.streamTimeMillis,String(Math.round(seconds*1000)));
}

test('The handoff distinguishes a pending resume, an abandoned read and a real load', async () => {
  for (const changed of [false,true]) {
    const s = playerFixture();
    assert.equal(s.api.handoff(s.id),0);
    s.begin();
    assert.equal(s.api.handoff(s.id),2);
    assert.equal(s.api.handoff('xyz-ABC_432'),0);
    if (changed) s.player.getVideoData = () => ({video_id:'xyz-ABC_432'});
    await s.complete();
    assert.equal(s.api.handoff(s.id),changed?0:1);
    assert.equal(s.loads.length,changed?0:1);
    s.api.stop();
    assert.equal(s.api.handoff(s.id),0);
  }
  const s = playerFixture({short:true});
  s.begin();
  assert.equal(s.api.handoff(s.id),1);
  assert.equal(s.requests.length,0);
  s.api.rollback(s.id);
  assert.equal(s.api.handoff(s.id),0);
});

test('full player aligns one HDR load and restores the original resume point on rollback', async () => {
  for (const current of [0,12.5]) {
    const s = playerFixture({current});
    const before = structuredClone(s.original);
    s.begin();
    assert.equal(s.loads.length,0);
    assert.equal(s.api.switchTrack(s.id,s.tracks),0);
    assert.equal(s.requests[0].addr,s.tracks[0].url);
    assert.equal(s.requests[0].init.headers.Range,'bytes=0-'+s.tracks[0].indexRange.end);
    await s.complete();
    assert.equal(s.loads.length,1);
    const args = s.loads[0];
    assertPosition(args,10.001);
    assert.equal(args.videoId,s.id);
    assert.equal(args.video_id,s.id);
    assert.equal(args.suggestedQuality,'hd2160');
    assert.equal(args.raw_player_response.streamingData.adaptiveFormats,s.tracks);
    assert.deepEqual(s.original,before);
    assert.equal(s.api.rollback(s.id),true);
    assert.equal(s.loads.length,2);
    assertPosition(s.loads[1],12.5);
    assert.equal(s.loads[1].raw_player_response,s.original);
    assert.equal(s.api.rollback(s.id),false);
  }
});

test('an advancing startup clock can cross one second while reading a saved position', async () => {
  for (const current of [1.12, 8]) {
    const s=playerFixture({current:0.95,saved:12.5});
    s.begin();
    s.player.current=current;
    await s.complete();
    assert.equal(s.loads.length,current===8 ? 0 : 1);
    if (s.loads.length) assertPosition(s.loads[0],10.001);
  }
});

test('timestamp links and Shorts preserve the requested position without fetching cues', () => {
  for (const config of [{suffix:'&t=12.5'}, {suffix:'&start=12.5'}, {suffix:'&time_continue=12.5'},
    {short:true}, {current:0,saved:0}]) {
    const s = playerFixture(config);
    s.begin();
    assert.equal(s.requests.length,0);
    assert.equal(s.loads.length,1);
    assertPosition(s.loads[0],config.saved ?? 12.5);
  }
});

test('a manual seek while the HDR source is being selected never snaps to an earlier cue', () => {
  for (const [key,seconds] of [['ArrowRight',18],['ArrowLeft',0]]) {
    const s = playerFixture();
    assert.equal(s.api.request(true),'v'+s.id);
    s.events.get('keydown')({key});
    s.player.current = seconds;
    assert.equal(s.api.request(true),'v'+s.id);
    assert.equal(s.api.switchTrack(s.id,s.tracks),1);
    assert.equal(s.loads.length,1);
    assertPosition(s.loads[0],seconds);
    assert.equal(s.requests.length,0);
  }
});

test('remote input during one selection never changes a later video’s initial resume', async () => {
  const s = playerFixture();
  assert.equal(s.api.request(true),'v'+s.id);
  s.events.get('keydown')({key:'ArrowRight'});
  const next = 'xyz-ABC_234';
  s.w.location.href = s.w.location.href.replace(s.id,next);
  s.original.videoDetails.videoId = next;
  s.player.getVideoData = () => ({video_id:next});
  assert.equal(s.api.request(true),'v'+next);
  assert.equal(s.api.switchTrack(next,s.tracks),1);
  await s.complete();
  assertPosition(s.loads[0],10.001);
});

test('a manual seek or remote input during index loading keeps the viewer in control', async () => {
  for (const [name,change] of [
    ['seek forward',s=>s.player.current=18],
    ['remote key',s=>s.events.get('keydown')({key:'ArrowLeft'})],
    ['pause',s=>s.player.getPlayerState=()=>2],
    ['different player',s=>s.w.document.querySelector=()=>({...s.player})],
    ['changed playing ID',s=>s.player.getVideoData=()=>({video_id:'xyz-ABC_432'})],
    ['only audio metadata',s=>s.original.streamingData.adaptiveFormats=[s.tracks[1]]],
    ['restart',s=>s.player.current=0],
  ]) {
    const s = playerFixture();
    s.begin();
    change(s);
    await s.complete();
    assert.equal(s.loads.length,0,name);
    assert.equal(s.api.rollback(s.id),false,name);
  }
});

test('a confirmed HDR source never realigns later seeks or repeats the request', async () => {
  const s = playerFixture();
  s.begin();
  // Some browser responses only expose Content-Length to the JS caller.
  await s.complete({headers:{'Content-Length':String(Number(s.tracks[0].indexRange.end)+1)}});
  assertPosition(s.loads[0],10.001);
  s.api.picture(s.id);
  s.events.get('keydown')({key:'ArrowRight'});
  s.player.current = 18;
  assert.equal(s.api.request(true),'='+s.id);
  assert.equal(s.api.switchTrack(s.id,s.tracks),0);
  assert.equal(s.api.rollback(s.id),false);
  assert.equal(s.requests.length,1);
  assert.equal(s.loads.length,1);
});

test('a new timestamp on the same video supersedes the pending resume before its clock moves', async () => {
  const s = playerFixture();
  s.begin();
  s.w.location.href += '&t=4';
  await s.complete();
  assert.equal(s.loads.length,0);
  assert.equal(s.api.rollback(s.id),false);
});

test('cancelling the handoff discards a late index without reloading the original video', async () => {
  for (const cancel of [
    s=>assert.equal(s.api.rollback(s.id),false),
    s=>s.api.stop(),
    s=>{s.w.location.href='https://www.youtube.com/tv#/'; assert.equal(s.api.atMenu(),true);}
  ]) {
    const s = playerFixture();
    s.begin();
    cancel(s);
    assert.equal(s.requests[0].init.signal.aborted,true);
    await s.complete();
    assert.equal(s.loads.length,0);
  }
});

test('slow index falls back once to the exact original position and ignores late bytes', async () => {
  const s = playerFixture();
  s.begin();
  const [[expire,delay]] = s.timers;
  assert.equal(delay,250);
  expire();
  await new Promise(setImmediate);
  assert.equal(s.loads.length,1);
  assertPosition(s.loads[0],12.5);
  await s.complete();
  assert.equal(s.loads.length,1);
  s.api.picture(s.id);
  assert.equal(s.api.rollback(s.id),false);
});

function failedSeekFixture(seek = true) {
  const s=playerFixture({current:0, saved:0}), callbacks=new Map();
  s.player.addEventListener=(event,fn)=>callbacks.set(event,fn);
  s.player.removeEventListener=(event,fn)=>{if(callbacks.get(event)===fn)callbacks.delete(event);};
  s.original.videoDetails.lengthSeconds='908';
  s.begin();
  s.api.picture(s.id);
  if (seek) s.events.get('keydown')({key:'ArrowRight'});
  s.player.current=seek ? 113.843 : 46.544;
  function report(code=5) {
    callbacks.get('onError')?.({data:code});
    s.player.current=0;
  }
  function retry() {
    assert.equal(s.api.request(false,true),'v'+s.id);
    assert.equal(s.api.switchTrack(s.id,s.tracks),1);
  }
  return {...s, report, retry, callbacks};
}

test('Try again keeps a failed manual seek when YouTube restarts the same recording at zero',()=>{
  const s=failedSeekFixture();
  s.report();
  assert.equal(s.loads.length,1);
  assert.equal(s.api.request(false,false),'='+s.id);
  s.events.get('keydown')({key:'Enter'});
  s.retry();
  assert.equal(s.callbacks.has('onError'),false);
  assert.equal(s.loads.length,2);
  assertPosition(s.loads[1],113.843);
  assert.equal(s.requests.length,0);
});

test('Retry does not use a stale target after another input, invalid time or unrelated error',()=>{
  for (const alter of [
    s=>s.report(100),
    s=>{s.report();s.report(100);},
    s=>{s.player.getVideoData=()=>({video_id:'xyz-ABC_432'});s.report();},
    s=>{s.player.classList={contains:()=>true};s.report();delete s.player.classList;},
    s=>{s.player.current=908;s.report();},
    s=>{s.player.current=Infinity;s.report();},
    s=>{s.report();s.events.get('keydown')({key:'ArrowLeft'});},
    s=>{s.report();s.w.location.href+='&start=0';},
    s=>{s.report();s.original.videoDetails.lengthSeconds='100';},
  ]) {
    const s=failedSeekFixture();
    alter(s);
    s.retry();
    assertPosition(s.loads[1],0);
    assert.equal(s.requests.length,0);
  }
});

test('New input during the Retry lookup keeps its exact target',()=>{
  const s=failedSeekFixture();
  s.report();
  assert.equal(s.api.request(false,true),'v'+s.id);
  s.events.get('keydown')({key:'ArrowRight'});
  s.player.current=7.75;
  assert.equal(s.api.switchTrack(s.id,s.tracks),1);
  assertPosition(s.loads[1],7.75);
  assert.equal(s.requests.length,0);
});

test('A confirmed recording that fails without a seek also keeps its position on explicit Retry',()=>{
  const s=failedSeekFixture(false);
  s.report();
  assert.equal(s.loads.length,1);
  s.retry();
  assertPosition(s.loads[1],46.544);
  assert.equal(s.requests.length,0);
});

test('Try again keeps the failed frame when the TV supplies a slightly older bookmark',()=>{
  for (const [failed, saved, current] of [
    [60.319,56.729,56.729], [63.959,56.268,0], [60.319,0,56.729]
  ]) {
    const s=failedSeekFixture(false);
    s.player.current=failed;
    s.report();
    s.original.playerConfig.playbackStartConfig.startPosition.streamTimeMillis=String(saved*1000);
    s.player.current=current;
    s.retry();
    assertPosition(s.loads[1],failed);
    assert.equal(s.requests.length,0);
  }
});

test('A new target ahead of the error or a remote seek wins over a remembered retry',()=>{
  for (const [target,remote] of [[61.5,false],[58.5,true]]) {
    const s=failedSeekFixture(false);
    s.player.current=60.319;
    s.report();
    assert.equal(s.api.request(false,true),'v'+s.id);
    if (remote) s.events.get('keydown')({key:'ArrowLeft'});
    s.player.current=target;
    assert.equal(s.api.switchTrack(s.id,s.tracks),1);
    assertPosition(s.loads[1],target);
  }
});

test('A failed position cannot survive returning to the home page',()=>{
  const s=failedSeekFixture();
  s.report();
  const watch=s.w.location.href;
  s.w.location.href='https://www.youtube.com/tv#/';
  assert.equal(s.api.request(),'home');
  assert.equal(s.callbacks.has('onError'),false);
  s.w.location.href=watch;
  s.begin();
  assertPosition(s.loads[1],0);
});

function repeatedFailure() {
  const s=failedSeekFixture(false), seeks=[];
  s.player.seekTo=(time,allow)=>seeks.push([time,allow]);
  s.report();
  s.retry();
  assertPosition(s.loads[1],46.544);
  s.api.picture(s.id);
  s.player.current=64.183;
  s.report();
  return {...s,seeks};
}

test('After two HDR errors, an explicit Retry keeps the TV session and restores the failed position once',()=>{
  const s=repeatedFailure();
  assert.equal(s.loads.length,2);
  assert.deepEqual(s.seeks,[]);
  assert.equal(s.api.request(true,false),'='+s.id);
  assert.deepEqual(s.seeks,[]);
  s.player.current=56.729;
  assert.equal(s.api.request(true,true),'stock');
  assert.deepEqual(s.seeks,[[64.183,true]]);
  assert.equal(s.callbacks.has('onError'),false);
  assert.equal(s.api.request(true,true),'='+s.id);
  assert.equal(s.api.request(true,false),'='+s.id);
  assert.equal(s.seeks.length,1);
  assert.equal(s.requests.length,0);
  assert.equal(s.loads.length,2);
  const watch=s.w.location.href;
  s.w.location.href='https://www.youtube.com/tv#/';
  assert.equal(s.api.request(),'home');
  s.w.location.href=watch;
  s.player.current=0;
  s.begin();
  assert.equal(s.loads.length,3);
});

test('Stock retry never overwrites a remote seek, later progress or another video',()=>{
  for (const change of [
    s=>s.events.get('keydown')({key:'ArrowLeft'}),
    s=>{s.player.current=67;},
    s=>{s.player.current=17;},
    s=>{s.original.videoDetails.lengthSeconds='40';},
    s=>{s.player.getVideoData=()=>({video_id:'xyz-ABC_432'});},
    s=>{delete s.player.seekTo;},
  ]) {
    const s=repeatedFailure();
    change(s);
    s.api.request(true,true);
    assert.deepEqual(s.seeks,[]);
    assert.equal(s.loads.length,2);
    assert.equal(s.requests.length,0);
  }
});

test('An unrelated replay does not consume the one explicit HDR retry',()=>{
  const s=failedSeekFixture(false);
  s.report(100);
  s.retry();
  s.api.picture(s.id);
  s.player.current=64.183;
  s.report();
  s.retry();
  assertPosition(s.loads[2],64.183);
});

test('A new YouTube saved position or active playback takes priority over a failed position', async ()=>{
  for (const active of [false,true]) {
    const s=failedSeekFixture();
    s.report();
    if (active) s.player.current=12.5;
    else s.original.playerConfig.playbackStartConfig.startSeconds=12.5;
    s.retry();
    assert.equal(s.requests.length,0);
    assertPosition(s.loads[1],12.5);
  }
});

function leaveAndReturn(s) {
  s.api.picture(s.id);
  const watch = s.w.location.href;
  s.w.location.href = 'https://www.youtube.com/tv#/';
  assert.equal(s.api.atMenu(), true);
  s.w.location.href = watch;
  s.loads.length = 0;
  s.requests.length = 0;
}

async function priorResume() {
  const s = playerFixture();
  s.tracks[0].lastModified = '123456789012345678';
  s.begin();
  await s.complete();
  leaveAndReturn(s);
  return s;
}

test('reopening the same revision uses the new resume position without another index request', async () => {
  const s = await priorResume();
  s.tracks[0].url += '&token=refreshed';
  s.player.current = 17.25;
  s.begin();
  await new Promise(setImmediate);
  assert.equal(s.requests.length,0);
  assertPosition(s.loads[0],15.001);
  assert.equal(s.api.rollback(s.id),true);
  assert.equal(s.loads[1].startSeconds,17.25);
});

test('changing any part of the indexed recording identity requires a fresh index', async () => {
  for (const mutate of [
    t=>t.lastModified='123456789012345679', t=>delete t.lastModified,
    t=>t.approxDurationMs='20001', t=>t.contentLength=String(Number(t.contentLength)+1),
    t=>t.indexRange.end=String(Number(t.indexRange.end)+1),
    t=>{ t.initRange.end='17'; t.indexRange.start='18'; },
    t=>{ t.itag=336; t.url=t.url.replace('337','336'); }
  ]) {
    const s = await priorResume();
    mutate(s.tracks[0]);
    s.begin();
    assert.equal(s.requests.length,1);
    s.api.stop();
  }
  const s = await priorResume(), id = 'xyz-ABC_234';
  s.w.location.href = s.w.location.href.replace(s.id,id);
  s.original.videoDetails.videoId = id;
  s.player.getVideoData = () => ({video_id:id});
  assert.equal(s.api.request(true),'v'+id);
  assert.equal(s.api.switchTrack(id,s.tracks),1);
  assert.equal(s.requests.length,1);
  s.api.stop();
});

test('only four validated indexes survive in this page', async () => {
  const s = await priorResume();
  for (const revision of ['1','2','3','4']) {
    s.tracks[0].lastModified = revision;
    s.begin();
    await s.complete();
    leaveAndReturn(s);
  }
  s.tracks[0].lastModified = '123456789012345678';
  s.begin();
  assert.equal(s.requests.length,1);
  s.api.stop();
});

test('retrying playback and manually seeking never apply a remembered cue', async () => {
  const s = await priorResume();
  s.api.request(true);
  s.events.get('keydown')({key:'ArrowRight'});
  s.player.current = 11;
  assert.equal(s.api.switchTrack(s.id,s.tracks),1);
  assertPosition(s.loads[0],11);
  s.api.picture(s.id);
  assert.equal(s.api.request(false,true),'v'+s.id);
  assert.equal(s.api.switchTrack(s.id,s.tracks),1);
  assertPosition(s.loads[1],11);
  assert.equal(s.requests.length,0);
});

test('a cached index never bypasses an ad, login gate or encrypted playback', async () => {
  for (const change of [s=>s.player.classList={contains:()=>true},
    s=>s.original.playabilityStatus.status='LOGIN_REQUIRED',
    s=>s.events.get('encrypted')()]) {
    const s = await priorResume();
    s.begin();
    change(s);
    await new Promise(setImmediate);
    assert.equal(s.loads.length,0);
    assert.equal(s.requests.length,0);
  }
});

test('a rejected handoff cannot seed a cache entry', async () => {
  const s = playerFixture();
  s.tracks[0].lastModified = '123';
  s.begin();
  s.original.playabilityStatus.status='LOGIN_REQUIRED';
  await s.complete();
  assert.equal(s.loads.length,0);
  s.original.playabilityStatus.status='OK';
  s.requests.length=0;
  s.begin();
  assert.equal(s.requests.length,1);
  s.api.stop();
});

test('A native PQ offer arriving during index lookup prevents replacement', async ()=>{
  const s=playerFixture();
  s.begin();
  s.original.streamingData.adaptiveFormats.push({...s.tracks[0],width:3840,height:2160});
  await s.complete();
  assert.equal(s.loads.length,0);
  assert.equal(s.api.rollback(s.id),false);
});

test('Only an explicit Try again can briefly await the fresh native response after a code 5 error',()=>{
  const s=failedSeekFixture();
  s.report();
  s.events.get('keydown')({key:'Enter'});
  s.player.getPlayerState=()=>-1;
  s.player.getPlayerResponse=()=>s.loads[0].raw_player_response;
  assert.equal(s.api.request(false,false),'='+s.id);
  assert.equal(s.api.request(false,true),'wait');
  s.player.getPlayerResponse=()=>null;
  assert.equal(s.api.request(false,false),'');
  assert.equal(s.api.request(false,true),'wait');
  s.player.getPlayerResponse=()=>s.original;
  s.player.getPlayerState=()=>3;
  s.retry();
  assertPosition(s.loads[1],113.843);
  assert.equal(s.requests.length,0);
});

test('An early retry respects pause, ads, expiry, other errors and later input',()=>{
  for (const [change,expected] of [
      [s=>s.player.getPlayerState=()=>2,'='],
      [s=>s.player.classList={contains:()=>true},''],
      [s=>s.original.playabilityStatus.status='LOGIN_REQUIRED',''],
      [s=>s.report(100),'='],
      [s=>s.events.get('keydown')({key:'ArrowLeft'}),'='],
      [s=>s.w.location.href+='&t=21','=']
  ]) {
    const s=failedSeekFixture();
    s.report();
    s.player.getPlayerState=()=>-1;
    change(s);
    assert.equal(s.api.request(false,true),expected==='='?'='+s.id:expected);
    assert.equal(s.loads.length,1);
    assert.equal(s.requests.length,0);
  }
});

test('A confirmed manual seek after source handoff survives first-picture timeout', async () => {
  for (const current of [0,18]) {
    const s = playerFixture();
    s.begin();
    await s.complete();
    s.player.getPlayerResponse=()=>s.loads[0].raw_player_response;
    s.events.get('keydown')({key:current ? 'ArrowRight':'ArrowLeft'});
    s.player.current=current;
    s.player.querySelector=()=>({seeking:true,currentTime:current});
    assert.equal(s.api.rollback(s.id),true);
    assert.equal(s.loads.length,2);
    assertPosition(s.loads[1],current);
    assert.equal(s.original.playerConfig.playbackStartConfig.startSeconds,12.5);
  }
});
