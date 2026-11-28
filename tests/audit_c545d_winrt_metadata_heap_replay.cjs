"use strict";
/* Independent replay of numeric metadata evidence. No allocation-owner proof. */
const names=["entry","current","package_qi","package2_qi","id","full_name","name","display_and_buffers","installed_location","storage_qi","family","path","manifest_filename"];
const inv="C545D_META_SOURCE_INVENTORY,expected=4,actual=4,differences=0";
const dual="C545D_CAP_DUAL_EXPORT_PASS,glib=1899,gio=2047,pdb=2";
const env="C545D_256_CHILD_ENV,cache=1,checked=23,bad=0";
const final="C545D_META_COMPARE_PASS,arms=2,cycles=16,same_dll_pair=1,ownership_proven=0,release_HOLD=1";
function need(x,m){if(!x)throw Error(m);}
function numbers(x){return x.map(v=>{need(/^\d+$/.test(v),"numeric");return BigInt(v);});}
function small(v){need(v>=0n&&v<=10000n,"small");return Number(v);}
function valid(v){need(v.length===3&&v[0]>=0n&&v[0]<=v[1]&&v[1]<=v[2]&&v[2]<2n**64n,"snapshot");return v;}
function sub(a,b){return b.map((x,i)=>x-a[i]);}
function sum(v){return v.reduce((a,b)=>a.map((x,i)=>x+b[i]),[0n,0n,0n]);}
function fmt(v){return v.join(":");}
function max(v){return v.reduce((a,b)=>a>b?a:b);}
function replay(rows,arm,expectedScans=arm?18:1){
 need(expectedScans===(arm?18:1)||(arm===1&&expectedScans===19),"explicit scan contract");
 const scans=[],cache=[],bridge=[],resources=[];let s=null;
 for(const row of rows){
  let m;
  if(m=row.match(/^C545D_META_SCAN,scan=(\d+),point=(\d+),ok=1,allocated=(\d+),committed=(\d+),reserved=(\d+)$/)){
   const [i,k,...v]=numbers(m.slice(1));if(k===0n){need(!s&&i===BigInt(scans.length+1),"scan order");s={id:i,outer:[],packages:[]};}
   need(s&&s.id===i&&k===BigInt(s.outer.length)&&k<3n&&!s.packages.length,"scan point");s.outer.push(valid(v));
  }else if(m=row.match(/^C545D_META_POINT,scan=(\d+),package=(\d+),point=(\d+),ok=1,allocated=(\d+),committed=(\d+),reserved=(\d+)$/)){
   const [i,p,k,...v]=numbers(m.slice(1));need(s&&s.id===i&&s.outer.length===3&&p<64n,"package scope");
   if(k===0n){need(p===BigInt(s.packages.length)&&(!p||s.packages.at(-1).length===13),"package order");s.packages.push([]);}
   need(p===BigInt(s.packages.length-1)&&k===BigInt(s.packages.at(-1).length)&&k<13n,"point order");s.packages.at(-1).push(valid(v));
  }else if(m=row.match(/^C545D_META_END,scan=(\d+),seen=(\d+),overflow=0,raw_result=1$/)){
   const [i,n]=numbers(m.slice(1));need(s&&s.id===i&&s.outer.length===3&&n>0n&&n===BigInt(s.packages.length)&&s.packages.every(p=>p.length===13),"scan end");scans.push(s);s=null;
  }else if(m=row.match(/^C545D_DISPLAY_CACHE,hits=(\d+),misses=(\d+),entries=(\d+)$/)){cache.push(numbers(m.slice(1)));}
  else if(m=row.match(/^C545D_WINRT_BRIDGE,scans=(\d+),injections=0,evictions=0,errors=0,ready=1$/)){bridge.push(small(BigInt(m[1])));}
  else if(m=row.match(/^GIO_PROBE,(baseline|cycle|after_cleanup|settled_cleanup),(\d+),(\d+),(\d+),(\d+)$/)){
   const [i,c,h,p]=numbers(m.slice(2));need(i===BigInt(resources.length)&&m[1]===(i===0n?"baseline":i===17n?"after_cleanup":i===18n?"settled_cleanup":"cycle")&&h>0n&&p>0n,"resource");resources.push([c,h,p]);
  }else throw Error("unexpected or failed numeric evidence");
 }
 const n=expectedScans;
 need(!s&&scans.length===(arm?3:1)&&cache.length===n&&bridge.length===n&&resources.length===19,"coverage");
 need(bridge.every((x,i)=>x===i+1)&&cache.every((v,i)=>v[2]>0n&&v[2]<=1024n&&(!i||v[0]>=cache[i-1][0]&&v[1]>=cache[i-1][1]))&&cache.at(-1)[1]>0n&&(!arm||cache.at(-1)[0]>0n),"cache and bridge");
 let prev=0n;const summary=[],events=[];
 for(const [i,s] of scans.entries()){
  const n=cache[i][0]+cache[i][1];need(n-prev===BigInt(s.packages.length),"package coverage");prev=n;
  const q=s.outer,p=s.packages;
  const ds=names.slice(1).map((_,j)=>p.map(v=>sub(v[j],v[j+1]))),phase=ds.map(sum),meta=sum(phase);
  const setup=sub(q[0],q[1]),gaps=sum([sub(q[1],p[0][0]),...p.slice(1).map((v,j)=>sub(p[j][12],v[0]))]),tail=sub(p.at(-1)[12],q[2]),net=sub(q[0],q[2]);
  need(fmt(sum([setup,gaps,tail,meta]))===fmt(net),"telescope");
  summary.push("C545D_META_SUM,scan="+s.id+",packages="+p.length+",net="+fmt(net)+",metadata="+fmt(meta)+",setup="+fmt(setup)+",gaps_unmeasured="+fmt(gaps)+",tail_unmeasured="+fmt(tail));
  for(const [j,v] of ds.entries()){
   const c=v.map(x=>x[1]),pos=c.reduce((a,b)=>a+(b>0n?b:0n),0n),neg=c.reduce((a,b)=>a+(b<0n?b:0n),0n);
   summary.push("C545D_META_API,scan="+s.id+",phase="+names[j+1]+",net="+fmt(phase[j])+",commit_positive="+pos+",commit_negative="+neg+",changed_packages="+c.filter(x=>x!==0n).length);
   for(const [k,x] of v.entries())if(x[1]!==0n)events.push({scan:String(s.id),package:k,phase:names[j+1],delta:fmt(x)});
  }
  const all=q.concat(p.flat());summary.push("C545D_META_PEAK,scan="+s.id+",allocated="+max(all.map(x=>x[0]))+",committed="+max(all.map(x=>x[1]))+",sampled_only=1");
 }
 summary.push("C545D_META_AUDIT_PASS,arm="+arm+",scans="+scans.length+",points=13,ownership_proven=0");
 return {summary,events,scans:scans.length,packages:scans.reduce((a,b)=>a+b.packages.length,0),resourceDelta:fmt(sub(resources[0],resources.at(-1))),cacheTotal:fmt(cache.at(-1))};
}
function auditLog(raw){
 let a=null,done=false;const arms=[],ids=new Set();
 for(const line of raw.split(/\r?\n/)){
  const stamp=line.match(/^(?:[^\t\r\n]+\t[^\t\r\n]+\t)?\d{4}-\d\d-\d\dT\d\d:\d\d:\d\d(?:\.\d+)?Z /);if(!stamp)continue;
  const row=line.slice(stamp[0].length);
  if(row===inv||row===dual){need(!a&&!ids.has(row),"identity");ids.add(row);}
  else if(row.startsWith("C545D_CAP_SMOKE_BEGIN,")){const i=arms.length;need(!done&&i<2&&ids.size===2&&(!a||a.state===7)&&row==="C545D_CAP_SMOKE_BEGIN,mode=0,arm="+i,"arm");a={i,state:0,rows:[],summary:[]};arms.push(a);}
  else if(row.startsWith("C545D_CAP_SMOKE_EXIT,")){need(a&&a.state===0&&new RegExp("^C545D_CAP_SMOKE_EXIT,mode=0,arm="+a.i+",code=0,elapsed_ms=\\d+$").test(row),"exit");a.state=1;}
  else if(row.startsWith("C545D_256_CHILD_ENV,")){need(a&&a.state===1&&row===env,"environment");a.state=2;}
  else if(row.startsWith("C545D_META_EVIDENCE_BEGIN,")){const m=row.match(/^C545D_META_EVIDENCE_BEGIN,arm=(\d+),rows=(\d+)$/);need(a&&a.state===2&&m&&+m[1]===a.i&&+m[2]>0&&+m[2]<=2700,"begin evidence");a.n=+m[2];a.state=3;}
  else if(row.startsWith("C545D_META_EVIDENCE_END,")){need(a&&a.state===3&&row==="C545D_META_EVIDENCE_END,arm="+a.i&&a.rows.length===a.n,"end evidence");a.result=replay(a.rows,a.i);a.state=4;}
  else if(a&&a.state===3){need(a.rows.length<a.n,"overflow");a.rows.push(row);}
  else if(/^C545D_META_(SUM|API|PEAK|AUDIT_PASS),/.test(row)){need(a&&a.state===4,"summary state");a.summary.push(row);if(row.startsWith("C545D_META_AUDIT_PASS,")){need(JSON.stringify(a.summary)===JSON.stringify(a.result.summary),"summary mismatch");a.state=5;}}
  else if(row.startsWith("C545D_CAP_SMOKE_RES,")){const m=row.match(/^C545D_CAP_SMOKE_RES,mode=0,arm=([01]),private_delta=(-?\d+),handle_delta=(-?\d+),notifications_delta=(-?\d+),cache_hits=(\d+),cache_misses=(\d+),cache_entries=(\d+)$/);need(a&&a.state===5&&m&&+m[1]===a.i,"resource summary");need(a.result.resourceDelta.split(":")[1]===m[3]&&a.result.resourceDelta.split(":")[2]===m[2]&&a.result.cacheTotal===m.slice(5).join(":"),"resource endpoints");a.state=6;}
  else if(row.startsWith("C545D_CAP_SMOKE_AUDIT_PASS,")){need(a&&a.state===6&&row==="C545D_CAP_SMOKE_AUDIT_PASS,mode=0,arm="+a.i+",samples=19,scope_rows=0,ownership_proven=0","resource pass");a.state=7;}
  else if(row===final){need(!done&&arms.length===2&&arms.every(x=>x.state===7),"final");done=true;}
 }
 need(done,"completion");return arms.map(a=>({arm:a.i,evidence:a.n,summaryMatched:a.summary.length,...a.result}));
}

