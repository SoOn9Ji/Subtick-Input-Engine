const fs=require('node:fs'),assert=require('node:assert/strict');
const {compare,cohort,csv}=require('./compare96.cjs');
const root='build/check96';
for(const dir of ['flight','sessions'])fs.mkdirSync(root+'/'+dir,{recursive:true});
assert.deepEqual(csv('1,"a,b","c""d"'),['1','a,b','c"d']);
const base={uie_version:'0.96.0',comparison:0,level_id:11,level_version:3,practice:0,observed_fps:480,
 megahack_loaded:1,saved_mega_flags:'None',extrapolation_label:'Classic',frame_p99_ms:2.2,scheduler_fallbacks:0,
 raw_unmatched:0,callback_unmatched:0,raw_overflow:0,raw_latency_n:3,raw_samples_us:'300|100|200',trace_begin:0,trace_end:2};
let last;
for(const [i,profile] of ['UIE96','CBF96','Vanilla96'].entries()){
 const id='1798520263513387'+i;
 const r={...base,profile,scheduler_mode:1,scheduler_active:+(i===0),scheduler_conflict:+(i===1),
 benchmark_config:i===1?'cbf-1.5.2':'ok',input_conflict_id:i===1?'syzzi.click_between_frames':'',flight_id:id};
 const rows=[];
 for(const mode of ['ship','wave']){
  let f=Array(39).fill('0');f[2]=mode;f[6]='1.3';f[7]='0.00416666688';f[15]='0:0.25:1:2:3:4:'+(mode==='ship'?5:5+i)+':6:'+(mode==='wave'?1:0)+':0';
  f[mode==='wave'?36:18]='1:1:1:1:1';f[32]='0:0';f[33]=['uie','external','native'][i];rows.push(f.join(','));
 }
 fs.writeFileSync(root+'/flight/'+id+'.csv','header\n'+rows.join('\n'));
 fs.writeFileSync(root+'/sessions/'+i+'.csv',Object.keys(r).join(',')+'\n'+Object.values(r).join(','));
 last=Object.fromEntries(Object.entries(r).map(([k,v])=>[k,String(v)]));
}
const result=compare(root);
assert.equal(result.reports.length,1);
const [a]=result.reports;
assert.equal(a.threeLatencySources,true);assert.equal(a.matched,2);assert.equal(a.diverged,1);
assert.deepEqual(a.maxSpreadX_Y_Vy,[0,2,0]);
for(const r of Object.values(a.metrics)){assert.equal(r.p50_us,200);assert.equal(r.p99_us,300);assert.equal(r.interval_abs_p95_us,200)}
for(const override of [{benchmark_config:'mixed'},{practice:'1'},{comparison:'1'},{scheduler_active:'1'},{input_conflict_id:'multiple'},{observed_fps:'1440'}])
 assert.equal(cohort({...last,...override}),undefined);
for(const override of [{level_id:'12'},{observed_fps:'240'},{frame_p99_ms:'9'},{saved_mega_flags:'Noclip'}])
 assert.notEqual(cohort(last),cohort({...last,...override}));
console.log('comparison: linked traces, percentile, displacement, settings and separation checks OK');
const local={...last,uie_version:'0.96.1',level_id:'0',local_key:'120-1234567',bench_key:'38',mixed_keys:'0'};
assert.ok(cohort(local));
for(const override of [{local_key:''},{uie_version:'0.96.0'},{bench_key:'0'},{mixed_keys:'1'}])
 assert.equal(cohort({...local,...override}),undefined);
for(const override of [{local_key:'120-7654321'},{bench_key:'32'}])
 assert.notEqual(cohort(local),cohort({...local,...override}));
const {sample,observe}=require('./compare96.cjs'),s=sample();
const row=Array(39).fill('0');row[2]='ship';row[15]='0:0.25:1:2:3:1:2:3:0:0';
observe(s,local,[row.join(',').replace(':1:2:3:0:0',':4:2:3:0:0'),row.join(',')]);
assert.equal(s.shipRows,2);assert.equal(s.shipTail,1);
console.log('Local level, key separation, stationary Ship tail OK');
const verified={...local,uie_version:'0.96.2',command_misses:'0',command_overflow:'0',command_n:'3',command_samples_us:local.raw_samples_us};
assert.ok(cohort(verified));
for(const bad of [{command_misses:'1'},{command_n:'2'},{command_samples_us:'300|200|100'},{command_overflow:'1'}]){
 const q=sample();observe(q,{...verified,...bad});assert.equal(q.queueMismatch,1);assert.equal(q.lat.length,0);
}
const good=sample();observe(good,verified);assert.equal(good.lat.length,3);
const {motionReport}=require('./compare96.cjs');
function simulated(x,dy,contact='0',accel='0:0'){
 const z=sample(),f=Array(39).fill('0');
 f[2]='ship';f[6]='1';f[7]='0.00416666688';f[15]=[0,.25,x,2,3,x+1,2+dy,4,0,0].join(':');
 f[18]='1:1:1:1:1';f[28]='1:0:0:0:0';f[29]=contact;f[30]='1:0:0:0';f[31]=[x+1,2+dy,4].join(':');
 f[32]='0:0';f[33]='native';f[34]=accel;f[35]='3';
 observe(z,{...verified,trace_end:'1'},[f.join(',')]);return z;
}
const pair=[simulated(1,2),simulated(15,2)];
assert.deepEqual(motionReport([...pair,simulated(42,3)],'ship').maxCrossSpreadDxDyDv,[0,1,0]);
for(const incompatible of [simulated(42,3,'1'),simulated(42,3,'0','1:0')])
 assert.equal(motionReport([...pair,incompatible],'ship').groups,0);
