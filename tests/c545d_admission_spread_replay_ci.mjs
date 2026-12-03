// CI-only observational replay of complete audio-withholding phases 7/8/9.
// Fixed 15fps fixture duration, never apply to camera or production logs.
// Does not predict feedback/backpressure, output synchronization, or lost media.
import {readFileSync,statSync} from 'node:fs';
function replay(rows, injected, cutoff, thresholds=[100,250,500,1000]){
 const req=(ok,m)=>{if(!ok)throw Error(m)};
 const ns=n=>Number.isSafeInteger(n)&&n>=0;
 req(Array.isArray(rows)&&rows.length>0&&rows.length<=2700&&Number.isInteger(injected)&&injected>0&&injected<rows.length,"rows/injection");
 req(Array.isArray(cutoff)&&cutoff.length===3&&cutoff.every(x=>ns(x.count)&&ns(x.end)&&x.count>0&&x.end>0),"cutoff");
 let end=[0,0,0],counts=[0,0,0],startup=[0,0,0],live=false,pre=0,post=0,liveBefore=0,liveAfter=0;
 const first=Object.fromEntries(thresholds.map(t=>[t,null]));
 for(let i=0;i<rows.length;i++){
  const {k,row,phase,pts,duration}=rows[i];
  req(Number.isInteger(k)&&k>=0&&k<3&&row===counts[k]&&[0,1].includes(phase)&&ns(pts)&&ns(duration)&&duration>0&&ns(pts+duration)&&pts+duration>end[k],"row evidence");
  req(i<injected||phase===1,"startup after injection");
  req(i<injected||k!==2,"audio admitted after audio withholding");
  if(phase===0){req(!live,"startup after live");startup[k]++}
  else{req(startup.every(n=>n>0),"startup incomplete");live=true}
  end[k]=pts+duration;counts[k]++;
  if(phase!==1)continue;
  const spread=Math.max(...end)-Math.min(...end);
  if(i<injected){pre=Math.max(pre,spread);liveBefore++}else{post=Math.max(post,spread);liveAfter++}
  for(const t of thresholds)if(spread>t*1e6&&!first[t])first[t]={row:i,track:k,spread_ns:spread,before_injection:i<injected};
 }
 req(liveBefore>0&&liveAfter>0,"live coverage");
 req(cutoff.every((x,k)=>x.count===counts[k]&&x.end===end[k]),"cutoff mismatch");
 return {counts,pre_max_ns:pre,post_max_ns:post,first_crossing:first,final_end_ns:end,observation_only:1,publication:0};
}
function deferModel(rows,injected,limitMs){
 // Counterfactual over ACCEPTED order, not actual arrival/offer time.
 // Metadata only; queues are not permission to buffer payloads in production.
 const req=(ok,m)=>{if(!ok)throw Error(m)};
 req([100,250,500,1000].includes(limitMs),"model limit");
 const end=[0,0,0],accepted=[0,0,0],pending=[[],[],[]],peak=[0,0,0];
 let firstHold=null,firstOverOne=null,maxSpread=0,initialSpread=null,preHeld=0,postHeld=0;
 const spread=()=>Math.max(...end)-Math.min(...end);
 function drain(){
  let changed;
  do{
   changed=false;
   for(let k=0;k<3;k++){
    const r=pending[k][0];if(!r)continue;
    const candidate=r.pts+r.duration,peer=Math.min(...end.filter((_,j)=>j!==k));
    if(candidate>peer&&candidate-peer>limitMs*1e6)continue;
    req(r.row===accepted[k]&&candidate>end[k],"model FIFO");
    pending[k].shift();accepted[k]++;end[k]=candidate;changed=true;
    maxSpread=Math.max(maxSpread,spread());
   }
  }while(changed);
 }
 for(let i=0;i<rows.length;i++){
  const r=rows[i],k=r.k;
  if(r.phase===0){req(r.row===accepted[k],"model startup FIFO");accepted[k]++;end[k]=r.pts+r.duration;continue}
  if(initialSpread===null){req(end.every(x=>x>0),"model startup");initialSpread=spread();maxSpread=initialSpread}
  pending[k].push(r);drain();
  if(pending[k].includes(r)){
   const before=i<injected;
   if(before)preHeld++;else postHeld++;
   if(!firstHold)firstHold={row:i,track:k,before_injection:before};
  }
  for(let j=0;j<3;j++){
   peak[j]=Math.max(peak[j],pending[j].length);
   if(pending[j].length>1&&!firstOverOne)firstOverOne={row:i,track:j,before_injection:i<injected};
  }
 }
 req(accepted.reduce((a,b)=>a+b,0)+pending.reduce((a,b)=>a+b.length,0)===rows.length,"model conservation");
 req(initialSpread!==null&&maxSpread<=Math.max(initialSpread,limitMs*1e6),"model bound");
 return {limit_ms:limitMs,startup_spread_ns:initialSpread,max_spread_ns:maxSpread,final_spread_ns:spread(),accepted,pending:pending.map(x=>x.length),peak_pending:peak,pre_held:preHeld,post_held:postHeld,first_hold:firstHold,first_over_one:firstOverOne,metadata_model_only:1,publication:0};
}
function modelSelftest(){
 let n=0;const check=x=>{if(!x)throw Error("model test "+n);n++};
 const s=[0,1,2].map(k=>({k,row:0,phase:0,pts:0,duration:50e6}));
 const r=(k,row,pts,duration=50e6)=>({k,row,phase:1,pts:pts*1e6,duration});
 let rows=s.concat([r(0,1,50),r(0,2,100),r(0,3,150),r(0,4,200),r(1,1,50),r(2,1,50),r(1,2,100),r(2,2,100)]);
 let a=deferModel(rows,8,100);check(a.max_spread_ns===100e6);check(a.pending.every(x=>x===0));check(a.peak_pending[0]===2);check(a.first_over_one.before_injection===true);check(a.accepted[0]===5);
 let b=deferModel(rows.slice(0,7),4,100);check(b.pending[0]===2);check(b.accepted[0]===3);check(b.first_hold.before_injection===false);check(b.publication===0);
 let c=deferModel(s.concat([r(0,1,50),r(1,1,50),r(2,1,50)]),5,100);check(c.peak_pending.every(x=>x===0));
 let bad=false;try{deferModel(rows,8,0)}catch{bad=true}check(bad);
 return n;
}
function parse(log){
 const req=(ok,m)=>{if(!ok)throw Error(m)};
 req(typeof log==="string"&&log.length>0&&log.length<=64*1024*1024,"log size");
 const lines=log.split(/\r?\n/),out=[];
 for(const phase of [7,8,9]){
  const matches=lines.map((x,i)=>[x,i]).filter(([x])=>x.includes("C545D_FAULT_TAIL_LIVE_AUDIT,")&&!x.includes("\x1b[36;1m")).map(([x,i])=>({i,a:JSON.parse(x.split("C545D_FAULT_TAIL_LIVE_AUDIT,")[1])})).filter(x=>x.a.phase===phase);
  req(matches.length===1,"audit census phase "+phase);
  const {i,a}=matches[0];req(a.publication===0&&a.normal_av_pass===0&&Array.isArray(a.video_admitted)&&a.video_admitted.length===2,"audit scope");
  const stop=lines.findIndex((x,j)=>j>i&&x.includes("C545D_NATIVE_STALL_CUTOFF,generation=3,track=0,"));
  req(stop>i,"cutoff absent");
  let start=stop-1;
  while(start>i&&!/C545D_VIDEO_ID_ADMITTED,generation=3,track=0,row=0,phase=0,/.test(lines[start]))start--;
  req(start>i,"startup rows absent");
  let rows=[],injected=-1;
  for(let j=start;j<stop;j++){
   const x=lines[j],v=x.match(/C545D_VIDEO_ID_ADMITTED,generation=3,track=([01]),row=(\d+),phase=([01]),id=(\d+),pts_ns=(\d+)\s*$/),au=x.match(/C545D_AUDIO_ID_ADMITTED,generation=3,row=(\d+),phase=([01]),id=(\d+),pts_ns=(\d+),duration_ns=(\d+)\s*$/),f=x.match(/C545D_NATIVE_STALL_INJECTED,track=(\d+)\s*$/);
   if(v)rows.push({k:+v[1],row:+v[2],phase:+v[3],pts:+v[5],duration:66666666});
   else if(au)rows.push({k:2,row:+au[1],phase:+au[2],pts:+au[4],duration:+au[5]});
   else if(f){req(+f[1]===2&&injected===-1,"injection census");injected=rows.length}
   else req(!x.includes("C545D_VIDEO_ID_ADMITTED,")&&!x.includes("C545D_AUDIO_ID_ADMITTED,"),"invalid admission row");
  }
  const cutoff=lines.slice(stop,stop+3).map((x,k)=>{
   const m=x.match(/C545D_NATIVE_STALL_CUTOFF,generation=3,track=(\d+),sent=(\d+),last_mapped_pts_ns=(\d+),last_duration_ns=(\d+),/);
   req(m&&+m[1]===k&&(k===2||+m[4]===66666666),"fixture cutoff duration/order");return {count:+m[2],end:+m[3]+ +m[4]}
  });
  req(cutoff[0].count===a.video_admitted[0]&&cutoff[1].count===a.video_admitted[1]&&cutoff[2].count===a.audio_admitted&&cutoff[2].end===a.last_audio_end_ns,"independent audit mismatch");
  out.push({phase,...replay(rows,injected,cutoff),deferral_models:[100,250,500,1000].map(ms=>deferModel(rows,injected,ms))});
 }
 return out;
}
function selftest(){
 let n=0;const check=x=>{if(!x)throw Error("selftest "+n);n++};
 const rows=[0,1,2].map(k=>({k,row:0,phase:0,pts:0,duration:40e6}));
 rows.push({k:0,row:1,phase:1,pts:40e6,duration:40e6},{k:1,row:1,phase:1,pts:40e6,duration:40e6},{k:2,row:1,phase:1,pts:40e6,duration:40e6},{k:0,row:2,phase:1,pts:80e6,duration:600e6});
 const cut=[{count:3,end:680e6},{count:2,end:80e6},{count:2,end:80e6}];
 const r=replay(rows,6,cut);check(r.pre_max_ns===40e6);check(r.post_max_ns===600e6);check(r.first_crossing[500].before_injection===false);check(r.first_crossing[1000]===null);check(r.publication===0);
 for(const mutate of [x=>x[6].row++,x=>x[6].pts=-1,x=>x[6].k=2,x=>x[6].phase=0,x=>x[6].duration=0,x=>x[6].duration=601e6,x=>x[0].phase=1]){
  const copy=rows.map(x=>({...x}));mutate(copy);let bad=false;try{replay(copy,6,cut)}catch{bad=true}check(bad);
 }
 return n;
}
try {
  if(process.argv[2]==='--selftest'&&process.argv.length===3)console.log('C545D_ADMISSION_SPREAD_SELFTEST_PASS,checks='+selftest()+',model_checks='+modelSelftest());
  else if(process.argv.length===3){const p=process.argv[2];if(statSync(p).size>64*1024*1024)throw Error('log size');console.log(JSON.stringify(parse(readFileSync(p,'utf8'))));}
  else throw Error('hosted CI log path or --selftest required');
}catch(e){console.error(e.message);process.exitCode=1;}