/* Recovery specifically for the recorded coverage failure; not a CI PASS.
   Caller must verify run/job/SHA before passing the log. */
function recoverCoverageFailure(raw){
 const arms=[],ids=new Set();let a=null,coverageFailure=0;
 for(const line of raw.split(/\r?\n/)){
  const stamp=line.match(/^(?:[^\t\r\n]+\t[^\t\r\n]+\t)?\d{4}-\d\d-\d\dT\d\d:\d\d:\d\d(?:\.\d+)?Z /);if(!stamp)continue;
  const row=line.slice(stamp[0].length);
  if(row===inv||row===dual){need(!a&&!ids.has(row),"identity");ids.add(row);}
  else if(row===final)throw Error("not a failed run");
  else if(row.startsWith("C545D_CAP_SMOKE_BEGIN,")){
   const i=arms.length;need(i<2&&ids.size===2&&(!a||a.state===5)&&row==="C545D_CAP_SMOKE_BEGIN,mode=0,arm="+i,"arm");
   a={i,state:0,rows:[],summary:[]};arms.push(a);
  }else if(row.startsWith("C545D_CAP_SMOKE_EXIT,")){
   need(a&&a.state===0&&new RegExp("^C545D_CAP_SMOKE_EXIT,mode=0,arm="+a.i+",code=0,elapsed_ms=\\d+$").test(row),"exit");a.state=1;
  }else if(row.startsWith("C545D_256_CHILD_ENV,")){need(a&&a.state===1&&row===env,"environment");a.state=2;}
  else if(row.startsWith("C545D_META_EVIDENCE_BEGIN,")){
   const m=row.match(/^C545D_META_EVIDENCE_BEGIN,arm=(\d+),rows=(\d+)$/);need(a&&a.state===2&&m&&+m[1]===a.i&&+m[2]>0&&+m[2]<=2700,"evidence begin");a.n=+m[2];a.state=3;
  }else if(row.startsWith("C545D_META_EVIDENCE_END,")){
   need(a&&a.state===3&&row==="C545D_META_EVIDENCE_END,arm="+a.i&&a.rows.length===a.n,"evidence end");
   a.result=replay(a.rows,a.i,a.i?19:1);a.state=4;
  }else if(a&&a.state===3){need(a.rows.length<a.n,"overflow");a.rows.push(row);}
  else if(/^C545D_META_(SUM|API|PEAK|AUDIT_PASS),/.test(row)){
   need(a&&a.i===0&&a.state===4,"unexpected summary");a.summary.push(row);
   if(row.startsWith("C545D_META_AUDIT_PASS,")){need(JSON.stringify(a.summary)===JSON.stringify(a.result.summary),"control summary");a.state=5;}
  }else if(row==="ValueError: coverage"){need(a&&a.i===1&&a.state===4,"failure order");coverageFailure++;}
 }
 need(arms.length===2&&arms[0].state===5&&arms[1].state===4&&coverageFailure===1,"exact failure coverage");
 return {ciPass:false,finalDllHashGatePassed:false,unexpectedExtraScan:1,arms:arms.map(a=>({arm:a.i,evidence:a.n,...a.result}))};
}

