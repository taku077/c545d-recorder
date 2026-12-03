// Offline diagnostic log audit only; no camera, no GStreamer state or production policy.
// Run: node tests/c545d_gap_eos_probe_audit_ci.mjs --selftest
// Or feed completed hosted job log on stdin. Reject incomplete/invalid evidence.
import {readFileSync} from 'node:fs';
function audit(log) {
  const matrix=new Map(), probes=new Map(), details=new Map();
  let summary=null;
  const fail=(m)=>{throw Error(m)};
  function add(map,k,v){if(map.has(k))fail("duplicate "+k);map.set(k,v)}
  for(const raw of log.split(/\r?\n/)){
    // Accept plain numeric test output or GitHub's ISO timestamp prefix only.
    const line=raw.replace(/^\d{4}-\d\d-\d\dT\d\d:\d\d:\d\d\.\d+Z /,"");
    let m;
    if((m=/^C545D_GAP_REPLAY,side=([01]),mode=([0-7]),repeat=10,output=(\d+),missing=(\d+),last_missing_id=(\d+),duplicates=(\d+),max_gap_ns=(\d+),publication=0$/.exec(line))){
      const [,side,mode,output,missing,last,dup,gap]=m;
      add(matrix,`${side}:${mode}`,{output:+output,missing:+missing,last:+last,dup:+dup,gap:+gap});
    }else if((m=/^C545D_GAP_EOS_PROBE,side=([01]),mode=([0-7]),events=(\d+),pre=(\d+),post=(\d+),matched=1,publication=0$/.exec(line))){
      const [,side,mode,events,pre,post]=m;
      add(probes,`${side}:${mode}`,{events:+events,pre:+pre,post:+post});
    }else if((m=/^C545D_GAP_DUP_DETAIL,side=([01]),mode=([4-7]),epoch=([01]),row=(\d+),id=(\d+),pts_ns=(\d+),after_sink_eos=([01]),publication=0$/.exec(line))){
      const [,side,mode,epoch,row,id,pts,after]=m;
      const key=`${side}:${mode}`;
      if(!details.has(key))details.set(key,[]);
      details.get(key).push({epoch:+epoch,row:+row,id:+id,pts:+pts,after:+after});
    }else if((m=/^C545D_GAP_COMPARISON_COMPLETE,trials=160,baseline_ok=([01]),left_mask=(\d+),right_mask=(\d+),common_mask=(\d+),publication=0$/.exec(line))){
      if(summary)fail("duplicate summary");
      summary=m.slice(1).map(Number);
    }else if(/^C545D_GAP_(?:REPLAY|EOS_PROBE|DUP_DETAIL|COMPARISON_COMPLETE|PROBE_INVALID),/.test(line)){
      fail("malformed or invalid diagnostic: "+line.slice(0,120));
    }
  }
  if(matrix.size!==16||probes.size!==16||!summary||summary[0]!==1)fail("missing/failed matrix evidence");
  const result=[];
  let masks=[0,0];
  for(let side=0;side<2;side++)for(let mode=0;mode<8;mode++){
    const key=`${side}:${mode}`, v=matrix.get(key), p=probes.get(key), d=details.get(key)||[];
    if(!v||!p||!Number.isSafeInteger(v.gap)||v.output<1||v.output>330||v.missing>106||v.dup>=v.output||p.events!==(mode>=4?2:1)||p.pre+p.post!==v.output)fail("invalid totals "+key);
    if(mode<4)continue;
    const ids=new Map(), seenRows=new Set();let prev=-1, prevPts=-1, prevEpoch=0, after=0;
    for(const x of d){
      if(!Number.isSafeInteger(x.pts)||x.row>=v.output||seenRows.has(x.row)||x.row<=prev||x.pts<=prevPts||x.epoch<prevEpoch||x.id>=106||x.id<(x.epoch?90:0)||(!x.epoch&&x.id>(side?68:69)))fail("invalid duplicate detail "+key);
      if(x.epoch!==prevEpoch)after=0;
      if(x.after<after)fail("EOS reversal "+key);
      prev=x.row;prevPts=x.pts;prevEpoch=x.epoch;after=x.after;seenRows.add(x.row);
      if(!ids.has(x.id))ids.set(x.id,[]);
      ids.get(x.id).push(x);
    }
    let count=0;
    for(const [id,arr] of ids){
      if(arr.length<2||arr.some(x=>x.epoch!==arr[0].epoch))fail("incomplete duplicate group "+key);
      count+=arr.length-1;
      result.push({side,mode,id,epoch:arr[0].epoch,occurrences:arr.length,pre:arr.filter(x=>x.after===0).length,post:arr.filter(x=>x.after===1).length,rows:arr.map(x=>x.row),pts:arr.map(x=>x.pts)});
    }
    if(count!==v.dup||d.filter(x=>x.after===0).length>p.pre||d.filter(x=>x.after===1).length>p.post)fail("duplicate census mismatch "+key);
    if(v.missing===0&&v.dup===0&&v.gap>300000000)masks[side]|=1<<mode;
  }
  if(summary[1]!==masks[0]||summary[2]!==masks[1]||summary[3]!==(masks[0]&masks[1]))fail("candidate mask mismatch");
  return {trials:160,splitDuplicateGroups:result,commonMask:summary[3],publication:0};
}
function selftest(audit){
  const lines=[];
  for(let s=0;s<2;s++)for(let m=0;m<8;m++){
    const split=m>=4, gap=m===0?66666667:1400000000;
    const output=split?87:106;
    lines.push(`C545D_GAP_REPLAY,side=${s},mode=${m},repeat=10,output=${output},missing=0,last_missing_id=106,duplicates=${split?1:0},max_gap_ns=${gap},publication=0`);
    lines.push(`C545D_GAP_EOS_PROBE,side=${s},mode=${m},events=${split?2:1},pre=${output-1},post=1,matched=1,publication=0`);
    if(split)for(let j=0;j<2;j++)lines.push(`C545D_GAP_DUP_DETAIL,side=${s},mode=${m},epoch=1,row=${85+j},id=105,pts_ns=${7000000000+66666666*j},after_sink_eos=${j},publication=0`);
  }
  lines.push("C545D_GAP_COMPARISON_COMPLETE,trials=160,baseline_ok=1,left_mask=0,right_mask=0,common_mask=0,publication=0");
  const log=lines.join("\n");let count=0;
  const check=(cond)=>{if(!cond)throw Error("selftest "+count);count++};
  const bad=(s)=>{let rejected=false;try{audit(s)}catch{rejected=true}check(rejected)};
  const v=audit(log);check(v.splitDuplicateGroups.length===8);check(v.splitDuplicateGroups.every(x=>x.pre===1&&x.post===1));check(audit(log.split("\n").map(l=>"2026-12-03T08:29:39.1234567Z "+l).join("\r\n")).commonMask===0);
  bad(log.replace(/C545D_GAP_EOS_PROBE[^\n]+\n/,""));bad(log.replace(/C545D_GAP_DUP_DETAIL[^\n]+\n/,""));bad(log.replace("matched=1","matched=0"));bad(log.replace("events=2","events=1"));bad(log.replace("common_mask=0","common_mask=16"));bad(log.replace("after_sink_eos=0","after_sink_eos=1").replace("after_sink_eos=1,publication=0\nC545D_GAP_DUP_DETAIL,side=0,mode=4,epoch=1,row=86,id=105,pts_ns=7066666666,after_sink_eos=1","after_sink_eos=1,publication=0\nC545D_GAP_DUP_DETAIL,side=0,mode=4,epoch=1,row=86,id=105,pts_ns=7066666666,after_sink_eos=0"));bad(log+"\n"+lines[0]);bad(log.replace("row=86,id=105","row=85,id=105"));bad(log.replace("baseline_ok=1","baseline_ok=0"));bad(log.replace("pts_ns=7000000000","pts_ns=9007199254740993"));
  return count;
}
try { if(process.argv[2]==='--selftest') console.log('C545D_GAP_EOS_AUDIT_SELFTEST_PASS,checks='+selftest(audit)); else console.log(JSON.stringify(audit(readFileSync(0,'utf8')))); } catch(e) { console.error(e.message); process.exitCode=1; }
