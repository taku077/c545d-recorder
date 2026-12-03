// CI-only offline evidence classification. Numeric synthetic hosted CI excerpts,
// not camera data. Run: node tests/c545d_fault_tail_evidence_ci.mjs
// Does not certify normal A/V, file integrity, preservation of every sample,
// or authorize publication/recovery. No recorder or filesystem access.
function classifyFaultTail(e){
  // Narrow, offline, finite synthetic phase7 evidence. No publication or runtime decision.
  const nat=x=>Number.isSafeInteger(x)&&x>=0;
  const need=(v,msg)=>{if(!v)throw new Error(msg)};
  need(e&&e.generation===3&&e.track===2&&e.mask===4&&e.safeDrain===true,"scope/safe drain");
  need(nat(e.lastAudioPtsNs)&&nat(e.lastAudioDurationNs)&&e.lastAudioDurationNs>0&&
       e.lastAudioDurationNs<=1000000000&&nat(e.lastAudioPtsNs+e.lastAudioDurationNs)&&
       nat(e.audioAdmitted)&&e.audioAdmitted>0,"admission evidence");
  const end=e.lastAudioPtsNs+e.lastAudioDurationNs;
  need(Array.isArray(e.fragments)&&e.fragments.length>=2&&e.fragments.length<=4,"fragment census");
  let previousEnd=0,haveAudio=false;
  const result=e.fragments.map((f,id)=>{
    need(f.generation===e.generation&&f.id===id&&f.closed===true&&
         nat(f.offsetNs)&&f.offsetNs===previousEnd&&nat(f.durationNs)&&f.durationNs>0&&
         nat(f.offsetNs+f.durationNs),"fragment identity/timing");
    previousEnd=f.offsetNs+f.durationNs;
    need(nat(f.videoPackets)&&f.videoPackets>0&&nat(f.videoFrames)&&f.videoFrames>0&&
         f.videoDecodeRc===0&&f.audioTrackPresent===true&&nat(f.audioPackets)&&nat(f.audioFrames),
         "independent media evidence");
    need((f.audioPackets===0)===(f.audioFrames===0),"audio census inconsistency");
    let status;
    if(f.audioFrames>0){
      need(f.audioDecodeRc===0,"audio decode");
      haveAudio=true;
      status="av_present_unqualified";
    }else if(haveAudio&&end<=f.offsetNs){
      status="empty_audio_after_last_admitted_end";
    }else if(e.lastAudioPtsNs<previousEnd&&end>f.offsetNs){
      status="empty_audio_last_admitted_interval_overlaps";
    }else{
      status="empty_audio_unresolved";
    }
    return {id,status,videoFrames:f.videoFrames,audioFrames:f.audioFrames,
      audioAdmissionEndBeforeStartNs:Math.max(0,f.offsetNs-end)};
  });
  return {audioAdmitted:e.audioAdmitted,lastAudioEndNs:end,fragments:result,
    framesInEmptyPostAdmissionFragments:result.filter(r=>r.status==="empty_audio_after_last_admitted_end").reduce((n,r)=>n+r.videoFrames,0),
    normalAvPass:0,admittedIdentityProof:0,publication:0,recovery:0};
}

