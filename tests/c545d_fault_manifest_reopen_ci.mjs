// CI-only read-only verification of a quiescent private fixture after reopening.
// No publication/restart approval, crash durability or concurrent writer guarantee.
import {readFileSync,readdirSync,lstatSync} from 'node:fs';
import {join} from 'node:path';
import {createHash} from 'node:crypto';
function verify(manifest,files){
 const require=(ok,m)=>{if(!ok)throw Error(m)};
 const obj=x=>x!==null&&typeof x==="object"&&!Array.isArray(x);
 const integer=(x,min,max)=>Number.isSafeInteger(x)&&x>=min&&x<=max;
 const sha=x=>typeof x==="string"&&/^[0-9a-f]{64}$/.test(x);
 require(obj(manifest)&&manifest.schema===1&&manifest.scope==="hosted_fixture_only"&&manifest.status==="private_fault_candidate"&&manifest.generation===3,"manifest scope");
 require([manifest.normal_av_pass,manifest.publication,manifest.recovery].every(x=>x===0),"forbidden disposition");
 const phase=manifest.phase,end=manifest.last_audio_end_ns,rows=manifest.fragments;
 require([7,8,9].includes(phase)&&integer(end,1,30000000000)&&Array.isArray(rows)&&(phase===8?rows.length===1:integer(rows.length,2,4)),"manifest inventory");
 require(Array.isArray(files)&&files.length===rows.length,"file census");
 const map=new Map();
 for(const f of files){require(obj(f)&&typeof f.name==="string"&&f.regular===true&&integer(f.size,1,64*1024*1024)&&sha(f.sha256)&&!map.has(f.name),"invalid file");map.set(f.name,f)}
 let offset=0,earlierAudio=false,empty=0,video=0;
 for(let i=0;i<rows.length;i++){
  const row=rows[i],name=`segment-${String(i).padStart(10,"0")}.mp4`;
  require(obj(row)&&row.id===i&&row.name===name&&row.offset_ns===offset&&integer(row.duration_ns,1,30000000000)&&integer(row.video_frames,1,330)&&integer(row.audio_frames,0,2048),"fragment identity");
  require(sha(row.sha256)&&map.get(name)?.sha256===row.sha256,"media digest");
  if(row.audio_frames>0){require(row.observed_status==="av_present_unqualified","audio classification");earlierAudio=true}
  else{require(earlierAudio&&end<=offset&&row.observed_status==="empty_audio_after_last_admitted_end","unresolved empty audio");empty+=row.video_frames}
  video+=row.video_frames;offset+=row.duration_ns;
 }
 require(earlierAudio&&end<=offset,"inconsistent admission end");
 return {status:"private_fault_candidate_reopened",fragments:rows.length,video_frames:video,empty_audio_video_frames:empty,normal_av_pass:0,publication:0,recovery:0};
}
function selftest(){
 const make=()=>({manifest:{schema:1,scope:"hosted_fixture_only",status:"private_fault_candidate",generation:3,phase:7,last_audio_end_ns:3200000000,normal_av_pass:0,publication:0,recovery:0,fragments:[{id:0,name:"segment-0000000000.mp4",offset_ns:0,duration_ns:4000000000,video_frames:60,audio_frames:151,observed_status:"av_present_unqualified",sha256:"a".repeat(64)},{id:1,name:"segment-0000000001.mp4",offset_ns:4000000000,duration_ns:3133333333,video_frames:47,audio_frames:0,observed_status:"empty_audio_after_last_admitted_end",sha256:"b".repeat(64)}]},files:[{name:"segment-0000000000.mp4",regular:true,size:123,sha256:"a".repeat(64)},{name:"segment-0000000001.mp4",regular:true,size:456,sha256:"b".repeat(64)}]});
 let n=0;const check=x=>{if(!x)throw Error("test "+n);n++};
 const x=make();check(verify(x.manifest,x.files).empty_audio_video_frames===47);check(verify(x.manifest,x.files).video_frames===107);
 for(const mutate of [x=>x.files.pop(),x=>x.files.push({...x.files[0]}),x=>x.files[1].sha256="c".repeat(64),x=>x.files[1].regular=false,x=>x.manifest.publication=1,x=>x.manifest.normal_av_pass=1,x=>x.manifest.recovery=1,x=>x.manifest.last_audio_end_ns=4000000001,x=>x.manifest.fragments[1].offset_ns++,x=>x.manifest.fragments[1].name="../other.mp4",x=>x.manifest.fragments[1].observed_status="av_present_unqualified",x=>x.manifest.fragments[0].audio_frames=0,x=>x.manifest.generation=4,x=>x.files[0].size=0]){
  const y=make();mutate(y);let rejected=false;try{verify(y.manifest,y.files)}catch{rejected=true}check(rejected);
 }
 return n;
}
function reopen(root){
 const st=lstatSync(root);if(!st.isDirectory()||st.isSymbolicLink())throw Error('fixture root');
 const path=join(root,'fault-media.candidate.json'),m=lstatSync(path);
 if(!m.isFile()||m.isSymbolicLink()||m.size<1||m.size>65536)throw Error('manifest file');
 const manifest=JSON.parse(readFileSync(path,'utf8'));
 const files=readdirSync(root).filter(x=>/\.mp4$/i.test(x)).map(name=>{
  const p=join(root,name),s=lstatSync(p);
  if(!s.isFile()||s.isSymbolicLink()||s.size<1||s.size>64*1024*1024)throw Error('media file');
  return {name,regular:true,size:s.size,sha256:createHash('sha256').update(readFileSync(p)).digest('hex')};
 });
 return verify(manifest,files);
}
try{if(process.argv[2]==='--selftest')console.log('C545D_FAULT_REOPEN_SELFTEST_PASS,checks='+selftest());else if(process.argv.length===3)console.log(JSON.stringify(reopen(process.argv[2])));else throw Error('fixture directory required');}catch(e){console.error(e.message);process.exitCode=1;}
