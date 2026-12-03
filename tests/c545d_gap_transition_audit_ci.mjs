// Offline audit for one-graph segment transition; historical fixture only.
import {readFileSync} from 'node:fs';
function bounds(side){
 const pivot=side?42:38,base=side?28890028n:9768580n;
 const pts=id=>base+BigInt(Math.min(id,pivot))*66666666n+(BigInt(Math.max(0,id-pivot))*1000000000n+BigInt(side?(id===43?15:0):14))/15n;
 return [Number(pts(0)+BigInt(side?69:70)*1000000000n/15n),Number(pts(90)+16n*1000000000n/15n)];
}
function audit(log){
 const rows=new Map();let summary=null;
 for(const raw of log.split(/\r?\n/)){
  const l=raw.replace(/^\d{4}-\d\d-\d\dT\d\d:\d\d:\d\d\.\d+Z /,"");let m;
  if((m=/^C545D_GAP_TRANSITION,side=([01]),mode=([0-3]),stable=([01]),total=(\d+),missing=(\d+),duplicates=(\d+),invalid=(\d+),segments=(\d+),eos=([01]),gap=([01]),end0=(\d+),end1=(\d+),pass=([01]),publication=0$/.exec(l))){
   const [side,mode,stable,total,missing,dup,invalid,segments,eos,gap,end0,end1,pass]=m.slice(1).map(Number);
   const key=`${side}:${mode}`,n=side?85:86;
   if(rows.has(key)||![total,missing,dup,invalid,segments,end0,end1].every(Number.isSafeInteger)||total>330||missing>n||dup>330||segments>total||total!==n-missing+dup)throw Error("invalid census "+key);
   const [want0,want1]=bounds(side);
   const expected=Number(stable===1&&eos===1&&segments===2&&invalid===0&&missing===0&&dup===0&&gap===1&&end0===want0&&end1===want1);
   if(pass!==expected)throw Error("incorrect pass "+key);
   rows.set(key,{side,mode,stable,total,missing,dup,invalid,segments,eos,gap,end0,end1,pass});
  }else if((m=/^C545D_GAP_TRANSITION_COMPLETE,trials_completed=(\d+),left_mask=(\d+),right_mask=(\d+),common_mask=(\d+),publication=0$/.exec(l))){
   if(summary)throw Error("duplicate summary");summary=m.slice(1).map(Number);
  }else if(/^C545D_GAP_TRANSITION(?:_COMPLETE)?,/.test(l))throw Error("malformed transition");
 }
 if(rows.size!==8||!summary)throw Error("incomplete matrix");
 let trials=0,masks=[0,0];
 for(let side=0;side<2;side++)for(let mode=0;mode<4;mode++){
  const row=rows.get(`${side}:${mode}`);if(!row)throw Error("missing row");
  if(row.stable)trials+=10;if(row.pass)masks[side]|=1<<mode;
 }
 if(summary[0]!==trials||summary[1]!==masks[0]||summary[2]!==masks[1]||summary[3]!==(masks[0]&masks[1]))throw Error("summary mismatch");
 return {stableTrials:trials,commonMask:summary[3],rows:[...rows.values()],publication:0};
}
function selftest(){
 const rows=[];
 for(let side=0;side<2;side++)for(let mode=0;mode<4;mode++){
  const n=side?85:86,[end0,end1]=bounds(side),pass=mode===3?1:0;
  rows.push(`C545D_GAP_TRANSITION,side=${side},mode=${mode},stable=1,total=${n+(pass?0:1)},missing=0,duplicates=${pass?0:1},invalid=0,segments=2,eos=1,gap=1,end0=${end0},end1=${end1},pass=${pass},publication=0`);
 }
 rows.push("C545D_GAP_TRANSITION_COMPLETE,trials_completed=80,left_mask=8,right_mask=8,common_mask=8,publication=0");
 const log=rows.join("\n");let checks=0;const check=x=>{if(!x)throw Error("selftest "+checks);checks++};
 const bad=l=>{let rejected=false;try{audit(l)}catch{rejected=true}check(rejected)};
 check(audit(log).commonMask===8);check(audit(log).stableTrials===80);check(audit(rows.map(x=>"2026-12-03T08:42:51.1234567Z "+x).join("\r\n")).rows.length===8);
 bad(rows.slice(1).join("\n"));bad(log+"\n"+rows[0]);bad(log.replace("common_mask=8","common_mask=0"));bad(log.replace("trials_completed=80","trials_completed=70"));
 bad(log.replace("pass=1","pass=0"));bad(log.replace("total=87","total=88"));bad(log.replace("end0=4676435246,end1=7076435221,pass=1","end0=4676435247,end1=7076435221,pass=1"));
 const partial=rows.map((x,i)=>i===0?x.replace("stable=1","stable=0"):x).join("\n").replace("trials_completed=80","trials_completed=70");
 check(audit(partial).stableTrials===70);
 return checks;
}
try { if(process.argv[2]==='--selftest') console.log('C545D_TRANSITION_AUDIT_SELFTEST_PASS,checks='+selftest()); else console.log(JSON.stringify(audit(readFileSync(0,'utf8')))); } catch(e) { console.error(e.message); process.exitCode=1; }
