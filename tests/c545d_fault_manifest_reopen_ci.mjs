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
 require(obj(manifest)&&[2,3,4].includes(manifest.schema)&&manifest.scope==="hosted_fixture_only"&&manifest.status==="private_fault_candidate"&&manifest.generation===3,"manifest scope");
 require([manifest.normal_av_pass,manifest.publication,manifest.recovery].every(x=>x===0),"forbidden disposition");
 const phase=manifest.phase,end=manifest.last_audio_end_ns,rows=manifest.fragments;
 const editMode=manifest.schema===4,trackMode=manifest.schema===3||editMode;
 require(trackMode?manifest.track_continuity_retention===(editMode?2:1)&&[7,9].includes(phase):manifest.track_continuity_retention===undefined,"track retention scope");
 require(editMode===Object.hasOwn(manifest,"edit_rounding"),"edit retention scope");
 function verifyEdit(row,v,a){
  const p=manifest.edit_rounding;
  require(obj(p)&&Object.keys(p).sort().join(",")==="empty_ticks,first_admitted_audio_ns,media_ticks,movie_timescale","edit proof schema");
  require(p.movie_timescale===3000&&integer(p.empty_ticks,0,3000)&&integer(p.media_ticks,1,90000)&&integer(p.first_admitted_audio_ns,0,999999999)&&(p.empty_ticks>0||p.first_admitted_audio_ns===0),"edit proof bounds");
  const s=BigInt(p.movie_timescale),e=BigInt(p.empty_ticks),m=BigInt(p.media_ticks),f=BigInt(p.first_admitted_audio_ns),N=1000000000n;
  const abs=x=>x<0n?-x:x;
  require(e===(2n*f*s+N)/(2n*N),"edit rounding");
  require(row.offset_ns===0&&a&&v.first_ns===0&&a.end_ns>v.end_ns,"edit scope");
  require(abs(BigInt(a.first_ns)*s-e*N)<=s&&abs(BigInt(a.end_ns)*s-(e+m)*N)<=s&&abs((BigInt(row.duration_ns)-f)*s-m*N)<=s,"edit endpoints");
 }
 require([7,8,9].includes(phase)&&integer(end,1,30000000000)&&Array.isArray(rows)&&(phase===8?rows.length===1:integer(rows.length,2,4)),"manifest inventory");
 require(Array.isArray(files)&&files.length===rows.length,"file census");
 const map=new Map();
 for(const f of files){require(obj(f)&&typeof f.name==="string"&&f.regular===true&&integer(f.size,1,64*1024*1024)&&sha(f.sha256)&&!map.has(f.name),"invalid file");map.set(f.name,f)}
 function span(s){
  require(obj(s)&&Object.keys(s).sort().join(",")==="end_ns,first_ns,internal_gap_ns,internal_overlap_ns","decoded span schema");
  require(Object.values(s).every(v=>integer(v,0,60000000000))&&s.first_ns<s.end_ns,"decoded span range");
  require(s.internal_gap_ns<=s.end_ns-s.first_ns&&s.internal_overlap_ns<=s.end_ns-s.first_ns,"decoded span continuity");
  return s;
 }
 let offset=0,earlierAudio=false,empty=0,video=0,tailNs=0,previous=null,nonadjacent=false,lastAudio=null,suffix=false;
 for(let i=0;i<rows.length;i++){
  const row=rows[i],name=`segment-${String(i).padStart(10,"0")}.mp4`;
  require(obj(row)&&row.id===i&&row.name===name&&integer(row.offset_ns,0,29999999999)&&(trackMode?(i===0?row.offset_ns===0:row.offset_ns>previous.offset_ns):row.offset_ns===offset)&&integer(row.duration_ns,1,30000000000)&&integer(row.video_frames,1,330)&&integer(row.audio_frames,0,2048),"fragment identity");
  if(trackMode){nonadjacent ||= row.offset_ns!==offset;offset=row.offset_ns}
  require(sha(row.sha256)&&map.get(name)?.sha256===row.sha256,"media digest");
  if(row.audio_frames>0){require(row.observed_status==="av_present_unqualified","audio classification");earlierAudio=true}
  else{require(earlierAudio&&end<=offset&&row.observed_status==="empty_audio_after_last_admitted_end","unresolved empty audio");empty+=row.video_frames}
  const v=span(row.decoded_video),a=row.audio_frames?span(row.decoded_audio):null;
  require(row.audio_frames||row.decoded_audio===null,"empty audio span");
  require(integer(row.admitted_audio_intersections,0,2048)&&(row.audio_frames||row.admitted_audio_intersections===0),"audio intersections");
  const delta=a?v.end_ns-a.end_ns:null;
  require(row.decoded_endpoint_delta_ns===delta,"endpoint delta");
  const tail=a?Math.max(0,v.end_ns-Math.max(v.first_ns,a.end_ns)):v.end_ns-v.first_ns;
  require(row.video_after_audio_end_ns===tail,"video after audio end");
  if(trackMode){
   require(v.first_ns===offset&&[v,a].filter(Boolean).every(t=>t.internal_gap_ns===0&&t.internal_overlap_ns===0),"track continuity inventory");
   if(editMode){
    if(i===0)verifyEdit(row,v,a);
    else require(Math.abs(Math.max(v.end_ns,a?.end_ns??0)-(offset+row.duration_ns))<=1,"aggregate end unexplained");
    if(previous)require(previous.decoded_video.end_ns===v.first_ns,"video boundary");
    if(a){require(!suffix&&(!lastAudio||lastAudio.end_ns===a.first_ns),"audio boundary");lastAudio=a}
    else{require(lastAudio&&end<=lastAudio.end_ns&&lastAudio.end_ns<=offset&&end<=offset&&row.admitted_audio_intersections===0,"empty terminal suffix");suffix=true}
   }else{
    require(a,"track continuity inventory");
    require(Math.abs(Math.max(v.end_ns,a.end_ns)-(offset+row.duration_ns))<=1,"aggregate end unexplained");
    if(previous)require(previous.decoded_video.end_ns===v.first_ns&&previous.decoded_audio.end_ns===a.first_ns,"track boundary");
   }
   previous=row;
  }
  tailNs+=tail;
  video+=row.video_frames;offset+=row.duration_ns;
 }
 require(earlierAudio&&end<=offset,"inconsistent admission end");
 if(trackMode)require(nonadjacent&&end<=(editMode?lastAudio:previous.decoded_audio).end_ns,"track retention evidence");
 return {status:"private_fault_candidate_reopened",fragments:rows.length,video_frames:video,empty_audio_video_frames:empty,video_after_audio_end_ns:tailNs,normal_av_pass:0,publication:0,recovery:0};
}
function selftest(){
 const make=()=>({manifest:{schema:2,scope:"hosted_fixture_only",status:"private_fault_candidate",generation:3,phase:7,last_audio_end_ns:3200000000,normal_av_pass:0,publication:0,recovery:0,fragments:[{id:0,name:"segment-0000000000.mp4",offset_ns:0,duration_ns:4000000000,video_frames:60,audio_frames:151,observed_status:"av_present_unqualified",sha256:"a".repeat(64),decoded_video:{first_ns:0,end_ns:4000000000,internal_gap_ns:0,internal_overlap_ns:0},decoded_audio:{first_ns:0,end_ns:3200000000,internal_gap_ns:0,internal_overlap_ns:0},admitted_audio_intersections:151,decoded_endpoint_delta_ns:800000000,video_after_audio_end_ns:800000000},{id:1,name:"segment-0000000001.mp4",offset_ns:4000000000,duration_ns:3133333333,video_frames:47,audio_frames:0,observed_status:"empty_audio_after_last_admitted_end",sha256:"b".repeat(64),decoded_video:{first_ns:4000000000,end_ns:7133333333,internal_gap_ns:0,internal_overlap_ns:0},decoded_audio:null,admitted_audio_intersections:0,decoded_endpoint_delta_ns:null,video_after_audio_end_ns:3133333333}]},files:[{name:"segment-0000000000.mp4",regular:true,size:123,sha256:"a".repeat(64)},{name:"segment-0000000001.mp4",regular:true,size:456,sha256:"b".repeat(64)}]});
 let n=0;const check=x=>{if(!x)throw Error("test "+n);n++};
 const x=make();check(verify(x.manifest,x.files).empty_audio_video_frames===47);check(verify(x.manifest,x.files).video_frames===107);check(verify(x.manifest,x.files).video_after_audio_end_ns===3933333333);
 for(const mutate of [x=>x.files.pop(),x=>x.files.push({...x.files[0]}),x=>x.files[1].sha256="c".repeat(64),x=>x.files[1].regular=false,x=>x.manifest.publication=1,x=>x.manifest.normal_av_pass=1,x=>x.manifest.recovery=1,x=>x.manifest.last_audio_end_ns=4000000001,x=>x.manifest.fragments[1].offset_ns++,x=>x.manifest.fragments[1].name="../other.mp4",x=>x.manifest.fragments[1].observed_status="av_present_unqualified",x=>x.manifest.fragments[0].audio_frames=0,x=>x.manifest.generation=4,x=>x.files[0].size=0,x=>x.manifest.schema=1,x=>x.manifest.fragments[0].decoded_endpoint_delta_ns++,x=>x.manifest.fragments[1].video_after_audio_end_ns++,x=>x.manifest.fragments[1].admitted_audio_intersections=1,x=>x.manifest.fragments[1].decoded_audio={},x=>x.manifest.fragments[0].decoded_video.internal_gap_ns=-1]){
  const y=make();mutate(y);let rejected=false;try{verify(y.manifest,y.files)}catch{rejected=true}check(rejected);
 }
 const track=()=>{const y=make();const m=y.manifest,[a,b]=m.fragments;m.schema=3;m.track_continuity_retention=1;m.last_audio_end_ns=7000000000;a.duration_ns=4010666666;a.decoded_audio.end_ns=4010666667;a.decoded_endpoint_delta_ns=-10666667;a.video_after_audio_end_ns=0;b.audio_frames=140;b.observed_status="av_present_unqualified";b.decoded_audio={first_ns:4010666667,end_ns:7000000000,internal_gap_ns:0,internal_overlap_ns:0};b.admitted_audio_intersections=80;b.decoded_endpoint_delta_ns=133333333;b.video_after_audio_end_ns=133333333;return y};
 const good=track();check(verify(good.manifest,good.files).empty_audio_video_frames===0);
 for(const mutate of [m=>m.fragments[1].decoded_audio.first_ns+=20833,m=>m.fragments[1].decoded_audio.first_ns-=20833,m=>m.fragments[0].duration_ns-=3,m=>m.fragments[1].decoded_video.internal_gap_ns=1,m=>m.track_continuity_retention=0,m=>m.last_audio_end_ns++,m=>m.schema=2]){const y=track();mutate(y.manifest);let rejected=false;try{verify(y.manifest,y.files)}catch{rejected=true}check(rejected)}
 const edit=()=>{const y=track(),m=y.manifest,[a,b]=m.fragments;m.schema=4;m.track_continuity_retention=2;m.last_audio_end_ns=7606183543;m.edit_rounding={movie_timescale:3000,empty_ticks:19,media_ticks:12032,first_admitted_audio_ns:6183543};a.duration_ns=4016850209;a.decoded_audio.first_ns=6333333;a.decoded_audio.end_ns=4017000000;a.decoded_endpoint_delta_ns=-17000000;b.duration_ns=4000000000;b.decoded_video.end_ns=8000000000;b.decoded_audio.first_ns=4017000000;b.decoded_audio.end_ns=7643666667;b.decoded_endpoint_delta_ns=356333333;b.video_after_audio_end_ns=356333333;const c={id:2,name:"segment-0000000002.mp4",offset_ns:8000000000,duration_ns:200000000,video_frames:3,audio_frames:0,observed_status:"empty_audio_after_last_admitted_end",sha256:"c".repeat(64),decoded_video:{first_ns:8000000000,end_ns:8200000000,internal_gap_ns:0,internal_overlap_ns:0},decoded_audio:null,admitted_audio_intersections:0,decoded_endpoint_delta_ns:null,video_after_audio_end_ns:200000000};m.fragments.push(c);y.files.push({name:c.name,regular:true,size:123,sha256:c.sha256});return y};
 const ok=edit();check(verify(ok.manifest,ok.files).empty_audio_video_frames===3);
 const zero=edit(),zm=zero.manifest,[za,zb]=zm.fragments;zm.edit_rounding.empty_ticks=0;zm.edit_rounding.first_admitted_audio_ns=0;za.duration_ns=4010666666;za.decoded_audio.first_ns=0;za.decoded_audio.end_ns=4010666667;za.decoded_endpoint_delta_ns=-10666667;zb.decoded_audio.first_ns=4010666667;zb.decoded_audio.end_ns=7637333333;zb.decoded_endpoint_delta_ns=362666667;zb.video_after_audio_end_ns=362666667;check(verify(zm,zero.files).empty_audio_video_frames===3);
 for(const mutate of [m=>m.edit_rounding.empty_ticks++,m=>m.edit_rounding.first_admitted_audio_ns+=3,m=>m.fragments[1].decoded_audio.first_ns+=20833,m=>m.fragments[2].admitted_audio_intersections=1,m=>m.last_audio_end_ns=8000000001]){const y=edit();mutate(y.manifest);let rejected=false;try{verify(y.manifest,y.files)}catch{rejected=true}check(rejected)}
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
