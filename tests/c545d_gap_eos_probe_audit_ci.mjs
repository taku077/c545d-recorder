// Offline diagnostic log audit only; no camera, no GStreamer state or production policy.
// Run: node tests/c545d_gap_eos_probe_audit_ci.mjs --selftest
// Or feed completed hosted job log on stdin. Reject incomplete/invalid evidence.
import {readFileSync} from 'node:fs';
// Independently reconstruct the frozen input coordinates with integer arithmetic.
function expectedBounds(side){
  if(side!==0&&side!==1)throw Error('side');
  const pivot=side?42:38,base=side?28890028n:9768580n;
  function pts(id){return base+BigInt(Math.min(id,pivot))*66666666n+
    (BigInt(Math.max(0,id-pivot))*1000000000n+BigInt(side?(id===43?15:0):14))/15n;}
  return [[0,side?69:70],[90,106]].map(([lo,hi])=>{
    const first=pts(lo),last=pts(hi-1),stop=first+BigInt(hi-lo)*1000000000n/15n;
    return {count:hi-lo,first:Number(first),last:Number(last),stop:Number(stop),inputEnd:Number(last+66666666n),delta:Number(stop-last-66666666n)};
  });
}
function audit(log) {
  const matrix=new Map(), probes=new Map(), details=new Map(), bounded=new Map();
  let summary=null, trials=0;
  const fail=(m)=>{throw Error(m)};
  function add(map,k,v){if(map.has(k))fail("duplicate "+k);map.set(k,v)}
  for(const raw of log.split(/\r?\n/)){
    // Accept plain numeric test output or GitHub's ISO timestamp prefix only.
    const line=raw.replace(/^\d{4}-\d\d-\d\dT\d\d:\d\d:\d\d\.\d+Z /,"");
    let m;
    if((m=/^C545D_GAP_REPLAY,side=([01]),mode=([0-9]),repeat=10,output=(\d+),missing=(\d+),last_missing_id=(\d+),duplicates=(\d+),max_gap_ns=(\d+),publication=0$/.exec(line))){
      const [,side,mode,output,missing,last,dup,gap]=m;
      add(matrix,`${side}:${mode}`,{output:+output,missing:+missing,last:+last,dup:+dup,gap:+gap});
    }else if((m=/^C545D_GAP_EOS_PROBE,side=([01]),mode=([0-9]),events=(\d+),pre=(\d+),post=(\d+),matched=1,publication=0$/.exec(line))){
      const [,side,mode,events,pre,post]=m;
      add(probes,`${side}:${mode}`,{events:+events,pre:+pre,post:+post});
    }else if((m=/^C545D_GAP_DUP_DETAIL,side=([01]),mode=([4-9]),epoch=([01]),row=(\d+),id=(\d+),pts_ns=(\d+),after_sink_eos=([01]),publication=0$/.exec(line))){
      const [,side,mode,epoch,row,id,pts,after]=m;
      const key=`${side}:${mode}`;
      if(!details.has(key))details.set(key,[]);
      details.get(key).push({epoch:+epoch,row:+row,id:+id,pts:+pts,after:+after});
    }else if((m=/^C545D_GAP_BOUNDED,side=([01]),mode=([89]),segments=(\d+),invalid_segments=(\d+),end_matches=(\d+),grid_invalid=(\d+),stop0=(\d+),end0=(\d+),stop1=(\d+),end1=(\d+),publication=0$/.exec(line))){
      const [,side,mode,...fields]=m;add(bounded,`${side}:${mode}`,fields.map(Number));
    }else if((m=/^C545D_GAP_COMPARISON_COMPLETE,trials=(160|200),baseline_ok=([01]),left_mask=(\d+),right_mask=(\d+),common_mask=(\d+),publication=0$/.exec(line))){
      if(summary)fail("duplicate summary");
      trials=Number(m[1]);summary=m.slice(2).map(Number);
    }else if(/^C545D_GAP_(?:REPLAY|EOS_PROBE|DUP_DETAIL|BOUNDED|COMPARISON_COMPLETE|PROBE_INVALID),/.test(line)){
      fail("malformed or invalid diagnostic: "+line.slice(0,120));
    }
  }
  const modes=trials/20;
  if(![8,10].includes(modes)||matrix.size!==modes*2||probes.size!==modes*2||bounded.size!==(modes===10?4:0)||!summary||summary[0]!==1)fail("missing/failed matrix evidence");
  const result=[];
  let masks=[0,0];
  for(let side=0;side<2;side++)for(let mode=0;mode<modes;mode++){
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
    let boundaryOk=true;
    if(mode>=8){const b=bounded.get(key);if(!b||b.some(x=>!Number.isSafeInteger(x)||x<0))fail('invalid boundary '+key);
      const [segments,invalid,ends,grid,stop0,end0,stop1,end1]=b;
      if(segments>2||ends>2||stop0<=0||stop1<=stop0||(ends===2&&(stop0!==end0||stop1!==end1)))fail('inconsistent boundary '+key);
      const expected=expectedBounds(side);
      if(stop0!==expected[0].stop||stop1!==expected[1].stop)fail('wrong independently reconstructed stop '+key);
      boundaryOk=segments===2&&invalid===0&&ends===2&&grid===0;
      if(boundaryOk&&v.output!==expected[0].count+expected[1].count)fail('wrong bounded output count '+key);
    }
    if(v.missing===0&&v.dup===0&&v.gap>300000000&&boundaryOk)masks[side]|=1<<mode;
  }
  if(summary[1]!==masks[0]||summary[2]!==masks[1]||summary[3]!==(masks[0]&masks[1]))fail("candidate mask mismatch");
  return {trials,splitDuplicateGroups:result,bounded:[...bounded.entries()],commonMask:summary[3],publication:0};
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
  const extension=[];
  for(let side=0;side<2;side++)for(let mode=8;mode<10;mode++){
    const [a,b]=expectedBounds(side),output=a.count+b.count;
    extension.push(`C545D_GAP_REPLAY,side=${side},mode=${mode},repeat=10,output=${output},missing=0,last_missing_id=106,duplicates=0,max_gap_ns=1400000000,publication=0`);
    extension.push(`C545D_GAP_EOS_PROBE,side=${side},mode=${mode},events=2,pre=${output-1},post=1,matched=1,publication=0`);
    extension.push(`C545D_GAP_BOUNDED,side=${side},mode=${mode},segments=2,invalid_segments=0,end_matches=2,grid_invalid=0,stop0=${a.stop},end0=${a.stop},stop1=${b.stop},end1=${b.stop},publication=0`);
  }
  const extended=lines.slice(0,-1).concat(extension,'C545D_GAP_COMPARISON_COMPLETE,trials=200,baseline_ok=1,left_mask=768,right_mask=768,common_mask=768,publication=0').join('\n');
  check(audit(extended).commonMask===768);check(audit(extended).bounded.length===4);
  bad(extended.replace(/C545D_GAP_BOUNDED[^\n]+\n/,''));bad(extended.replace('end1=7076435221','end1=7076435222'));bad(extended.replace('grid_invalid=0','grid_invalid=1'));
  bad(extended.replace('stop1=7076435221,end1=7076435221','stop1=7076435222,end1=7076435222'));
  check(expectedBounds(0)[0].delta===25&&expectedBounds(1)[0].delta===29);
  check(expectedBounds(0)[1].delta===0&&expectedBounds(1)[1].delta===0);
  return count;
}
try { if(process.argv[2]==='--selftest') console.log('C545D_GAP_EOS_AUDIT_SELFTEST_PASS,checks='+selftest(audit)); else console.log(JSON.stringify(audit(readFileSync(0,'utf8')))); } catch(e) { console.error(e.message); process.exitCode=1; }
