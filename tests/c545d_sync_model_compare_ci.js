/* CI-only numerical timestamp model comparison, not recorder code. */
(function compare(log){
 const NS=1000000000n,MOD=1n<<32n,B=500000n,E=4000000000000000000n;
 const abs=x=>x<0n?-x:x, wrap=x=>((x%MOD)+MOD)%MOD, delta=(a,b)=>wrap(b-a);
 function check(ok,msg){if(!ok)throw Error(msg)}
 // Trusted domain and valid SR provenance are caller preconditions.
 function map(a,b,t,rate,domain,ssrc,generation){
  if(!domain||a.domain!==domain||b.domain!==domain||a.ssrc!==ssrc||b.ssrc!==ssrc||a.generation!==generation||b.generation!==generation)return null;
  if(a.tick<0n||a.tick>=MOD||b.tick<0n||b.tick>=MOD||t<0n||t>=MOD||a.ntp<=0n||b.ntp<=a.ntp||rate<=0n)return null;
  const span=b.ntp-a.ntp,d=delta(a.tick,b.tick),x=delta(a.tick,t);
  if(span>10n*NS||d===0n||d>=MOD/2n||x>d)return null;
  // Fixture-only rate envelope; not a camera specification.
  if(abs(d*NS-rate*span)*1000000n>rate*span*250n)return null;
  return a.ntp+(x*span+d/2n)/d;
 }
 const tracks=[
 {nom:90000n,actual:90009n,fps:15n,offset:0n,ssrc:101,start:MOD-90000n},
 {nom:90000n,actual:89991n,fps:15n,offset:20000000n,ssrc:102,start:MOD-45000n},
 {nom:8000n,actual:8001n,fps:25n,offset:10000000n,ssrc:103,start:MOD-8000n}];
 const tick=(c,t)=>wrap(c.start+t*c.actual/NS);
 const sr=(c,t)=>({domain:"fixture-clock",ssrc:c.ssrc,generation:1,tick:tick(c,t),ntp:E+t});
 const score=()=>({count:0,missing:0,backward:0,outside:0,max:0n,last:null});
 function add(s,v,truth){if(v===null){s.missing++;return} s.count++;if(s.last!==null&&v<=s.last)s.backward++;s.last=v;const e=abs(v-truth);if(e>s.max)s.max=e;if(e>B)s.outside++;}
 for(const seconds of [30,600]){
  const total=[score(),score(),score()];
  for(let k=0;k<3;k++){
   const c=tracks[k],scores=[score(),score(),score()];
   for(let i=0n;i<BigInt(seconds)*c.fps;i++){
    const t=i*NS/c.fps+c.offset,truth=E+t,interval=t/(5n*NS)*5n*NS;
    // These two observations are proxies, not actual recorder executions.
    const raw=truth+BigInt(k)*20000000n+t*BigInt(k===0?0:k===1?100:-80)/1000000n-(k===0&&i===98n?68314311n:0n);
    const meta=truth+(k===2&&i>=86n&&i<179n?-4779000n:0n);
    const v=map(sr(c,interval),sr(c,interval+5n*NS),tick(c,t),c.nom,"fixture-clock",c.ssrc,1);
    [raw,meta,v].forEach((v,j)=>add(scores[j],v,truth));
   }
   for(let j=0;j<3;j++){const s=scores[j],z=total[j];z.count+=s.count;z.missing+=s.missing;z.backward+=s.backward;z.outside+=s.outside;if(s.max>z.max)z.max=s.max;}
  }
  for(let j=0;j<3;j++){const s=total[j];log(`C545D_SYNC_MODEL_COMPARE,seconds=${seconds},model=${["receiver_pts_proxy","reference_meta_proxy","rtcp_bracket"][j]},rows=${s.count},missing=${s.missing},backward=${s.backward},outside=${s.outside},max_ns=${s.max},synthetic=1,publication=0`);}
  const s=total[2];check(s.count===seconds*55&&!s.missing&&!s.backward&&!s.outside,"candidate truth");
  check(total[0].outside>0&&total[0].backward>0&&total[1].outside>0,"fault coverage");
 }
 const c=tracks[0],a=sr(c,0n),b=sr(c,5n*NS),t=tick(c,2n*NS),d="fixture-clock";
 check(map(a,b,t,c.nom,d,c.ssrc,1)===E+2n*NS,"wrap positive");
 const cases=[
 [a,b,t,c.nom,null,c.ssrc,1],[a,{...b,domain:"other"},t,c.nom,d,c.ssrc,1],
 [a,{...b,ssrc:999},t,c.nom,d,c.ssrc,1],[a,{...b,generation:2},t,c.nom,d,c.ssrc,1],
 [a,b,tick(c,6n*NS),c.nom,d,c.ssrc,1],[a,sr(c,15n*NS),t,c.nom,d,c.ssrc,1],
 [a,{...b,ntp:a.ntp},t,c.nom,d,c.ssrc,1],[a,{...b,ntp:b.ntp+5000000n},t,c.nom,d,c.ssrc,1],
 [a,{...b,tick:a.tick},t,c.nom,d,c.ssrc,1],[a,b,t,c.nom,d,c.ssrc,2],[a,b,MOD,c.nom,d,c.ssrc,1]];
 for(const args of cases)check(map(...args)===null,"negative rejection");
 log(`C545D_SYNC_MODEL_SELFTEST_PASS,positive=1,rejected=${cases.length},actual_recorder_comparison=0,publication=0`);
})(console.log);