console.log('Queue cross-check, movement, collision and acceleration tests OK');
const current={...verified,uie_version:'0.96.3'};
assert.ok(cohort(current));
function boundaryCheck(serial,tick=2,gen=1){
 const f=Array(40).fill('0');
 f[0]='1';f[1]='1';f[2]='wave';f[6]='1';f[7]='0.00416666688';f[15]='0:0.25:1:2:3:4:5:6:1:0';
 f[36]='1:1:1:1:1:1';f[32]='0:0';f[33]='native';
 const trace=[f.join(',')];f[1]=String(tick);f[0]=String(gen);f[39]=serial;
 trace.push(f.join(','));
 const z=sample();observe(z,current,trace);return z.ticks;
}
assert.equal(boundaryCheck('0'),1);
for(const args of [['1'],['2'],[''],['0',3],['0',2,2]])assert.equal(boundaryCheck(...args),0);
console.log('P1 callback, gaps, resets OK');
const {after,interval}=require('./motion964.cjs');
assert.deepEqual(interval(0,1),[1-2**-25,1+2**-24]);
assert.deepEqual(interval(0,-1),[-1-2**-24,-1+2**-25]);
assert.equal(interval(0,1.1),null);
const edge=Array(41).fill('0');
edge[1]='2';edge[2]='wave';edge[6]='1';edge[15]='0:0.25:1:2:3:4:5:6:1:0';
edge[36]='1:1:1:1:1:1';edge[32]='0:0';edge[33]='external';edge[39]='1';edge[40]='1:1:1';
edge[28]='1:0:0:0:0';edge[30]='1:0:0:0';
const previous=edge.slice();previous[1]='1';previous[39]='0';
const z964=sample();after(z964,edge,previous);
assert.equal(z964.post.wavePress.n,1);
edge[40]='0:1:0';after(z964,edge,previous);assert.equal(z964.nested,1);
edge[40]='1:1:1';edge[9]='1';after(z964,edge,previous);
assert.equal(z964.post.wavePressFlagged.n,1);
edge[39]='2';after(z964,edge,previous);assert.equal(z964.post.wavePressFlagged.n,1);
assert.ok(cohort({...current,uie_version:'0.96.4'}));
console.log('Float32 intervals and segment callback boundaries OK');
const latest={...verified,uie_version:'0.97.0',paired_edges:'DUD'};
assert.ok(cohort(latest));
const clean=sample();observe(clean,latest);
assert.deepEqual(clean.press,[300,200]);assert.deepEqual(clean.release,[100]);
const partial=sample();observe(partial,{...latest,paired_edges:'D?D',command_misses:'1',command_samples_us:'300|200',command_n:'2'});
assert.deepEqual(partial.partial,[300,200]);assert.equal(partial.lat.length,0);assert.equal(partial.interval.length,0);
for(const invalid of [{paired_edges:'DDU'},{paired_edges:''},{paired_edges:'DU'},{raw_samples_us:'300||200'},{scheduler_fallbacks:'1'},{command_samples_us:'300|200|100'}]){
 const q=sample();observe(q,{...latest,...invalid});assert.equal(q.lat.length,0);assert.equal(q.partial.length,0);
}
console.log('0.97.0 strict press/release, mixed and incomplete captures OK');
const keyboard971={...latest,uie_version:'0.97.1'};
for(const key of ['38','39','110','190','191','192']){
 const r={...keyboard971,bench_key:key};
 assert.ok(cohort(r));const q=sample();observe(q,r);assert.deepEqual(q.press,[300,200]);assert.deepEqual(q.release,[100]);
 assert.equal(cohort({...r,mixed_keys:'1'}),undefined);
}
assert.equal(cohort({...keyboard971,bench_key:'0'}),undefined);
console.log('0.97.1 arrow and OEM profile tests OK');
for(const fps of [60,120,240,480,720,960]){
 const r={...keyboard971,uie_version:'0.98.0',observed_fps:String(fps),frame_p99_ms:String(1000/fps),bench_key:'39'};
 assert.ok(cohort(r));const s=sample();observe(s,r);assert.deepEqual(s.press,[300,200]);
 assert.notEqual(cohort(r),cohort({...r,frame_p99_ms:String(2000/fps)}));
}
console.log('0.98.0 all six rates and frame bands OK');
const release=require('../mod.json').settings;
assert.equal(release['record-session'].default,false);
for(const [k,v] of Object.entries(release))if(v['enable-if'])assert.equal(release[v['enable-if']].type,'bool',k);
assert.deepEqual(Object.keys(release),['enabled','record-session']);assert.equal(release.enabled.default,true);
for(const fps of [60,120,240,480,720,960]){
 const r={...keyboard971,uie_version:'1.0.0',observed_fps:String(fps),frame_p99_ms:String(1000/fps),bench_key:'39'};
 assert.ok(cohort(r));const s=sample();observe(s,r);assert.deepEqual(s.press,[300,200]);
}
console.log('0.99.0 recording settings and all FPS OK');

for(let k=-5;k<=255;k++){
 const row={...keyboard971,uie_version:'1.0.1',bench_key:String(k)};
 assert.equal(Boolean(cohort(row)),k!==0);
 assert.ok(!cohort({...row,mixed_keys:'1'}));
}
console.log('1.0.1 confirmed jump sources OK');
