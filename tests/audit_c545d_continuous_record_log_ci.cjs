// Offline continuous-recording numeric log audit; no new measurements.
function auditContinuous(log){
  const arms=[], expected=["queue","trace"];let a=null,passed=0;
  const check=(v,s)=>{if(!v)throw Error(s)};
  for(const raw of log.split(/\r?\n/)){
    const l=raw.replace(/^\d{4}-\d\d-\d\dT\d\d:\d\d:\d\d(?:\.\d+)?Z /,"");let m;
    if((m=/^C545D_RESIDUAL_ARM_BEGIN,mode=(queue|trace)$/.exec(l))){
      check(!a&&m[1]===expected[arms.length],"arm order");a={mode:m[1],config:0,p:[],q:[],net:[],types:new Map(),typeTotal:null,stops:[],done:null,result:null};
    }else if(a&&l==="C545D_CONTINUOUS_CONFIG,cycles=8,interval_ms=15000,split_ns=20000000000"){a.config++;
    }else if(a&&(m=/^C545D_DEFER_RECORD_RESOURCE,index=(\d+),private=(\d+),handles=(\d+),cpu100ns=(\d+),qpc=(\d+),freq=(\d+)$/.exec(l))){
      const [p,h,c,t,f]=m.slice(2).map(BigInt),prev=a.p.at(-1);
      check(+m[1]===a.p.length&&p>0n&&h>0n&&t>0n&&f>0n&&(!prev||(t>prev.t&&c>=prev.c&&f===prev.f)),"resource sequence");
      if(prev&&a.p.length<=8){const dt=Number(t-prev.t)/Number(f);check(dt>=14.9&&dt<=20,"interval");}
      a.p.push({p,h,c,t,f});
    }else if(a&&(m=/^C545D_RESIDUAL_QUEUE_TOTAL,index=(\d+),queues=7,buffers=(\d+),bytes=(\d+)$/.exec(l))){
      check(+m[1]===a.q.length,"queue sequence");a.q.push([+m[2],+m[3]]);
    }else if(a&&(m=/^C545D_RESIDUAL_NET,index=(\d+),counts=(-?\d+(?::-?\d+){10})$/.exec(l))){
      check(+m[1]===a.net.length,"net sequence");a.net.push(m[2].split(":").map(Number));
    }else if(a&&(m=/^C545D_RESIDUAL_TYPE,name=([A-Za-z0-9_]{1,96}),net=(-?\d+)$/.exec(l))){
      check(!a.types.has(m[1])&&+m[2]!==0,"type identity");a.types.set(m[1],+m[2]);
    }else if(a&&(m=/^C545D_RESIDUAL_TYPE_TOTAL,rows=(\d+),net=(-?\d+)$/.exec(l))){
      check(!a.typeTotal,"duplicate total");a.typeTotal=[+m[1],+m[2]];
    }else if(a&&(m=/^C545D_DEFER_RECORD_STOP,stage=(.+)$/.exec(l))){a.stops.push(m[1]);
    }else if(a&&(m=/^C545D_DEFER_RECORD_DONE,cycles=8,closed=(\d+),eos=1,failed=0,cleanup=1,rc=0$/.exec(l))){
      check(a.done===null,"duplicate done");a.done=+m[1];
    }else if(a&&/^C545D_(ROUTE_SCAN,|DEFER_RECORD_BUS_ERROR,)/.test(l)){throw Error("unexpected parser/bus error");
    }else if(a&&(m=/^C545D_CONTINUOUS_RESULT,mode=(queue|trace),live_seconds=([\d.]+),late_private_delta=(-?\d+),late_handles_delta=(-?\d+),after_null_private=(\d+),after_null_handles=(\d+)$/.exec(l))){
      check(!a.result&&m[1]===a.mode&&a.p.length===11,"result coverage");const p=a.p;
      check(+m[2]>=120&&+m[2]<=150&&Math.abs(Number(p[8].t-p[0].t)/Number(p[0].f)-+m[2])<=.001,"elapsed");
      check(p[8].p-p[4].p===BigInt(m[3])&&p[8].h-p[4].h===BigInt(m[4])&&p[10].p===BigInt(m[5])&&p[10].h===BigInt(m[6]),"late/teardown arithmetic");a.result=true;
    }else if(a&&(m=/^C545D_DEFER_RECORD_ARM,defer=1,mode=control,scans=0,work_scans=0,segments=(\d+),duration=([\d.]+),private_delta=(-?\d+),handles_delta=(-?\d+),cpu100ns_delta=(\d+),elapsed=([\d.]+),eos_private=(\d+)$/.exec(l))){
      check(a.result&&a.config===1&&a.done===+m[1]&&+m[1]>=6&&+m[1]<=12&&+m[2]>=125&&+m[2]<=155,"media coverage");
      check(["send_begin|send_return,accepted=1|bus_eos","send_begin|send_return,accepted=0|wait_after_false|bus_eos"].includes(a.stops.join("|")),"EOS");
      const p=a.p;
      check(p[8].p-p[0].p===BigInt(m[3])&&p[8].h-p[0].h===BigInt(m[4])&&p[8].c-p[0].c===BigInt(m[5])&&p[9].p===BigInt(m[7])&&Math.abs(Number(p[8].t-p[0].t)/Number(p[0].f)-+m[6])<=.001,"summary arithmetic");
      check(a.q.length===11&&a.q[10].every(x=>x===0),"queue teardown");
      const trace=a.mode==="trace";
      if(trace)check(a.net.length===11&&a.typeTotal&&a.typeTotal[0]===a.types.size&&a.typeTotal[1]===a.net[10][10]&&[...a.types.values()].reduce((x,y)=>x+y,0)===a.net[10][10],"type totals");
      else check(!a.net.length&&!a.types.size&&!a.typeTotal,"untraced object data");
      const windows=[[0,2],[2,4],[4,6],[6,8],[8,9],[9,10]].map(([i,j])=>({from:i,to:j,seconds:Number(p[j].t-p[i].t)/Number(p[0].f),privateDelta:String(p[j].p-p[i].p),handlesDelta:String(p[j].h-p[i].h),cpuSeconds:Number(p[j].c-p[i].c)/1e7}));
      const live=p.slice(0,9);
      const late=live.slice(4);const min=late.reduce((x,y)=>x.p<y.p?x:y).p,max=late.reduce((x,y)=>x.p>y.p?x:y).p;
      arms.push({mode:a.mode,segments:+m[1],duration:+m[2],windows,latePrivateRange:String(max-min),lateMonotonicNondecreasing:late.every((x,i)=>!i||x.p>=late[i-1].p),privatePoints:p.map(x=>String(x.p)),queueTotals:a.q,objectNetPoints:trace?a.net:null,exactOtherTypes:trace?Object.fromEntries(a.types):null});a=null;
    }else if(l==="C545D_CONTINUOUS_PASS,arms=2,live_seconds_min=120,split_seconds=20,all_fragments_decoded=1,host_tested=0,release_HOLD=1"){check(!a&&arms.length===2,"premature pass");passed++;}
  }
  check(!a&&arms.length===2&&passed===1,"incomplete continuous qualification");
  return {arms,scope:"Two separate processes; tracer changes allocation behavior. Short sampled trends only, no attribution or long-run plateau proof."};
}
if(require.main===module){if(process.argv.length!==3)throw Error('job log path required');console.log(JSON.stringify(auditContinuous(require('node:fs').readFileSync(process.argv[2],'utf8')),null,2));}
module.exports={auditContinuous};
