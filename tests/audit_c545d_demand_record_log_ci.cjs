// Offline audit of existing qualified CI numeric logs; no new measurement.
// Usage: node tests/audit_c545d_demand_record_log_ci.cjs <job-log.txt>
// This compares process counters, not allocation ownership or a leak-zero claim.
function auditRecord(log) {
  const arms=[], expected=["0-control","0-churn","1-churn","1-control"];
  const contrasts=new Map();let current=null,pass=0;
  const fail=s=>{throw Error(s)};
  for(const raw of log.split(/\r?\n/)){
    // Accept actual GitHub job log timestamp or raw marker, not workflow echo.
    const line=raw.replace(/^\d{4}-\d\d-\d\dT\d\d:\d\d:\d\d(?:\.\d+)?Z /,"");
    let m;
    if((m=/^C545D_DEFER_RECORD_BEGIN,defer=([01]),mode=(control|churn)$/.exec(line))){
      if(current||arms.length>=4||`${m[1]}-${m[2]}`!==expected[arms.length])fail("arm order");
      current={key:`${m[1]}-${m[2]}`,p:[],routes:0,workRoutes:0,begin:false,identity:0,done:0,closed:0};
    }else if((m=/^C545D_DEFER_RECORD_RESOURCE,index=(\d+),private=(\d+),handles=(\d+),cpu100ns=(\d+),qpc=(\d+),freq=(\d+)$/.exec(line))){
      if(!current||current.done||+m[1]!==current.p.length||current.p.length>=10)fail("resource coverage");
      const [priv,handles,cpu,qpc,freq]=m.slice(2).map(BigInt),prev=current.p.at(-1);
      if(priv<=0n||handles<=0n||freq<=0n||qpc<=0n||(prev&&(qpc<=prev.qpc||cpu<prev.cpu||freq!==prev.freq)))fail("counter invariant");
      if(current.p.length>0&&!current.begin)fail("work begin missing");
      current.p.push({priv,handles,cpu,qpc,freq});
    }else if(line==="C545D_DEFER_RECORD_IDENTITY,gio=1,glib=1"){
      if(!current||++current.identity!==1||current.p.length)fail("identity");
    }else if(line==="C545D_DEFER_RECORD_WORK_BEGIN"){
      if(!current||current.begin||current.p.length!==1)fail("work gate");current.begin=true;
    }else if(/^C545D_ROUTE_SCAN,seen=\d+,original=\d+,success=\d+,fallback=\d+,match=\d+,mismatch=\d+,parse_ok=\d+,parse_fail=\d+,callbacks=\d+,result=[01]$/.test(line)){
      if(!current||current.done)fail("route order");
      current.routes++;if(current.begin)current.workRoutes++;
    }else if((m=/^C545D_DEFER_RECORD_DONE,cycles=8,closed=(\d+),eos=1,failed=0,cleanup=1,rc=0$/.exec(line))){
      if(!current||current.p.length!==10||current.identity!==1||!current.begin||++current.done!==1)fail("done coverage");
      current.closed=+m[1];
    }else if((m=/^C545D_DEFER_RECORD_ARM,defer=([01]),mode=(control|churn),scans=(\d+),work_scans=(\d+),segments=(\d+),duration=([\d.]+),private_delta=(-?\d+),handles_delta=(-?\d+),cpu100ns_delta=(\d+),elapsed=([\d.]+),eos_private=(\d+)$/.exec(line))){
      if(!current||!current.done||`${m[1]}-${m[2]}`!==current.key)fail("arm summary");
      const p=current.p,delta=(metric,a,b)=>p[b][metric]-p[a][metric];
      if(+m[3]!==current.routes||+m[4]!==current.workRoutes||+m[5]!==current.closed||+m[5]<3||+m[5]>12||+m[6]<15||+m[6]>30||BigInt(m[7])!==delta("priv",0,8)||BigInt(m[8])!==delta("handles",0,8)||BigInt(m[9])!==delta("cpu",0,8)||BigInt(m[11])!==p[9].priv)fail("summary mismatch");
      if(Math.abs(+m[10]-Number(delta("qpc",0,8))/Number(p[0].freq))>0.001)fail("elapsed mismatch");
      current.deltas=Object.fromEntries(["priv","handles","cpu"].map(k=>[k,delta(k,0,8)]));
      current.windows=Object.fromEntries(["priv","handles","cpu"].map(k=>[k,[[0,1],[1,4],[4,8],[8,9]].map(([a,b])=>delta(k,a,b).toString())]));
      current.privatePoints=p.map(x=>x.priv.toString());
      current.elapsed=Number(delta("qpc",0,8))/Number(p[0].freq);
      current.segments=current.closed;current.duration=+m[6];delete current.p;arms.push(current);current=null;
    }else if((m=/^C545D_DEFER_RECORD_CONTRAST,metric=(private|handles|cpu),eager_adjusted=(-?\d+),deferred_adjusted=(-?\d+),difference=(-?\d+)$/.exec(line))){
      if(arms.length!==4||contrasts.has(m[1]))fail("contrast coverage");
      const k=m[1]==="private"?"priv":m[1],e=arms[1].deltas[k]-arms[0].deltas[k],d=arms[2].deltas[k]-arms[3].deltas[k];
      if(BigInt(m[2])!==e||BigInt(m[3])!==d||BigInt(m[4])!==d-e)fail("contrast arithmetic");
      contrasts.set(m[1],{eager:e.toString(),deferred:d.toString(),difference:(d-e).toString()});
    }else if(line==="C545D_DEFER_RECORD_PASS,arms=4,churn_cycles=8,real_TCP_RTSP=1,mp4=1,eos=1,all_fragments_decoded=1,host_tested=0,release_HOLD=1"){
      if(arms.length!==4||contrasts.size!==3)fail("premature pass");pass++;
    }
  }
  if(current||arms.length!==4||pass!==1||contrasts.size!==3||arms[0].routes<1||arms[1].workRoutes<1||arms[2].routes||arms[3].routes)fail("qualification incomplete");
  for(const arm of arms)arm.deltas=Object.fromEntries(Object.entries(arm.deltas).map(([k,v])=>[k,v.toString()]));
  return {windows:[[0,1],[1,4],[4,8],[8,9]],arms,contrasts:Object.fromEntries(contrasts),longRunPlateauProven:false};
}
if (require.main === module) {
  const fs = require('node:fs');
  if (process.argv.length !== 3) throw Error('job log path required');
  console.log(JSON.stringify(auditRecord(fs.readFileSync(process.argv[2], 'utf8')), null, 2));
}
module.exports = {auditRecord};
