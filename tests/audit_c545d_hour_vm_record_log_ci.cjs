// Offline summary audit; does not collect new measurements or prove leak ownership.
function summarizeRegionWindows(p,v,bins,q,firstClosureQpc){
 const kinds=["private","mapped","image","other"];
 const intervals=[];
 for(let i=0;i<10;i++){
  const j=i+1;
  const commit=kinds.map((k,n)=>[k,String(v[j][1+2*n]-v[i][1+2*n])]);
  const reserve=kinds.map((k,n)=>[k,String(v[j][2+2*n]-v[i][2+2*n])]);
  const bytes=Array.from({length:6},(_,n)=>bins[j*6+n][0]-bins[i*6+n][0]);
  const counts=Array.from({length:6},(_,n)=>bins[j*6+n][1]-bins[i*6+n][1]);
  if(bytes.reduce((a,b)=>a+b,0n)!==v[j][1]-v[i][1])throw Error("interval region reconciliation");
  intervals.push({from:i,to:j,seconds:Number(p[j][3]-p[i][3])/Number(p[i][4]),
    privateUsageDelta:String(p[j][0]-p[i][0]),commitDelta:Object.fromEntries(commit),
    reserveDelta:Object.fromEntries(reserve),privateBinBytesDelta:bytes.map(String),
    privateBinRegionCountDelta:counts.map(String),queueBytesDelta:q[j][1]-q[i][1],
    containsFirstRollover:p[i][3]<firstClosureQpc&&firstClosureQpc<=p[j][3]});
 }
 if(intervals.filter(x=>x.containsFirstRollover).length!==1)throw Error("rollover bracket");
 const late=p.slice(4,9).map(x=>x[0]);
 const hi=late.reduce((a,b)=>a>b?a:b),lo=late.reduce((a,b)=>a<b?a:b);
 return {intervals,latePrivateUsageRange:String(hi-lo),
  note:"Interval association is not causation. Region bins can migrate when VirtualQuery boundaries change; reserve is not commit. Rollover is bracketed, not a peak measurement."};
}
function auditHour(log){
 const p=[],v=[],bins=[],q=[],fragments=[],media=[],windows=[],late=new Map(),stops=[];
 let active=false,pass=0,config=0,evidence=0,done=0,gap=null,result=null,arm=null;
 const ok=(x,msg)=>{if(!x)throw Error(msg)};
 const elapsed=(i,j)=>Number(p[j][3]-p[i][3])/Number(p[i][4]);
 for(const raw of log.split(/\r?\n/)){
  const l=raw.replace(/^\d{4}-\d\d-\d\dT\d\d:\d\d:\d\d(?:\.\d+)?Z /,"");let m;
  if(l==="C545D_RESIDUAL_ARM_BEGIN,mode=queue"){ok(!active,"duplicate arm");active=true;continue}
  if(!active)continue;
  if(/^C545D_(ROUTE_SCAN,|DEFER_RECORD_BUS_ERROR,|RESIDUAL_ARM_FAILURE,|DEFER_RECORD_ARM_FAILURE,|RESIDUAL_ACTIVITY,)/.test(l))throw Error("unexpected error/scan/tracer");
  if(l==="C545D_HOUR_CONFIG,cycles=8,interval_ms=480000,split_ns=3600000000000,max_bytes=0"){config++;continue}
  if((m=/^C545D_DEFER_RECORD_RESOURCE,index=(\d+),private=(\d+),handles=(\d+),cpu100ns=(\d+),qpc=(\d+),freq=(\d+)$/.exec(l))){
   const a=m.slice(2).map(BigInt),prev=p.at(-1);
   ok(+m[1]===p.length&&p.length<11&&a[0]>0n&&a[1]>0n&&a[3]>0n&&a[4]>0n&&(!prev||(a[3]>prev[3]&&a[2]>=prev[2]&&a[4]===prev[4])),"resource sequence");p.push(a);
   if(prev&&p.length<=9)ok(elapsed(p.length-2,p.length-1)>=479.9&&elapsed(p.length-2,p.length-1)<=485,"sample interval");
  }else if((m=/^C545D_VM_TOTAL,index=(\d+),regions=(\d+),commit0=(\d+),reserve0=(\d+),commit1=(\d+),reserve1=(\d+),commit2=(\d+),reserve2=(\d+),commit3=(\d+),reserve3=(\d+)$/.exec(l))){
   ok(+m[1]===v.length&&v.length<11&&+m[2]>0&&+m[2]<=1000000,"VM sequence");v.push(m.slice(2).map(BigInt));
  }else if((m=/^C545D_VM_BIN,index=(\d+),bin=(\d+),bytes=(\d+),regions=(\d+)$/.exec(l))){
   ok(+m[1]===Math.floor(bins.length/6)&&+m[2]===bins.length%6&&bins.length<66,"bin sequence");bins.push([BigInt(m[3]),BigInt(m[4])]);
  }else if((m=/^C545D_VM_LATE,kind=(private|mapped|image|other),delta=(-?\d+)$/.exec(l))){ok(!late.has(m[1]),"duplicate VM late");late.set(m[1],BigInt(m[2]));}
  else if(l==="C545D_VM_EVIDENCE,points=11,bins=66,owner_proven=0")evidence++;
  else if((m=/^C545D_RESIDUAL_QUEUE_TOTAL,index=(\d+),queues=7,buffers=(\d+),bytes=(\d+)$/.exec(l))){ok(+m[1]===q.length&&q.length<11,"queue sequence");q.push([+m[2],+m[3]]);}
  else if((m=/^C545D_HOUR_FRAGMENT,ordinal=(\d+),id=(\d+),running_ns=(\d+),duration_ns=(\d+),offset_ns=(\d+),qpc=(\d+)$/.exec(l))){ok(+m[1]===fragments.length+1&&+m[2]===fragments.length&&fragments.length<2,"fragment sequence");fragments.push(m.slice(3).map(BigInt));}
  else if((m=/^C545D_HOUR_BOUNDARY,offset_gap_ns=(-?\d+)$/.exec(l))){ok(gap===null,"duplicate gap");gap=BigInt(m[1]);}
  else if((m=/^C545D_HOUR_MEDIA,ordinal=(\d+),duration=([\d.]+),bytes=(\d+)$/.exec(l))){ok(+m[1]===media.length+1&&media.length<2&&BigInt(m[3])>0n,"media order");media.push({seconds:+m[2],bytes:m[3]});}
  else if((m=/^C545D_DEFER_RECORD_STOP,stage=(.+)$/.exec(l)))stops.push(m[1]);
  else if(l==="C545D_DEFER_RECORD_DONE,cycles=8,closed=2,eos=1,failed=0,cleanup=1,rc=0")done++;
  else if((m=/^C545D_HOUR_WINDOW,from=(\d+),to=(\d+),seconds=([\d.]+),private_delta=(-?\d+),handles_delta=(-?\d+),cpu100ns_delta=(\d+)$/.exec(l))){
   const i=+m[1],j=+m[2];ok(p.length===11&&i===2*windows.length&&j===i+2&&j<=8,"window order");
   ok(Math.abs(+m[3]-elapsed(i,j))<=.001&&p[j][0]-p[i][0]===BigInt(m[4])&&p[j][1]-p[i][1]===BigInt(m[5])&&p[j][2]-p[i][2]===BigInt(m[6]),"window arithmetic");
   windows.push({from:i,to:j,seconds:elapsed(i,j),privateDelta:m[4],handlesDelta:m[5],cpuSeconds:Number(m[6])/1e7,regionPrivateDelta:String(v[j][1]-v[i][1])});
  }else if((m=/^C545D_HOUR_RESULT,live_seconds=([\d.]+),late_private_delta=(-?\d+),late_handles_delta=(-?\d+),after_null_private=(\d+),after_null_handles=(\d+)$/.exec(l))){
   ok(!result&&p.length===11&&Math.abs(+m[1]-elapsed(0,8))<=.001&&elapsed(0,8)>=3840&&elapsed(0,8)<=3880,"result timing");
   ok(p[8][0]-p[4][0]===BigInt(m[2])&&p[8][1]-p[4][1]===BigInt(m[3])&&p[10][0]===BigInt(m[4])&&p[10][1]===BigInt(m[5]),"result arithmetic");result={latePrivateDelta:m[2],lateHandlesDelta:m[3],afterNullPrivate:m[4],afterNullHandles:m[5]};
  }else if((m=/^C545D_DEFER_RECORD_ARM,defer=1,mode=control,scans=0,work_scans=0,segments=2,duration=([\d.]+),private_delta=(-?\d+),handles_delta=(-?\d+),cpu100ns_delta=(\d+),elapsed=([\d.]+),eos_private=(\d+)$/.exec(l))){
   ok(!arm&&result&&+m[1]>=4260&&+m[1]<=4380&&p[8][0]-p[0][0]===BigInt(m[2])&&p[8][1]-p[0][1]===BigInt(m[3])&&p[8][2]-p[0][2]===BigInt(m[4])&&Math.abs(+m[5]-elapsed(0,8))<=.001&&p[9][0]===BigInt(m[6]),"arm arithmetic");arm={duration:+m[1]};
  }else if(l==="C545D_HOUR_PASS,arms=1,live_seconds_min=3840,split_seconds=3600,rollover_while_live=1,tracer=0,all_fragments_decoded=1,host_tested=0,release_HOLD=1"){ok(arm&&++pass===1,"pass order");}
 }
 ok(pass===1&&config===1&&evidence===1&&done===1&&p.length===11&&v.length===11&&bins.length===66&&q.length===11&&q[10].every(x=>x===0)&&windows.length===4&&late.size===4&&media.length===2&&fragments.length===2,"coverage");
 for(let i=0;i<11;i++){let b=bins.slice(6*i,6*i+6);ok(b.reduce((s,x)=>s+x[0],0n)===v[i][1]&&b.reduce((s,x)=>s+x[1],0n)<=v[i][0],"VM arithmetic");}
 const kinds=["private","mapped","image","other"];kinds.forEach((k,i)=>ok(late.get(k)===v[8][1+2*i]-v[4][1+2*i],"VM late arithmetic"));
 const [a,b]=fragments;ok(a[1]>=3595000000000n&&a[1]<=3605000000000n&&b[1]>=655000000000n&&b[1]<=785000000000n&&b[0]>a[0]&&a[3]>p[0][3]&&a[3]<p[8][3]&&b[3]>p[8][3]&&b[3]<=p[9][3],"rollover timing");
 ok(gap===b[2]-a[2]-a[1]&&gap>=-2000000000n&&gap<=2000000000n,"offset gap");
 ok(media[0].seconds>=3595&&media[0].seconds<=3605&&media[1].seconds>=655&&media[1].seconds<=785&&Math.abs(media[0].seconds+media[1].seconds-arm.duration)<=.002,"media duration");
 ok(["send_begin|send_return,accepted=1|bus_eos","send_begin|send_return,accepted=0|wait_after_false|bus_eos"].includes(stops.join("|")),"EOS");
 return {windows,result,media,regionWindows:summarizeRegionWindows(p,v,bins,q,a[3]),lateRegionCommitDelta:Object.fromEntries([...late].map(([k,x])=>[k,String(x)])),lateBinDelta:bins.slice(48,54).map((x,i)=>String(x[0]-bins[24+i][0])),privateCommitMinusPrivateRegionAtSamples:p.map((x,i)=>String(x[0]-v[i][1])),scope:"Nonatomic virtual-region counts; no allocation owner, COW or leak-zero inference. Difference between metrics is descriptive, not unexplained leak bytes."};
}
if(require.main===module){if(process.argv.length!==3)throw Error('job log path required');console.log(JSON.stringify(auditHour(require('node:fs').readFileSync(process.argv[2],'utf8')),null,2));}
module.exports={auditHour};
