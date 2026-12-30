const fs=require('node:fs'),path=require('node:path');
const {after,addWindow,audit}=require('./motion964.cjs');
const sources={UIE96:'uie',CBF96:'external',Vanilla96:'native'};
function csv(line){
 let cells=[],cell='',quote=false;
 for(let i=0;i<line.length;i++){
  const c=line[i];
  if(c==='"'){if(quote&&line[i+1]==='"'){cell+='"';i++}else quote=!quote}
  else if(c===','&&!quote){cells.push(cell);cell=''}else cell+=c;
 }
 if(quote)throw Error('Incomplete CSV row');
 return cells.concat(cell);
}
function cohort(r){
 const id=r.profile;
 if(!Object.hasOwn(sources,id)||r.practice!=='0'||r.comparison!=='0')return;
 const modern=['0.96.1','0.96.2','0.96.3','0.96.4','0.97.0','0.97.1','0.98.0','0.99.0','0.99.1','1.0.0','1.0.1'].includes(r.uie_version);
 const local=modern && r.level_id==='0' && /^[1-9]\d*-\d+$/.test(r.local_key);
 if(!local && !(+r.level_id>0))return;
 if(r.uie_version==='1.0.1'){
    const k=Number(r.bench_key);
    if(!Number.isInteger(k)||!k||k< -5||k>65535||r.mixed_keys!=='0')return;
 }else if(modern && (!['-1','32','38','39','87','110','190','191','192'].includes(r.bench_key)||r.mixed_keys!=='0'))return;
 const cbf=id==='CBF96',uie=id==='UIE96';
 if(r.benchmark_config!==(cbf?'cbf-1.5.2':'ok'))return;
 if(r.scheduler_active!==String(+uie)||r.scheduler_conflict!==String(+cbf)||
    r.input_conflict_id!==(cbf?'syzzi.click_between_frames':'')||(uie&&r.scheduler_mode!=='1'))return;
 const fps=[60,120,240,480,720,960].find(x=>Math.abs(r.observed_fps/x-1)<=.02);
 if(!fps||!['Off','Classic','Pro'].includes(r.extrapolation_label)||
    (r.megahack_loaded==='1'&&r.saved_mega_flags==='Unknown')||!(+r.frame_p99_ms>0))return;
 const band=r.frame_p99_ms*fps>1500?'drops':'steady';
 return [r.uie_version,local?'local-'+r.local_key:r.level_id,r.level_version,modern?r.bench_key:'legacy',fps,r.megahack_loaded,r.extrapolation_label,r.saved_mega_flags,band].join('/');
}
function sample(){return {attempts:0,press:[],release:[],partial:[],tagFailures:0,interval:[],lat:[],miss:0,excluded:0,queueMismatch:0,frames:[],fallback:0,states:new Map(),post:{},motion:new Map(),ticks:0}}
function motionReport(modes,form){
 const samples=modes.map(()=>0),max=[0,0,0];
 let groups=0;
 for(const [key] of modes[0].motion){
  if(!key.startsWith(form+'/'))continue;
  const rows=modes.map(s=>s.motion.get(key));
  if(!rows.every(Boolean))continue;
  groups++;
  rows.forEach((v,i)=>samples[i]+=v.n);
  for(let j=0;j<3;j++)for(const a of rows)for(const b of rows)
   if(a!==b)max[j]=Math.max(max[j],a.hi[j]-b.lo[j]);
 }
 return {groups,samples,maxCrossSpreadDxDyDv:groups?max:null};
}
function distribution(values){
 const a=values.slice().sort((x,y)=>x-y),q=p=>a[Math.ceil(a.length*p)-1]??null;
 return {n:a.length,p50_us:q(.5),p95_us:q(.95),p99_us:q(.99),max_us:q(1),under2ms:a.filter(x=>x<2000).length};
}
function observe(s,r,trace){
 s.attempts++;s.frames.push(+r.frame_p99_ms);s.fallback+=+r.scheduler_fallbacks;
 const values=r.raw_samples_us?r.raw_samples_us.split('|').map(Number):[];
 const misses=Number(r.raw_unmatched)+Number(r.callback_unmatched);
 s.miss+=misses;
 const cmd=r.command_samples_us?.split('|')||[];
 const tagged=['0.97.0','0.97.1','0.98.0','0.99.0','0.99.1','1.0.0','1.0.1'].includes(r.uie_version),tags=r.paired_edges||'';
 const intact=values.length>0&&values.length===+r.raw_latency_n&&values.every(x=>Number.isFinite(x)&&x>=0)
   &&r.raw_samples_us.split('|').every(x=>x.trim().length);
 const validTags=tagged&&intact&&tags.length===values.length&&/^[DU?]+$/.test(tags);
 const suspect=tagged&&(!validTags||tags.includes('?')||/DD|UU/.test(tags));
 if(suspect)s.tagFailures++;
 const mismatch=['0.96.2','0.96.3','0.96.4','0.97.0','0.97.1','0.98.0','0.99.0','0.99.1','1.0.0','1.0.1'].includes(r.uie_version) && (r.command_misses!=='0'||r.command_overflow!=='0'||
   +r.command_n!==values.length||cmd.length!==values.length||
   cmd.some((x,i)=>!x||!Number.isFinite(+x)||Math.abs(+x-values[i])>0.001));
 if(mismatch)s.queueMismatch++;
 if(!suspect && !mismatch && misses===0 && r.raw_overflow==='0' && intact && (!tagged||r.scheduler_fallbacks==='0')){
   // Difference of adjacent latencies is the signed inter-event interval error.
   for(let i=0;i<values.length;i++){
    s.lat.push(values[i]);
    if(tagged)(tags[i]==='D'?s.press:s.release).push(values[i]);
    if(i)s.interval.push(Math.abs(values[i]-values[i-1]));
   }
 }
 else {
   s.excluded++;
   // Exploratory only. No inter-event intervals across a missing pair.
   if(validTags && r.raw_overflow==='0' && r.command_overflow==='0' && r.scheduler_fallbacks==='0' &&
      !/DD|UU/.test(tags) && (misses>0||+r.command_misses>0||tags.includes('?')))
     for(let i=0;i<values.length;i++)if(tags[i]!=='?')s.partial.push(values[i]);
 }
 if(!trace||r.scheduler_fallbacks!=='0'||!(+r.trace_end>+r.trace_begin)||+r.trace_end>trace.length)return;
 // Only count an unchanged trailing Ship segment. Keep all original samples.
 let tail=+r.trace_end;
 while(tail>+r.trace_begin){
  const f=trace[tail-1].split(',');
  if(f[2]!=='ship'||!f[15]||!f[15].split(';').every(segment=>{
   const m=segment.split(':');
   return m.length===10 && m[2]===m[5] && m[3]===m[6] && m[4]===m[7];
  }))break;
  tail--;
 }
 s.shipTail=(s.shipTail||0)+(+r.trace_end-tail);
 let prev;
 for(let i=Number(r.trace_begin);i<+r.trace_end;i++){
  const f=trace[i].split(',');
  if(f[2]==='ship')s.shipRows=(s.shipRows||0)+1;
  if(['0.96.4','0.97.0','0.97.1','0.98.0','0.99.0','0.99.1','1.0.0','1.0.1'].includes(r.uie_version) && f[33]===sources[r.profile])after(s,f,prev);
  if(['0.96.3','0.96.4','0.97.0','0.97.1','0.98.0','0.99.0','0.99.1','1.0.0','1.0.1'].includes(r.uie_version)){
   const last=prev;prev=f;
   if(!last||last[0]!==f[0]||+last[1]+1!==+f[1]||last[2]!==f[2]||
      !/^\d+$/.test(f[39])||f[39]!==last[39]){
    s.boundaries=(s.boundaries||0)+1;
    continue;
   }
  }
  if(f[33]!==sources[r.profile]||f[9]!=='0'||f[29]!=='0'||f[38]!=='0'||f[16]!=='0'||f[32]!=='0:0'||
    f[37]!=='0'||f[10]!=='0'||f[15].includes(';')||Math.abs(+f[7]-1/240)>1e-9)continue;
  const m=f[15].split(':'),state=(f[2]==='wave'?f[36]:f[18]).split(':');
  if(m.length!==10||+m[1]!==.25||m[9]!==f[8]||state[4]!=='1'||!['0','1'].includes(state[0])||
    !m.every(x=>Number.isFinite(+x))||(m[2]===m[5]&&m[3]===m[6]))continue;
  const wave=f[2]==='wave';
  const physics=[f[2],f[6],f[8],...state.slice(0,4),wave?state[5]:f[35],wave?'-':f[34].split(':')[0],m[4]];
  const key=[...physics,m[2],m[3]].join('/');
  const end=m.slice(5,8).map(Number);
  // Separate translation-independent comparison. Never merge with exact coordinates.
  if((wave||f[2]==='ship') && m[8]===String(+wave) && f[13]==='0' &&
     f[30]==='1:0:0:0' && f[31]===m.slice(5,8).join(':') &&
     f[28].split(':').slice(1).join(':')==='0:0:0:0' &&
     physics[7] && Number.isFinite(+physics[7]) && (wave||/^[01]:[01]$/.test(f[34]))){
   const k=physics.join('/'),delta=end.map((x,j)=>x-Number(m[j+2]));
   const v=s.motion.get(k)||{lo:delta.slice(),hi:delta.slice(),low:[-Infinity,-Infinity],high:[Infinity,Infinity],n:0};
   for(let j=0;j<3;j++){v.lo[j]=Math.min(v.lo[j],delta[j]);v.hi[j]=Math.max(v.hi[j],delta[j])}
   addWindow(v,m);v.n++;s.motion.set(k,v);
  }
  if(!s.states.has(key))s.states.set(key,end);
  else if(s.states.get(key)?.some((x,j)=>x!==end[j]))s.states.set(key,null);
  s.ticks++;
 }
}
function compare(root){
 const groups=new Map(),dir=path.join(root,'sessions');
 let rejected=0;
 for(const name of fs.readdirSync(dir).filter(n=>n.endsWith('.csv'))){
  const lines=fs.readFileSync(path.join(dir,name),'utf8').trimEnd().split(/\r?\n/);
  const h=csv(lines.shift());
  if(!h.includes('raw_samples_us'))continue;
  let cached='',trace;
  for(const line of lines){
   const fields=csv(line),r=Object.fromEntries(h.map((k,i)=>[k,fields[i]]));
   if(!['0.96.0','0.96.1','0.96.2','0.96.3','0.96.4','0.97.0','0.97.1','0.98.0','0.99.0','0.99.1','1.0.0','1.0.1'].includes(r.uie_version)||fields.length!==h.length)continue;
   const key=cohort(r);
   if(!key){rejected++;continue}
   if(!groups.has(key))groups.set(key,Object.fromEntries(Object.keys(sources).map(k=>[k,sample()])));
   if(cached!==r.flight_id){
    cached=r.flight_id;trace=null;
    const file=path.join(root,'flight',cached+'.csv');
    if(/^[1-9]\d+$/.test(cached)&&fs.existsSync(file))trace=fs.readFileSync(file,'utf8').trimEnd().split(/\r?\n/).slice(1);
   }
   observe(groups.get(key)[r.profile],r,trace);
  }
 }
 const reports=[];
 for(const [conditions,g] of groups){
  const modes=Object.values(g),max=[0,0,0];let matched=0,diverged=0;
  for(const [k,v] of g.UIE96.states){
   const ends=modes.map(s=>s.states.get(k));if(!ends.every(Boolean))continue;
   matched++;let diff=false;
   for(let j=0;j<3;j++){
    const vals=ends.map(x=>x[j]),spread=Math.max(...vals)-Math.min(...vals);
    max[j]=Math.max(max[j],spread);if(spread)diff=true;
   }
   if(diff)diverged++;
  }
  const metrics={};
  for(const [label,s] of Object.entries(g)){
   const a=s.lat.sort((x,y)=>x-y),q=p=>a[Math.ceil(a.length*p)-1]??null;
   s.interval.sort((x,y)=>x-y);
   metrics[label]={interval_n:s.interval.length,interval_abs_p95_us:s.interval[Math.ceil(.95*s.interval.length)-1]??null,attempts:s.attempts,samples:a.length,excluded:s.excluded,unmatched:s.miss,fallback:s.fallback,
    p50_us:q(.5),p95_us:q(.95),p99_us:q(.99),max_us:q(1),jitter95_us:a.length?q(.95)-q(.5):null,
    press:distribution(s.press),release:distribution(s.release),tagFailures:s.tagFailures,
    exploratoryExcludedEvents:distribution(s.partial),postCommand:s.post,nestedCallbacks:s.nested||0,excludedBoundaries:s.boundaries||0,queueMismatchAttempts:s.queueMismatch,ship_rows:s.shipRows||0,ship_unchanged_update_tail:s.shipTail||0,flight_ticks:s.ticks,ambiguous:[...s.states.values()].filter(x=>!x).length};
  }
  reports.push({conditions,threeLatencySources:modes.every(s=>s.lat.length>0),metrics,matched,diverged,maxSpreadX_Y_Vy:matched?max:null,
    rounding:{ship:audit(modes,'ship'),wave:audit(modes,'wave')},freeMotion:{wave:motionReport(modes,'wave'),ship:motionReport(modes,'ship')},
    pairs:Object.fromEntries([[0,1],[0,2],[1,2]].map(indices=>{
      const pair=indices.map(i=>modes[i]);
      return [indices.map(i=>Object.keys(g)[i]).join('/'),{wave:motionReport(pair,'wave'),ship:motionReport(pair,'ship')}];
    }))});
 }
 return {rejected,reports};
}
module.exports={compare,cohort,csv,sample,observe,motionReport};
if(require.main===module)console.log(JSON.stringify(compare(process.argv[2]||path.join(process.env.LOCALAPPDATA,'GeometryDash','geode','mods','local.ultimate-input-engine')),null,2));
