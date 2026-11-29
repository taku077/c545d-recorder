// Offline audit of qualified lifecycle CI numeric logs. No measurement or installation.
function auditLifecycle(log){
 const expected=["queue:1","queue:2","queue:3","trace:1","trace:2","trace:3"];
 const epochs=[],baselines=new Map();let cur=null,pass=0;
 const assert=(v,msg)=>{if(!v)throw Error(msg)};
 const typeNames=["Buffer","Memory","Event","Message","Caps","Sample","BufferList","Query","Pad","BufferPool","other"];
 for(const raw of log.split(/\r?\n/)){
  const l=raw.replace(/^\d{4}-\d\d-\d\dT\d\d:\d\d:\d\d(?:\.\d+)?Z /,"");let m;
  if((m=/^C545D_LIFECYCLE_AUDIT_BEGIN,mode=(queue|trace),epoch=([1-3])$/.exec(l))){
   assert(!cur&&`${m[1]}:${m[2]}`===expected[epochs.length],"epoch order");
   cur={mode:m[1],epoch:+m[2],points:[],queues:[],net:[],types:new Map(),typeTotal:null,summary:null,stops:[],done:null};
  }else if(cur&&(m=/^C545D_DEFER_RECORD_RESOURCE,index=(\d+),private=(\d+),handles=(\d+),cpu100ns=(\d+),qpc=(\d+),freq=(\d+)$/.exec(l))){
   const [p,h,c,t,f]=m.slice(2).map(BigInt),prev=cur.points.at(-1);
   assert(+m[1]===cur.points.length&&p>0n&&h>0n&&f>0n&&(!prev||(t>prev.t&&c>=prev.c&&f===prev.f)),"resource sequence");
   cur.points.push({p,h,c,t,f});
  }else if(cur&&(m=/^C545D_RESIDUAL_QUEUE_TOTAL,index=(\d+),queues=7,buffers=(\d+),bytes=(\d+)$/.exec(l))){
   assert(+m[1]===cur.queues.length,"queue sequence");cur.queues.push([+m[2],+m[3]]);
  }else if(cur&&(m=/^C545D_RESIDUAL_NET,index=(\d+),counts=(-?\d+(?::-?\d+){10})$/.exec(l))){
   assert(+m[1]===cur.net.length,"net sequence");cur.net.push(m[2].split(":").map(Number));
  }else if(cur&&(m=/^C545D_RESIDUAL_TYPE,name=([A-Za-z0-9_]{1,96}),net=(-?\d+)$/.exec(l))){
   assert(!cur.types.has(m[1])&&+m[2]!==0,"type duplicate/zero");cur.types.set(m[1],+m[2]);
  }else if(cur&&(m=/^C545D_RESIDUAL_TYPE_TOTAL,rows=(\d+),net=(-?\d+)$/.exec(l))){
   assert(!cur.typeTotal,"duplicate type total");cur.typeTotal=[+m[1],+m[2]];
  }else if(cur&&(m=/^C545D_DEFER_RECORD_STOP,stage=(.+)$/.exec(l))){cur.stops.push(m[1]);
  }else if(cur&&(m=/^C545D_DEFER_RECORD_DONE,cycles=8,closed=(\d+),eos=1,failed=0,cleanup=1,rc=0$/.exec(l))){
   assert(cur.done===null,"duplicate done");cur.done=+m[1];
  }else if(cur&&l.startsWith("C545D_ROUTE_SCAN,")){throw Error("unexpected AppInfo scan");
  }else if(cur&&(m=/^C545D_LIFECYCLE_EPOCH,mode=(queue|trace),epoch=([1-3]),private=(\d+),handles=(\d+),caps_delta=(-?\d+),other_delta=(-?\d+),trace=([01])$/.exec(l))){
   assert(!cur.summary&&cur.mode===m[1]&&cur.epoch===+m[2]&&cur.points.length===11,"epoch summary coverage");
   const trace=cur.mode==="trace",last=cur.points[10];
   assert(BigInt(m[3])===last.p&&BigInt(m[4])===last.h&&+m[7]===+trace,"teardown mismatch");
   assert(cur.queues.length===11&&cur.queues[10].every(x=>x===0),"queue teardown");
   if(trace){
    assert(cur.net.length===11&&cur.typeTotal&&cur.typeTotal[0]===cur.types.size,"trace coverage");
    assert(cur.net[10][4]===+m[5]&&cur.net[10][10]===+m[6]&&cur.typeTotal[1]===+m[6]&&[...cur.types.values()].reduce((a,b)=>a+b,0)===+m[6],"type reconciliation");
   }else assert(!cur.net.length&&!cur.types.size&&!cur.typeTotal&&+m[5]===0&&+m[6]===0,"untraced data must not be interpreted as zero");
   cur.summary=true;
  }else if(cur&&(m=/^C545D_DEFER_RECORD_ARM,defer=1,mode=control,scans=0,work_scans=0,segments=(\d+),duration=([\d.]+),private_delta=(-?\d+),handles_delta=(-?\d+),cpu100ns_delta=(\d+),elapsed=([\d.]+),eos_private=(\d+)$/.exec(l))){
   assert(cur.summary&&cur.done===+m[1]&&+m[1]>=3&&+m[1]<=12&&+m[2]>=15&&+m[2]<=30,"media coverage");
   assert(["send_begin|send_return,accepted=1|bus_eos","send_begin|send_return,accepted=0|wait_after_false|bus_eos"].includes(cur.stops.join("|")),"EOS");
   const p=cur.points;assert(p[8].p-p[0].p===BigInt(m[3])&&p[8].h-p[0].h===BigInt(m[4])&&p[8].c-p[0].c===BigInt(m[5])&&p[9].p===BigInt(m[7]),"media summary counters");
   assert(Math.abs(Number(p[8].t-p[0].t)/Number(p[0].f)-+m[6])<=.001,"elapsed");
   const prev=epochs.at(-1);if(prev&&prev.mode===cur.mode)assert(p[0].t>BigInt(prev.afterQpc)&&p[0].c>=BigInt(prev.afterCpu),"cross-epoch counters");
   epochs.push({mode:cur.mode,epoch:cur.epoch,privateAfter:p[10].p.toString(),handlesAfter:p[10].h.toString(),afterQpc:p[10].t.toString(),afterCpu:p[10].c.toString(),liveLatePrivateDelta:(p[8].p-p[4].p).toString(),segments:+m[1],netAtTeardown:cur.mode==="trace"?Object.fromEntries(typeNames.map((k,i)=>[k,cur.net[10][i]])):null,exactOtherTypes:cur.mode==="trace"?Object.fromEntries(cur.types):null});cur=null;
  }else if((m=/^C545D_LIFECYCLE_BASELINE,mode=(queue|trace),private_1_to_2=(-?\d+),private_2_to_3=(-?\d+),handles_1_to_2=(-?\d+),handles_2_to_3=(-?\d+)$/.exec(l))){
   const g=epochs.filter(e=>e.mode===m[1]);assert(g.length===3&&!baselines.has(m[1]),"baseline coverage");
   const d=[BigInt(g[1].privateAfter)-BigInt(g[0].privateAfter),BigInt(g[2].privateAfter)-BigInt(g[1].privateAfter),BigInt(g[1].handlesAfter)-BigInt(g[0].handlesAfter),BigInt(g[2].handlesAfter)-BigInt(g[1].handlesAfter)];
   assert(d.every((x,i)=>x===BigInt(m[i+2])),"baseline arithmetic");baselines.set(m[1],d.map(String));
  }else if(l==="C545D_LIFECYCLE_PASS,arms=2,epochs_per_process=3,all_fragments_decoded=1,host_tested=0,release_HOLD=1"){
   assert(epochs.length===6&&baselines.size===2,"premature pass");pass++;
  }
 }
 assert(!cur&&epochs.length===6&&baselines.size===2&&pass===1,"incomplete lifecycle qualification");
 const types=[...new Set(epochs.filter(e=>e.mode==="trace").flatMap(e=>Object.keys(e.exactOtherTypes)))].sort().map(name=>({name,perEpochNet:epochs.filter(e=>e.mode==="trace").map(e=>e.exactOtherTypes[name]??0)}));
 return {epochs,baselines:Object.fromEntries(baselines),types,interpretation:"Per-epoch net activity only. Gaps between tracking windows are unobserved. Queue-only object counts are unavailable. No leak-zero or long-run inference."};
}
if(require.main===module){if(process.argv.length!==3)throw Error('job log path required');console.log(JSON.stringify(auditLifecycle(require('node:fs').readFileSync(process.argv[2],'utf8')),null,2));}
module.exports={auditLifecycle};
