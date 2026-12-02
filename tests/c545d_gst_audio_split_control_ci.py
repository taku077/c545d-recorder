"""Local Linux GStreamer runtime control; synthetic only, no RTSP or release gate.
Run with Python 3, GStreamer 1.26.2 runtime/plugins, FFmpeg and FFprobe.
"""
import ctypes as C
from ctypes.util import find_library
import math, array, sys, tempfile, subprocess, json, pathlib, time
G=C.CDLL(find_library('gstreamer-1.0')); L=C.CDLL(find_library('glib-2.0'))
def bind(lib,name,args,ret=None):
 f=getattr(lib,name); f.argtypes=args; f.restype=ret; return f
P=C.c_void_p; U=C.c_uint; S=C.c_char_p
init=bind(G,'gst_init',[P,P]); init(None,None)
parse=bind(G,'gst_parse_launch',[S,C.POINTER(P)],P)
state=bind(G,'gst_element_set_state',[P,C.c_int],C.c_int)
bus=bind(G,'gst_element_get_bus',[P],P)
pop=bind(G,'gst_bus_timed_pop_filtered',[P,C.c_uint64,U],P)
struct=bind(G,'gst_message_get_structure',[P],P)
structstr=bind(G,'gst_structure_to_string',[P],P)
munref=bind(G,'gst_mini_object_unref',[P]); unref=bind(G,'gst_object_unref',[P]); free=bind(L,'g_free',[P])
errfree=bind(L,'g_error_free',[P])

def gst_run(spec):
 e=P(); pipe=parse(spec.encode(),C.byref(e))
 if e.value or not pipe:
  if e.value:
   class E(C.Structure):_fields_=[('domain',U),('code',C.c_int),('message',S)]
   msg=C.cast(e,C.POINTER(E)).contents.message.decode();errfree(e)
  else:msg='parse null'
  if pipe:unref(pipe)
  raise RuntimeError(msg)
 b=bus(pipe); marks=[]
 try:
  if state(pipe,4)==0:raise RuntimeError('PLAYING failure')
  deadline=time.monotonic()+30
  while True:
   remaining=deadline-time.monotonic()
   if remaining<=0:raise RuntimeError("bus deadline")
   m=pop(b,int(remaining*1e9),1|2|(1<<15))
   if not m:raise RuntimeError('bus timeout')
   try:
    s=struct(m)
    if not s:break
    t=structstr(s)
    try: text=C.string_at(t).decode()
    finally:free(t)
    if text.startswith('GstMessageError'):raise RuntimeError(text)
    if 'splitmuxsink-fragment-' in text:marks.append(text)
   finally:munref(m)
 finally:
  state(pipe,1);unref(b);unref(pipe)
 return marks