function fixture(arm){
 const rows=[];for(let i=0;i<19;i++)rows.push("GIO_PROBE,"+(i===0?"baseline":i===17?"after_cleanup":i===18?"settled_cleanup":"cycle")+","+i+",0,20,4096");
 for(let s=1;s<=(arm?18:1);s++){
  rows.push("C545D_DISPLAY_CACHE,hits="+(s-1)+",misses=1,entries=1","C545D_WINRT_BRIDGE,scans="+s+",injections=0,evictions=0,errors=0,ready=1");
  if(s>3)continue;
  for(let k=0;k<3;k++)rows.push("C545D_META_SCAN,scan="+s+",point="+k+",ok=1,allocated=100,committed=200,reserved=400");
  for(let k=0;k<13;k++)rows.push("C545D_META_POINT,scan="+s+",package=0,point="+k+",ok=1,allocated=100,committed="+(k===8?240:200)+",reserved=400");
  rows.push("C545D_META_END,scan="+s+",seen=1,overflow=0,raw_result=1");
 }return rows;
}
function selftest(){
 const rows=[inv,dual];
 for(const i of [0,1]){
  const ev=fixture(i),r=replay(ev,i);need(r.events.length===(i?6:2),"events");need(r.events[0].phase==="installed_location"&&r.events[0].delta==="0:40:0"&&r.events[1].phase==="storage_qi"&&r.events[1].delta==="0:-40:0","signed events");
  rows.push("C545D_CAP_SMOKE_BEGIN,mode=0,arm="+i,"C545D_CAP_SMOKE_EXIT,mode=0,arm="+i+",code=0,elapsed_ms=1",env,"C545D_META_EVIDENCE_BEGIN,arm="+i+",rows="+ev.length,...ev,"C545D_META_EVIDENCE_END,arm="+i,...r.summary,"C545D_CAP_SMOKE_RES,mode=0,arm="+i+",private_delta=0,handle_delta=0,notifications_delta=0,cache_hits="+(i?17:0)+",cache_misses=1,cache_entries=1","C545D_CAP_SMOKE_AUDIT_PASS,mode=0,arm="+i+",samples=19,scope_rows=0,ownership_proven=0");
 }
 rows.push(final);const raw=rows.map(x=>"2026-01-01T00:00:00Z "+x).join("\n");const result=auditLog(raw);
 need(result[0].summaryMatched===15&&result[1].summaryMatched===43,"summary count");
 need(JSON.stringify(auditLog(raw.split("\n").map(x=>"job\tstep\t"+x).join("\n")))===JSON.stringify(result),"prefix");
 const bad=[raw.replace(inv,""),raw.replace("point=0,ok=1","point=0,ok=0"),raw.replace("point=12,ok=1","point=11,ok=1"),raw.replace("commit_positive=40","commit_positive=41"),raw.replace("private_delta=0","private_delta=1"),raw.replace(final,""),raw.replace("seen=1,overflow=0","seen=1,overflow=1"),raw.replace("cache_hits=17","cache_hits=18")];
 for(const b of bad){need(b!==raw,"no-op mutation");let failed=false;try{auditLog(b);}catch(e){failed=true;}need(failed,"negative accepted");}
 return "C545D_META_REPLAY_SELFTEST_PASS,positive=3,negative=8";
}

if(require.main===module){
 const fs=require("node:fs");
 if(process.argv.length===3&&process.argv[2]==="--selftest")console.log(selftest());
 else if(process.argv.length===3){const p=process.argv[2];need(fs.statSync(p).size<=8_000_000,"size");const r=auditLog(fs.readFileSync(p,"utf8"));console.log(JSON.stringify(r.map(({summary,...x})=>x),null,2));}
 else throw Error("usage: node script --selftest | log");
}
module.exports={replay,auditLog,recoverCoverageFailure,selftest};