const cases=[
  {
    "job_id": 144073770964,
    "e": {
      "generation": 3,
      "track": 2,
      "mask": 4,
      "safeDrain": true,
      "lastAudioPtsNs": 3680000000,
      "lastAudioDurationNs": 40000000,
      "audioAdmitted": 93,
      "fragments": [
        {
          "generation": 3,
          "id": 0,
          "offsetNs": 0,
          "durationNs": 4000000000,
          "closed": true,
          "videoPackets": 60,
          "videoFrames": 60,
          "videoDecodeRc": 0,
          "audioTrackPresent": true,
          "audioPackets": 176,
          "audioFrames": 176,
          "audioDecodeRc": 0
        },
        {
          "generation": 3,
          "id": 1,
          "offsetNs": 4000000000,
          "durationNs": 3200000000,
          "closed": true,
          "videoPackets": 48,
          "videoFrames": 48,
          "videoDecodeRc": 0,
          "audioTrackPresent": true,
          "audioPackets": 0,
          "audioFrames": 0,
          "audioDecodeRc": null
        }
      ]
    }
  },
  {
    "job_id": 144079306083,
    "e": {
      "generation": 3,
      "track": 2,
      "mask": 4,
      "safeDrain": true,
      "lastAudioPtsNs": 3040000000,
      "lastAudioDurationNs": 40000000,
      "audioAdmitted": 77,
      "fragments": [
        {
          "generation": 3,
          "id": 0,
          "offsetNs": 0,
          "durationNs": 4000000000,
          "closed": true,
          "videoPackets": 60,
          "videoFrames": 60,
          "videoDecodeRc": 0,
          "audioTrackPresent": true,
          "audioPackets": 146,
          "audioFrames": 146,
          "audioDecodeRc": 0
        },
        {
          "generation": 3,
          "id": 1,
          "offsetNs": 4000000000,
          "durationNs": 3133333333,
          "closed": true,
          "videoPackets": 47,
          "videoFrames": 47,
          "videoDecodeRc": 0,
          "audioTrackPresent": true,
          "audioPackets": 0,
          "audioFrames": 0,
          "audioDecodeRc": null
        }
      ]
    }
  },
  {
    "job_id": 144082741106,
    "e": {
      "generation": 3,
      "track": 2,
      "mask": 4,
      "safeDrain": true,
      "lastAudioPtsNs": 3363972863,
      "lastAudioDurationNs": 40000000,
      "audioAdmitted": 85,
      "fragments": [
        {
          "generation": 3,
          "id": 0,
          "offsetNs": 0,
          "durationNs": 4000000000,
          "closed": true,
          "videoPackets": 60,
          "videoFrames": 60,
          "videoDecodeRc": 0,
          "audioTrackPresent": true,
          "audioPackets": 161,
          "audioFrames": 161,
          "audioDecodeRc": 0
        },
        {
          "generation": 3,
          "id": 1,
          "offsetNs": 4000000000,
          "durationNs": 3133333333,
          "closed": true,
          "videoPackets": 47,
          "videoFrames": 47,
          "videoDecodeRc": 0,
          "audioTrackPresent": true,
          "audioPackets": 0,
          "audioFrames": 0,
          "audioDecodeRc": null
        }
      ]
    }
  }
];

function selftest(cases){
 const clone=x=>JSON.parse(JSON.stringify(x));
 const need=(x,m)=>{if(!x)throw Error(m)};
 let positive=0,negative=0;
 for(const {job_id,e} of cases){
   const r=classifyFaultTail(e);need(r.fragments[1].status==="empty_audio_after_last_admitted_end"&&r.framesInEmptyPostAdmissionFragments===e.fragments[1].videoFrames&&r.publication===0&&r.normalAvPass===0,"historical "+job_id);positive++;
 }
 const base=cases[0].e;
 let b=clone(base);b.lastAudioPtsNs=4000000000;need(classifyFaultTail(b).fragments[1].status==="empty_audio_last_admitted_interval_overlaps","overlap");positive++;
 b=clone(base);b.lastAudioPtsNs=3960000000;need(classifyFaultTail(b).fragments[1].status==="empty_audio_after_last_admitted_end","boundary exact");positive++;
 b=clone(base);b.fragments[0].audioFrames=0;b.fragments[0].audioPackets=0;b.fragments[0].audioDecodeRc=null;need(classifyFaultTail(b).fragments[1].status==="empty_audio_unresolved","no prior audio");positive++;
 for(const mutate of [
   x=>x.safeDrain=false,x=>x.generation=1,x=>x.mask=0,x=>x.lastAudioDurationNs=0,
   x=>x.fragments[1].closed=false,x=>x.fragments[1].generation=1,x=>x.fragments[1].offsetNs++,
   x=>x.fragments[1].audioFrames=1,x=>x.fragments[0].audioDecodeRc=1,x=>x.fragments[1].videoDecodeRc=1,
   x=>x.fragments[1].audioTrackPresent=false,x=>x.fragments.pop()
 ]){
   const x=clone(base);mutate(x);let rejected=false;try{classifyFaultTail(x)}catch{rejected=true}need(rejected,"negative accepted");negative++;
 }
 return {positive,negative};
}

console.log(JSON.stringify({selftest:selftest(cases),results:cases.map(({job_id,e})=>({job_id,...classifyFaultTail(e)}))},null,2));
