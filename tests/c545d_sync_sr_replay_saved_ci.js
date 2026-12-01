// CI-only numeric replay of synthetic loopback observations, not packet replay.
const fs=require('node:fs');
function compare(data){
const rows=t=>data[t],sr=rows("C545D_RECEIVER_SR").filter(x=>x.session==="0"),src=rows("C545D_SOURCE_SR"),recv=rows("C545D_RECEIVER_CLOCK_MARKER"),truth=rows("C545D_SOURCE_PRECISE_ROW"),lat=rows("C545D_SOURCE_CLOCK_LATENCY_JOIN"),settings=rows("C545D_SOURCE_CLOCK_SETTINGS"),events=rows("C545D_SOURCE_LATENCY_EVENT");
const key=x=>[x.track,x.ssrc,x.tick,x.seq].join(":");
const unique=(arr,k)=>{const m=new Map(),bad=new Set();for(const x of arr){const i=k(x);if(m.has(i))bad.add(i);m.set(i,x)}for(const i of bad)m.delete(i);return m};
const tk=unique(truth,key),lk=unique(lat,key),rk=unique(recv,key);
const ns=n=>BigInt(n)*1000000000n/4294967296n;
const d=(a,b)=>(BigInt(a)-BigInt(b)+4294967296n)%4294967296n;
const abs=x=>x<0n?-x:x;
const result=[];
for(const t of ["0","1"]){
const config=settings.filter(x=>x.track===t);
if(config.length!==1||config[0].valid!=="1"||config[0].managers!=="1"||config[0].bin_send!=="1"||config[0].session_send!=="1"||config[0].bin_ntp!=="0"||config[0].session_ntp!=="0")throw Error("clock configuration");
const ss=sr.filter(x=>x.track===t);
let pairs=[];
for(let i=1;i<ss.length;i++){
const p=ss[i-1],q=ss[i];
if(p.ssrc!==q.ssrc)continue;
if(![p,q].every(x=>src.filter(s=>s.track===x.track&&s.ssrc===x.ssrc&&s.tick===x.tick&&s.ntp===x.ntp).length===1))continue;
let dt=d(q.tick,p.tick),dn=ns(q.ntp)-ns(p.ntp);
if(dt<=0n||dt>900000n||dn<=0n)continue;
let numerator=(dn*90000n-dt*1000000000n)*1000000n,denominator=dt*1000000000n;
pairs.push({p,q,dt,dn,ppm:Number(numerator/denominator),rateOK:abs(numerator)<=250n*denominator})
}
let out={mode:data.mode,track:Number(t),receiver:recv.filter(x=>x.track===t).length,observed:0,missingTruth:0,unbracketed:0,rateRejected:0,ambiguous:0,bracket:0,outside:0,max:0,referenceOutside:0,referenceMax:0,pairedReferenceOutside:0,pairedReferenceMax:0,ratePPM:pairs.map(x=>x.ppm)};
for(const x of recv.filter(x=>x.track===t)){
let k=key(x),z=tk.get(k),l=lk.get(k);
if(!rk.has(k)||!z||!l||l.valid!=="1"||!events.some(e=>e.track===t&&e.index===l.events&&e.valid==="1"&&e.ns===l.latency_ns)||BigInt(l.latency_ns)>1000000000n||BigInt(z.high_ns)-BigInt(z.low_ns)!==BigInt(z.bracket_ns)||BigInt(z.bracket_ns)>1000000n){out.missingTruth++;continue}
out.observed++;
const corr=BigInt(l.latency_ns);
function err(v){return Math.max(Number(abs(v-BigInt(z.low_ns))),Number(abs(v-BigInt(z.high_ns))))}
let re=err(BigInt(x.ref_ns)-corr);
out.referenceMax=Math.max(out.referenceMax,re);out.referenceOutside+=Number(re>500000);
let bs=pairs.filter(y=>y.p.ssrc===x.ssrc&&d(x.tick,y.p.tick)<=y.dt);
if(!bs.length){out.unbracketed++;continue}
if(bs.length!==1){out.ambiguous++;continue}
let b=bs[0];
if(!b.rateOK){out.rateRejected++;continue}
out.bracket++;
let pred=ns(b.p.ntp)+b.dn*d(x.tick,b.p.tick)/b.dt-corr,e=err(pred);
out.max=Math.max(out.max,e);out.outside+=Number(e>500000);
out.pairedReferenceMax=Math.max(out.pairedReferenceMax,re);out.pairedReferenceOutside+=Number(re>500000)
}
if(out.receiver!==out.observed+out.missingTruth||out.observed!==out.unbracketed+out.rateRejected+out.ambiguous+out.bracket)throw Error("coverage accounting");
result.push(out)
}
return result
}
const input=JSON.parse(fs.readFileSync(__dirname+'/c545d_sync_sr_replay_saved_ci.json','utf8'));
const result=input.flatMap(compare);
for(const r of result)console.log('C545D_SR_SAVED_REPLAY '+JSON.stringify(r));
const expected=[{"mode":"none","track":0,"receiver":97,"observed":97,"missingTruth":0,"unbracketed":1,"rateRejected":0,"ambiguous":0,"bracket":96,"outside":0,"max":392630,"referenceOutside":0,"referenceMax":398156,"pairedReferenceOutside":0,"pairedReferenceMax":398156,"ratePPM":[89,-1]},{"mode":"none","track":1,"receiver":105,"observed":105,"missingTruth":0,"unbracketed":0,"rateRejected":40,"ambiguous":0,"bracket":65,"outside":0,"max":77233,"referenceOutside":16,"referenceMax":1323423,"pairedReferenceOutside":0,"pairedReferenceMax":77756,"ratePPM":[25,-37,838,-1315,24,-43,6,-10,2]},{"mode":"auto","track":0,"receiver":21,"observed":21,"missingTruth":0,"unbracketed":21,"rateRejected":0,"ambiguous":0,"bracket":0,"outside":0,"max":0,"referenceOutside":0,"referenceMax":104155,"pairedReferenceOutside":0,"pairedReferenceMax":0,"ratePPM":[]},{"mode":"auto","track":1,"receiver":41,"observed":41,"missingTruth":0,"unbracketed":1,"rateRejected":0,"ambiguous":0,"bracket":40,"outside":0,"max":79839,"referenceOutside":0,"referenceMax":79923,"pairedReferenceOutside":0,"pairedReferenceMax":79923,"ratePPM":[1,35,-56]}];
if(JSON.stringify(result)!==JSON.stringify(expected))throw Error('saved replay changed');
if(!result.some(r=>r.rateRejected>0)||!result.some(r=>r.unbracketed>0)||!result.some(r=>r.bracket>0)||result.some(r=>r.outside!==0))throw Error('coverage regression');
console.log('C545D_SR_SAVED_REPLAY_PASS,actual_ci_numeric=1,packet_replay=0,streaming=0,publication=0');
