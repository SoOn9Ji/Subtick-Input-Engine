const floats=new Float32Array(1),bits=new Uint32Array(floats.buffer);
// Preimage of a float32 endpoint, translated to the displacement axis.
// A shared interval is compatibility, not proof of a shared integrator.
function interval(start,end){
 if(!Number.isFinite(end)||Math.fround(end)!==end||Math.fround(start)!==start)return null;
 if(end===0)return [-(2**(-150))-start,2**(-150)-start];
 floats[0]=end;const p=bits[0],sign=Math.sign(end);
 bits[0]=p-sign;const lo=floats[0];bits[0]=p+sign;
 return [(lo+end)/2-start,(floats[0]+end)/2-start];
}
function addWindow(v,m){
 for(let j=0;j<2;j++){
  const w=interval(+m[j+2],+m[j+5]);
  if(!w){v.bad=true;continue}
  v.low[j]=Math.max(v.low[j],w[0]);v.high[j]=Math.min(v.high[j],w[1]);
 }
}
function audit(modes,form){
 const result={common:0,spread:0,compatible:0,touchOnly:0,separate:0,invalid:0};
 for(const [k] of modes[0].motion){
  const a=modes.map(s=>s.motion.get(k));
  if(!k.startsWith(form+'/')||!a.every(Boolean))continue;
  result.common++;
  if(![0,1].some(j=>Math.max(...a.map(v=>v.hi[j]))>Math.min(...a.map(v=>v.lo[j]))))continue;
  result.spread++;
  if(a.some(v=>v.bad)){result.invalid++;continue}
  const gap=Math.min(...[0,1].map(j=>Math.min(...a.map(v=>v.high[j]))-Math.max(...a.map(v=>v.low[j]))));
  result[gap>0?'compatible':gap===0?'touchOnly':'separate']++;
 }
 return result;
}
function after(s,f,prev,legacy=false){
 const wave=f[2]==='wave';
 if(!prev||prev[0]!==f[0]||+prev[1]+1!==+f[1]||prev[2]!==f[2]||prev[6]!==f[6]||prev[8]!==f[8]||
    (!wave&&f[2]!=='ship')||f[37]!=='0'||f[38]!=='0'||f[32]!=='0:0'||f[33]!==prev[33])return;
 const segments=f[15].split(';'),states=f[wave?36:18].split(';');
 let i,down;
 if(legacy){
  if(f[33]!=='uie'||f[10]!=='1'||!(/^[DU]/.test(f[14])))return;
  i=segments.findIndex(x=>x.startsWith('1:'));down=f[14][0]==='D';
 }else{
  if(!/^\d+$/.test(prev[39])||!/^\d+$/.test(f[39])||+f[39]!==+prev[39]+1)return;
  const marks=f[40]?.split(';');
  if(marks?.length!==segments.length||marks.some(x=>!/^\d+:\d+:[01]$/.test(x)))return;
  if(marks.some(x=>x.split(':')[0]!==x.split(':')[1])){s.nested=(s.nested||0)+1;return}
  i=marks.findIndex(x=>x.split(':')[0]===f[39]);
  if(i<0)return;
  down=marks[i].endsWith(':1');
 }
 if(i<0||!states[i])return;
 const m=segments[i].split(':'),state=states[i].split(':');
 if(m.length!==10||!m.every(x=>x!==''&&Number.isFinite(+x))||!(+m[1]>0&&+m[1]<=.25)||
   m[8]!==String(+wave)||m[9]!==f[8]||!['0','1'].includes(state[4]))return;
 const free=state[4]==='1'&&f[29]==='0'&&f[9]==='0'&&
   f[16].split(';').every(x=>x==='0'||x==='1')&&f[30]==='1:0:0:0'&&f[28].split(':').slice(1).join(':')==='0:0:0:0';
 const key=f[2]+(down?'Press':'Release')+(free?'':'Flagged');
 const r=s.post[key]??={n:0,heldMismatch:0,stationary:0,up:0,down:0,dvZero:0,dvPositive:0,dvNegative:0};
 if(!['0','1'].includes(state[0]))return;
 if(state[0]!==String(+down)){r.heldMismatch++;return}
 const dy=+m[6]-m[3],dv=+m[7]-m[4];
 if(wave){
  const sign=(down?1:-1)*(f[8]==='1'?-1:1);
  if(sign*Number(m[7])<=0)r.unexpectedVy=(r.unexpectedVy||0)+1;
  if(sign*dy<0)r.oppositeDy=(r.oppositeDy||0)+1;
 }
 if(!wave&&dv===0&&Math.abs(+m[4])>0)r.unchangedAtNonzero=(r.unchangedAtNonzero||0)+1;
 r.n++;r[dy===0?'stationary':dy>0?'up':'down']++;r[dv===0?'dvZero':dv>0?'dvPositive':'dvNegative']++;
}
module.exports={after,addWindow,audit,interval};
