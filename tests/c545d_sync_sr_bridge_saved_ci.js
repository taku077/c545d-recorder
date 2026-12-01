// Offline numeric CI replay, not live admission or packet replay.
const fs=require('node:fs');
function bridge(data){
 const N=1000000000n,M=4294967296n,R=90000n,abs=x=>x<0n?-x:x,dt=(x,y)=>(BigInt(x)-BigInt(y)+M)%M,ns=x=>BigInt(x)*N/M;
 const key=x=>[x.track,x.ssrc,x.tick,x.seq].join(":");
 const exact=(a,k)=>{let m=a.filter(x=>key(x)===k);return m.length===1?m[0]:null};
 const out=[];
 for(const t of ["0","1"]){
 const cfg=data.C545D_SOURCE_CLOCK_SETTINGS.filter(x=>x.track===t);
 if(cfg.length!==1||!["valid","managers","bin_send","session_send"].every(k=>cfg[0][k]==="1")||!["bin_ntp","session_ntp"].every(k=>cfg[0][k]==="0"))throw Error("clock configuration");
 const a=data.C545D_RECEIVER_SR.filter(x=>x.track===t&&x.session==="0");
 const match=x=>data.C545D_SOURCE_SR.filter(y=>y.track===x.track&&y.ssrc===x.ssrc&&y.tick===x.tick&&y.ntp===x.ntp).length===1;
 function edge(p,q){
 if(p.ssrc!==q.ssrc||!match(p)||!match(q))return null;
 let tick=dt(q.tick,p.tick),time=ns(q.ntp)-ns(p.ntp);
 if(tick<=0n||tick>900000n||time<=0n)return null;
 let dev=(time*R-tick*N)*1000000n;
 return {p,q,tick,time,dev,ok:abs(dev)<=250n*tick*N};
 }
 const pairs=a.slice(1).map((q,i)=>edge(a[i],q)),spans=[];
 for(let i=2;i+2<a.length;i++){
 const l=pairs[i-2],x=pairs[i-1],y=pairs[i],r=pairs[i+1],b=edge(a[i-1],a[i+1]);
 if(!l||!x||!y||!r||!b||!l.ok||!r.ok||!b.ok||x.ok||y.ok||x.dev*y.dev>=0n||new Set(a.slice(i-2,i+3).map(v=>v.ssrc)).size!==1||l.tick+b.tick+r.tick>900000n||x.tick+y.tick!==b.tick)continue;
 const u=abs(ns(b.p.ntp)+l.time*b.tick/l.tick-ns(b.q.ntp)),v=abs(ns(b.q.ntp)-r.time*b.tick/r.tick-ns(b.p.ntp)),dis=u>v?u:v;
 const residual=abs(ns(a[i].ntp)-ns(b.p.ntp)-b.time*x.tick/b.tick);
 if(dis>250000n||residual<=500000n)continue;
 spans.push({...b,last:a[i+2],middle:a[i],dis,residual});
 }
 const z={mode:data.mode,track:Number(t),spans:spans.length,bridged:0,outside:0,maxErrorNs:0,referenceOutside:0,referenceMaxNs:0,maxMediaLookaheadNs:0,diagnostics:spans.map(s=>({middleTick:s.middle.tick,residualNs:Number(s.residual),supportDisagreementNs:Number(s.dis)}))};
 for(const x of data.C545D_RECEIVER_CLOCK_MARKER.filter(x=>x.track===t)){
 const k=key(x),s=exact(data.C545D_SOURCE_PRECISE_ROW,k),l=exact(data.C545D_SOURCE_CLOCK_LATENCY_JOIN,k);
 if(!exact(data.C545D_RECEIVER_CLOCK_MARKER,k)||!s||!l||l.valid!=="1"||!data.C545D_SOURCE_LATENCY_EVENT.some(e=>e.track===t&&e.index===l.events&&e.valid==="1"&&e.ns===l.latency_ns)||BigInt(l.latency_ns)>N||BigInt(s.high_ns)-BigInt(s.low_ns)!==BigInt(s.bracket_ns)||BigInt(s.bracket_ns)>1000000n)continue;
 const bad=pairs.filter(b=>b&&b.p.ssrc===x.ssrc&&dt(x.tick,b.p.tick)<=b.tick);
 if(bad.length!==1||bad[0].ok)continue;
 const b=spans.filter(b=>b.p.ssrc===x.ssrc&&dt(x.tick,b.p.tick)<=b.tick);
 if(b.length!==1)continue;
 const p=b[0],look=dt(p.last.tick,x.tick)*N/R;
 if(look>10n*N)continue;
 const pred=ns(p.p.ntp)+p.time*dt(x.tick,p.p.tick)/p.tick-BigInt(l.latency_ns),ref=BigInt(x.ref_ns)-BigInt(l.latency_ns);
 const err=v=>Math.max(Number(abs(v-BigInt(s.low_ns))),Number(abs(v-BigInt(s.high_ns))));
 const e=err(pred),re=err(ref);
 z.bridged++;z.outside+=Number(e>500000);z.maxErrorNs=Math.max(z.maxErrorNs,e);z.referenceOutside+=Number(re>500000);z.referenceMaxNs=Math.max(z.referenceMaxNs,re);z.maxMediaLookaheadNs=Math.max(z.maxMediaLookaheadNs,Number(look));
 }
 out.push(z);
 }
 return out;
}
function rejectTests(data,bridge){
 const orig=data.find(x=>x.mode==="none"),tick="630228727",end=630324500n,tests=[];
 function test(name,mutate){
 let d=JSON.parse(JSON.stringify(orig));mutate(d);if(bridge(d).find(x=>x.track===1).bridged!==0)throw Error(name);tests.push(name);
 }
 test("missing_future_support",d=>{d.C545D_RECEIVER_SR=d.C545D_RECEIVER_SR.filter(x=>x.track!=="1"||BigInt(x.tick)<=end)});
 test("missing_sender_anchor",d=>{d.C545D_SOURCE_SR=d.C545D_SOURCE_SR.filter(x=>x.track!=="1"||x.tick!==tick)});
 test("duplicate_sender_anchor",d=>d.C545D_SOURCE_SR.push({...d.C545D_SOURCE_SR.find(x=>x.track==="1"&&x.tick===tick)}));
 test("changed_ssrc",d=>{for(const tag of ["C545D_RECEIVER_SR","C545D_SOURCE_SR"])for(const x of d[tag])if(x.track==="1"&&BigInt(x.tick)>end)x.ssrc="1"});
 test("persistent_step",d=>{for(const tag of ["C545D_RECEIVER_SR","C545D_SOURCE_SR"])for(const x of d[tag])if(x.track==="1"&&BigInt(x.tick)>BigInt(tick)&&(!x.session||x.session==="0"))x.ntp=String(BigInt(x.ntp)+5969532n)});
 test("missing_truth",d=>{d.C545D_SOURCE_PRECISE_ROW=d.C545D_SOURCE_PRECISE_ROW.filter(x=>x.track!=="1")});
 return tests;
}
const input=JSON.parse(fs.readFileSync(__dirname+'/c545d_sync_sr_replay_saved_ci.json','utf8'));
const r=input.flatMap(bridge);
if(JSON.stringify(r)!==JSON.stringify([{"mode":"none","track":0,"spans":0,"bridged":0,"outside":0,"maxErrorNs":0,"referenceOutside":0,"referenceMaxNs":0,"maxMediaLookaheadNs":0,"diagnostics":[]},{"mode":"none","track":1,"spans":1,"bridged":40,"outside":0,"maxErrorNs":76081,"referenceOutside":16,"referenceMaxNs":1323423,"maxMediaLookaheadNs":4088755555,"diagnostics":[{"middleTick":"630228727","residualNs":1394983,"supportDisagreementNs":88867}]},{"mode":"auto","track":0,"spans":0,"bridged":0,"outside":0,"maxErrorNs":0,"referenceOutside":0,"referenceMaxNs":0,"maxMediaLookaheadNs":0,"diagnostics":[]},{"mode":"auto","track":1,"spans":0,"bridged":0,"outside":0,"maxErrorNs":0,"referenceOutside":0,"referenceMaxNs":0,"maxMediaLookaheadNs":0,"diagnostics":[]}]))throw Error('saved bridge changed');
for(const x of r)console.log('C545D_SR_BRIDGE_SAVED '+JSON.stringify(x));
const tests=rejectTests(input,bridge);
console.log('C545D_SR_BRIDGE_SAVED_PASS,bridged=40,rejected_tests='+tests.length+',arrival_bound_proven=0,packet_replay=0,publication=0');
