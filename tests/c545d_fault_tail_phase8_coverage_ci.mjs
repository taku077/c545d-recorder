// CI-only replay of phase8 single-fragment synthetic Windows evidence.
// No normal A/V qualification, filesystem mutation, or recovery authorization.
function audit(e){
 const nat=x=>Number.isSafeInteger(x)&&x>=0;
 const need=(x,m)=>{if(!x)throw Error(m)};
 need(e.scope==="phase8"&&e.generation===3&&e.fragmentGeneration===3&&e.id===0&&e.offset===0&&e.safeDrain===true,"scope");
 need(nat(e.duration)&&e.duration>0&&e.duration<=30000000000,"fragment duration");
 need(nat(e.audioAdmitted)&&e.audioAdmitted>0&&nat(e.lastAudioPts)&&e.lastAudioDuration===40000000&&nat(e.lastAudioPts+e.lastAudioDuration),"admission");
 for(const t of [e.video,e.audio]){
   need(t&&[t.buffers,t.units,t.first,t.last,t.end,t.gap,t.overlap,t.invalid].every(nat)&&t.invalid===0,"decoded evidence");
   need(t.buffers>0&&t.units>0&&t.first<=t.last&&t.last<t.end,"decoded interval");
 }
 // Both intervals are from the same decoded, single MP4. No cross-file
 // arithmetic or assumption about encoder delay. Report raw endpoint deltas,
 // not matching-event sync or normal-A/V tolerances.
 need(Math.abs(e.video.end-e.duration)<=1,"video fragment end agreement");
 const end=e.lastAudioPts+e.lastAudioDuration;
 const decodedTailNs=Math.max(0,e.video.end-e.audio.end);
 const postAdmissionVideoNs=Math.max(0,e.video.end-end);
 return {job_id:e.job_id,videoEndNs:e.video.end,audioEndNs:e.audio.end,lastAdmittedAudioEndNs:end,
   decodedTailNs,postAdmissionVideoNs,status:decodedTailNs>0?"observed_video_after_decoded_audio_end":"no_positive_video_endpoint_delta",
   normalAvPass:0,preservationProof:0,publication:0,recovery:0};
}
const cases=[
  {
    "job_id": 144073770964,
    "scope": "phase8",
    "generation": 3,
    "fragmentGeneration": 3,
    "id": 0,
    "offset": 0,
    "duration": 7533333333,
    "safeDrain": true,
    "audioAdmitted": 88,
    "lastAudioPts": 3480000000,
    "lastAudioDuration": 40000000,
    "video": {
      "buffers": 113,
      "units": 113,
      "first": 0,
      "last": 7466666667,
      "end": 7533333333,
      "gap": 1,
      "overlap": 1,
      "invalid": 0
    },
    "audio": {
      "buffers": 166,
      "units": 169984,
      "first": 0,
      "last": 3520000000,
      "end": 3541333333,
      "gap": 1,
      "overlap": 0,
      "invalid": 0
    }
  },
  {
    "job_id": 144079306083,
    "scope": "phase8",
    "generation": 3,
    "fragmentGeneration": 3,
    "id": 0,
    "offset": 0,
    "duration": 7466666667,
    "safeDrain": true,
    "audioAdmitted": 83,
    "lastAudioPts": 3285084316,
    "lastAudioDuration": 40000000,
    "video": {
      "buffers": 112,
      "units": 112,
      "first": 0,
      "last": 7400000000,
      "end": 7466666666,
      "gap": 1,
      "overlap": 1,
      "invalid": 0
    },
    "audio": {
      "buffers": 157,
      "units": 160384,
      "first": 5000000,
      "last": 3333000000,
      "end": 3346333333,
      "gap": 1,
      "overlap": 0,
      "invalid": 0
    }
  },
  {
    "job_id": 144082741106,
    "scope": "phase8",
    "generation": 3,
    "fragmentGeneration": 3,
    "id": 0,
    "offset": 0,
    "duration": 7466666667,
    "safeDrain": true,
    "audioAdmitted": 79,
    "lastAudioPts": 3120000000,
    "lastAudioDuration": 40000000,
    "video": {
      "buffers": 112,
      "units": 112,
      "first": 0,
      "last": 7400000000,
      "end": 7466666666,
      "gap": 1,
      "overlap": 1,
      "invalid": 0
    },
    "audio": {
      "buffers": 150,
      "units": 152705,
      "first": 0,
      "last": 3178666666,
      "end": 3181354166,
      "gap": 1,
      "overlap": 0,
      "invalid": 0
    }
  },
  {
    "job_id": 144087839526,
    "scope": "phase8",
    "generation": 3,
    "fragmentGeneration": 3,
    "id": 0,
    "offset": 0,
    "duration": 7533333333,
    "safeDrain": true,
    "audioAdmitted": 94,
    "lastAudioPts": 3726840859,
    "lastAudioDuration": 40000000,
    "video": {
      "buffers": 113,
      "units": 113,
      "first": 0,
      "last": 7466666667,
      "end": 7533333333,
      "gap": 1,
      "overlap": 1,
      "invalid": 0
    },
    "audio": {
      "buffers": 178,
      "units": 181504,
      "first": 7000000,
      "last": 3783000000,
      "end": 3788333333,
      "gap": 1,
      "overlap": 0,
      "invalid": 0
    }
  }
];
function selftest(cases){
 const copy=x=>JSON.parse(JSON.stringify(x));
 let positive=0,negative=0;
 for(const c of cases){const r=audit(c);if(r.decodedTailNs<3700000000||r.decodedTailNs>4400000000||r.publication!==0)throw Error("historical mismatch");positive++;}
 const same=copy(cases[0]);same.audio.end=same.video.end;
 if(audit(same).decodedTailNs!==0||audit(same).normalAvPass!==0)throw Error("equal endpoint must not qualify normal AV");positive++;
 for(const mutate of [x=>x.safeDrain=false,x=>x.generation=1,x=>x.fragmentGeneration=1,x=>x.audio.invalid=1,x=>x.audio.end=x.audio.last,x=>x.video.end+=2,x=>x.lastAudioDuration=0,x=>x.audio.buffers=0,x=>x.offset=1,x=>x.audio.units=-1]){
  const bad=copy(cases[0]);mutate(bad);let rejected=false;try{audit(bad)}catch{rejected=true}if(!rejected)throw Error("negative accepted");negative++;
 }
 return {positive,negative};
}
console.log(JSON.stringify({selftest:selftest(cases),results:cases.map(audit)},null,2));