def tone(n):
 return array.array('h',(round(7000*(math.sin(2*math.pi*(300+100*(i%16))*j/8000)+math.sin(2*math.pi*(2100+100*(i//16))*j/8000))) for i in range(n) for j in range(320)))
def probe(p):
 return json.loads(subprocess.check_output(['ffprobe','-v','error','-show_streams','-show_frames','-select_streams','a:0','-show_entries','stream=index,codec_name,time_base,start_pts,duration_ts:frame=pts,nb_samples','-of','json',str(p)],timeout=30))
def classify(samples):
 if len(samples)!=160 or sum(x*x for x in samples)/160 < 1000000:return None
 digits=[]
 for base in (300,2100):
  powers=[]
  for k in range(16):
   w=2*math.pi*(base+100*k)/8000
   powers.append(sum(x*math.cos(w*j) for j,x in enumerate(samples))**2+sum(x*math.sin(w*j) for j,x in enumerate(samples))**2)
  order=sorted(range(16),key=powers.__getitem__,reverse=True)
  if powers[order[0]]<4*max(1,powers[order[1]]):return None
  digits.append(order[0])
 return digits[0]+16*digits[1]

def examine(p,marks,n):
 import re
 offsets={int(i):int(t) for row in marks if row.startswith('splitmuxsink-fragment-closed') for i,t in [re.search(r'fragment-id=\(uint\)(\d+).*fragment-offset=\(guint64\)(\d+)',row).groups()]}
 assert offsets=={0:0,1:4000000000}
 samples={};overlaps=0;counts=[];video_counts=[]
 assert len(list(p.glob('*.mp4')))==2
 for i,f in enumerate(sorted(p.glob('*.mp4'))):
  j=probe(f);fr=j.get('frames',[]);counts.append(sum(int(x['nb_samples']) for x in fr))
  assert len(j['streams'])==1 and j['streams'][0]['time_base']=='1/48000'
  raw=subprocess.check_output(['ffmpeg','-nostdin','-v','error','-xerror','-i',str(f),'-map','0:a:0','-f','s16le','-ac','1','-ar','48000','pipe:1'],timeout=30)
  a=array.array('h');a.frombytes(raw);assert len(a)==counts[-1]
  v=json.loads(subprocess.check_output(['ffprobe','-v','error','-select_streams','v:0','-count_frames','-show_entries','stream=nb_read_frames,width,height,codec_name','-of','json',str(f)],timeout=30))['streams'][0];assert v['codec_name']=='h264' and v['width']==2560 and v['height']==720
  video_counts.append(int(v['nb_read_frames']))
  subprocess.run(['ffmpeg','-nostdin','-v','error','-xerror','-i',str(f),'-map','0:v:0','-f','null','-'],check=True,timeout=30)
  print('FRAGMENT',i,'video_frames',v['nb_read_frames'],'audio_frames',len(fr),'samples',len(a),'first_audio_pts',fr[0]['pts'] if fr else None,flush=True)
  cursor=0
  for row in fr:
   start=offsets[i]*48000//1000000000+int(row['pts']); size=int(row['nb_samples'])
   for j,x in enumerate(a[cursor:cursor+size]):
    if start+j in samples:overlaps+=1
    samples[start+j]=x
   cursor+=size
 assert video_counts==[60,52]
 # Use fixed, predeclared AAC one-frame offset, not a best-fit shift.
 anchor=1024
 observed=[]
 for i in range(n):
  positions=[anchor+i*1920+480+6*j for j in range(160)]
  observed.append(classify([samples[x] for x in positions]) if all(x in samples for x in positions) else None)
 missing=[i for i,v in enumerate(observed) if i!=v]
 print(json.dumps(dict(n=n,matched=n-len(missing),mismatches=missing,overlaps=overlaps,decoded_counts=counts,delta=sum(counts)-n*1920,anchor=anchor,global_min=min(samples),global_max=max(samples),timeline_holes=max(samples)-min(samples)+1-len(samples))),flush=True)
 assert not overlaps and max(samples)-min(samples)+1==len(samples)
 assert bool(counts[1])==(n>=100)
 return missing

if __name__=='__main__':
 if sys.platform!="linux" or sys.byteorder!="little" or len(sys.argv)!=2 or sys.argv[1] not in ("91","100","109"):
  raise SystemExit("Linux synthetic control: choose 91, 100 or 109 blocks")
 n=int(sys.argv[1])
 with tempfile.TemporaryDirectory() as d:
  p=pathlib.Path(d);(p/'a.raw').write_bytes(tone(n).tobytes())
  spec=f'splitmuxsink name=m location="{p}/part-%02d.mp4" max-size-time=4000000000 max-size-bytes=0 async-finalize=false videotestsrc num-buffers=112 pattern=black ! video/x-raw,format=I420,width=2560,height=720,framerate=15/1 ! x264enc speed-preset=medium pass=quant quantizer=24 key-int-max=60 ! h264parse ! queue ! m.video filesrc location="{p}/a.raw" ! rawaudioparse pcm-format=s16le sample-rate=8000 num-channels=1 ! alawenc ! alawdec ! audioconvert ! audioresample ! audio/x-raw,rate=48000,channels=1 ! avenc_aac bitrate=192000 aac-coder=twoloop ! aacparse ! queue ! m.audio_0'
  marks=gst_run(spec);print(marks,flush=True);assert not examine(p,marks,n)
