// Offline summary audit of completed endurance CI logs, not a leak-zero gate.
function auditEndurance(log){
 const p=[],q=[],w=[],stops=[];let config=0,begin=0,pass=0,done=null,result=null,arm=null;
 const require=(v,s)=>{if(!v)throw Error(s)};
 const elapsed=(a,b)=>Number(p[b].t-p[a].t)/Number(p[a].f);
 const roundEq=(s,a,b)=>Math.abs(Number(s)-elapsed(a,b))<=0.001;
 for(const raw of log.split(/\r?\n/)){
  const l=raw.replace(/^\d{4}-\d\d-\d\dT\d\d:\d\d:\d\d(?:\.\d+)?Z /,"");let m;
  if(l==="C545D_RESIDUAL_ARM_BEGIN,mode=queue"){require(++begin===1,"arm duplicate");continue}
  if(!begin)continue;
  if(l==="C545D_ENDURANCE_CONFIG,cycles=8,interval_ms=60000,split_ns=60000000000"){require(++config===1,"config duplicate");continue}
  if(/^C545D_(ROUTE_SCAN,|DEFER_RECORD_BUS_ERROR,|RESIDUAL_ARM_FAILURE,|DEFER_RECORD_ARM_FAILURE,|RESIDUAL_ACTIVITY,)/.test(l))throw Error("unexpected scan/error/tracer");
  if((m=/^C545D_DEFER_RECORD_RESOURCE,index=(\d+),private=(\d+),handles=(\d+),cpu100ns=(\d+),qpc=(\d+),freq=(\d+)$/.exec(l))){
   const [mem,h,c,t,f]=m.slice(2).map(BigInt),prev=p.at(-1);
   require(+m[1]===p.length&&p.length<11&&mem>0n&&h>0n&&t>0n&&f>0n&&(!prev||(t>prev.t&&c>=prev.c&&f===prev.f)),"resource sequence");
   if(prev&&p.length<=8){const dt=Number(t-prev.t)/Number(f);require(dt>=59.9&&dt<=65,"checkpoint interval")}
   p.push({mem,h,c,t,f});
  }else if((m=/^C545D_RESIDUAL_QUEUE_TOTAL,index=(\d+),queues=7,buffers=(\d+),bytes=(\d+)$/.exec(l))){
   require(+m[1]===q.length&&q.length<11,"queue sequence");q.push([+m[2],+m[3]]);
  }else if((m=/^C545D_DEFER_RECORD_STOP,stage=(.+)$/.exec(l)))stops.push(m[1]);
  else if((m=/^C545D_DEFER_RECORD_DONE,cycles=8,closed=(\d+),eos=1,failed=0,cleanup=1,rc=0$/.exec(l))){require(done===null,"duplicate done");done=+m[1]}
  else if((m=/^C545D_ENDURANCE_WINDOW,from=(\d+),to=(\d+),seconds=([\d.]+),private_delta=(-?\d+),handles_delta=(-?\d+),cpu100ns_delta=(\d+)$/.exec(l))){
   const i=+m[1],j=+m[2];require(p.length===11&&i===2*w.length&&j===i+2&&j<=8&&roundEq(m[3],i,j),"window coverage");
   require(p[j].mem-p[i].mem===BigInt(m[4])&&p[j].h-p[i].h===BigInt(m[5])&&p[j].c-p[i].c===BigInt(m[6]),"window arithmetic");
   w.push({from:i,to:j,seconds:elapsed(i,j),privateDeltaBytes:m[4],handlesDelta:m[5],cpuSeconds:Number(p[j].c-p[i].c)/1e7,oneLogicalCorePercent:100*Number(p[j].c-p[i].c)/1e7/elapsed(i,j)});
  }else if((m=/^C545D_ENDURANCE_RESULT,mode=queue,live_seconds=([\d.]+),late_private_delta=(-?\d+),late_private_range=(\d+),late_handles_delta=(-?\d+),after_null_private=(\d+),after_null_handles=(\d+)$/.exec(l))){
   require(!result&&p.length===11&&w.length===4&&roundEq(m[1],0,8)&&elapsed(0,8)>=480&&elapsed(0,8)<=510,"result coverage");
   const late=p.slice(4,9),min=late.reduce((a,b)=>a.mem<b.mem?a:b).mem,max=late.reduce((a,b)=>a.mem>b.mem?a:b).mem;
   require(p[8].mem-p[4].mem===BigInt(m[2])&&max-min===BigInt(m[3])&&p[8].h-p[4].h===BigInt(m[4])&&p[10].mem===BigInt(m[5])&&p[10].h===BigInt(m[6]),"result arithmetic");
   result={lateDeltaBytes:m[2],lateRangeBytes:m[3],lateHandlesDelta:m[4],afterNullBytes:m[5],afterNullHandles:m[6],lateMonotonicNondecreasing:late.every((x,i)=>i===0||x.mem>=late[i-1].mem)};
  }else if((m=/^C545D_DEFER_RECORD_ARM,defer=1,mode=control,scans=0,work_scans=0,segments=(\d+),duration=([\d.]+),private_delta=(-?\d+),handles_delta=(-?\d+),cpu100ns_delta=(\d+),elapsed=([\d.]+),eos_private=(\d+)$/.exec(l))){
   require(!arm&&result&&done===+m[1]&&done>=8&&done<=12&&+m[2]>=520&&+m[2]<=580,"media summary");
   require(p[8].mem-p[0].mem===BigInt(m[3])&&p[8].h-p[0].h===BigInt(m[4])&&p[8].c-p[0].c===BigInt(m[5])&&roundEq(m[6],0,8)&&p[9].mem===BigInt(m[7]),"summary arithmetic");arm={segments:done,duration:+m[2]};
  }else if(l==="C545D_ENDURANCE_PASS,arms=1,live_seconds_min=480,split_seconds=60,tracer=0,all_fragments_decoded=1,host_tested=0,release_HOLD=1"){require(arm&&++pass===1,"premature/duplicate pass")}
 }
 require(begin===1&&config===1&&pass===1&&p.length===11&&q.length===11&&q[10].every(x=>x===0)&&w.length===4,"incomplete");
 require(["send_begin|send_return,accepted=1|bus_eos","send_begin|send_return,accepted=0|wait_after_false|bus_eos"].includes(stops.join("|")),"EOS");
 const late=p.slice(4,9);let x=late.map(v=>Number(v.t-late[0].t)/Number(v.f)),y=late.map(v=>Number(v.mem-late[0].mem));const mean=a=>a.reduce((s,v)=>s+v,0)/a.length;let mx=mean(x),my=mean(y),slope=x.reduce((s,v,i)=>s+(v-mx)*(y[i]-my),0)/x.reduce((s,v)=>s+(v-mx)**2,0);
 return {media:arm,windows:w,result,lateDescriptiveSlopeBytesPerSecond:slope,privatePointsBytes:p.map(v=>String(v.mem)),handlePoints:p.map(v=>String(v.h)),queueMaxSampledBytes:Math.max(...q.map(v=>v[1])),interpretation:"Slope is descriptive, not an independent-sample significance test, leak attribution, or daily extrapolation. No object counts measured. Synthetic CI only."};
}
if(require.main===module){if(process.argv.length!==3)throw Error('job log path required');console.log(JSON.stringify(auditEndurance(require('node:fs').readFileSync(process.argv[2],'utf8')),null,2));}
module.exports={auditEndurance};
