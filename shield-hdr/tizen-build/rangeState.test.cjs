const {readFileSync} = require('node:fs');
const {runInNewContext} = require('node:vm');
const {strict:assert} = require('node:assert');
const {test} = require('node:test');
const bridge=readFileSync(require('node:path').join(__dirname, 'bridge', 'ShieldHdr.java'),'utf8');
const src=bridge.split('private static final String STATE =')[1].split('";')[0]+'"';
const state=src.match(/"(?:\\.|[^"\\])*"/g).map(x=>JSON.parse(x)).join('');
function run({prefer=true,hdr=true,loginVideo='',id='abcdefghijk',ad=false,v={},relay='',install=true,installed=true}={}) {
 const video=v===null?null:{readyState:4,ended:false,currentTime:128.441,playbackRate:1,paused:false,...v};
 const player={classList:{contains:name=>name==='ad-showing'&&ad}};
 const location={href:'https://example.com/watch?v='+id};
 const document={querySelector:q=>q==='video'?video:player};
 let output,blocked;
 const window=installed?{__shieldRange:{sync(p,h,login){assert.equal(p,prefer);output=h;blocked=login;return relay;}}}:{};
 const cmd=runInNewContext(state,{document,window,location})(prefer,hdr,install,loginVideo);
 return {output,cmd,blocked};
}
for(const [name,scenario] of Object.entries({
 active:{},paused:{v:{paused:true}},sdr:{hdr:false,prefer:false},
 stalled:{v:{readyState:1}},ending:{v:{ended:true}},ad:{ad:true},
 adSdr:{ad:true,prefer:false,hdr:false},noID:{id:''},missing:{v:null}
}))test(name,()=>{
 const r=run(scenario);
 assert.equal(r.blocked,false);
 if(name==='active'||name==='paused'){
  assert.equal(r.output,true);
  assert.equal(r.cmd,'abcdefghijk:128441:'+(name==='active'?1:0)+':1000');
 }else if(name==='sdr'){
  assert.equal(r.output,false);assert.equal(r.cmd,'');
 }else{
  assert.equal(r.output,null);
  assert.equal(r.cmd,name==='stalled'?'abcdefghijk:128441:0:1000':'');
 }
});
test('control actions still work while playback changes',()=>{
 assert.equal(run({ad:true,relay:'HDR'}).cmd,'HDR');
 assert.equal(run({id:'',relay:'SDR'}).cmd,'SDR');
 assert.equal(run({v:null,installed:false}).cmd,'install');
});
test('only the start of a loading video can request frame zero',()=>{
 const initial={currentTime:0,readyState:1};
 assert.deepEqual(run({v:initial}),{output:null,cmd:'abcdefghijk:0:2:1000',blocked:false});
 assert.equal(run({v:{...initial,paused:true}}).cmd,'abcdefghijk:0:0:1000');
 assert.equal(run({v:{...initial,readyState:0,autoplay:true,paused:true}}).cmd,'abcdefghijk:0:2:1000');
 assert.equal(run({v:{...initial,readyState:2}}).cmd,'abcdefghijk:0:1:1000');
 assert.equal(run({v:{...initial,currentTime:2}}).cmd,'abcdefghijk:2000:0:1000');
 assert.equal(run({v:initial,ad:true}).cmd,'');
 assert.equal(run({v:initial,prefer:false}).cmd,'');
});

test('a sign-in refusal applies only to the current requested HDR video',()=>{
 const trial=overrides=>run({hdr:false,loginVideo:'abcdefghijk',...overrides}).blocked;
 assert.equal(trial({}),true);
 for(const scenario of [{id:'anotherfilm'}, {id:''}, {ad:true}, {v:null}, {hdr:true}, {prefer:false}])
   assert.equal(trial(scenario),false);
});
