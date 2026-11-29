/* Hosted Windows CI only. Synthetic localhost RTSP -> composite H264/AAC MP4.
 * Controlled registry churn while recording; no explicit AppInfo API calls.
 * Existing production quality preserved; accelerated fragment duration for CI.
 */
#include <windows.h>
#include <psapi.h>
#include <gst/gst.h>
#include <stdio.h>
#include <wchar.h>
#include <string.h>
#include "c545d_record_residual_ci.h"
#include "c545d_record_vm_ci.h"
#define CYCLES 8
#define INPUT(NAME,STREAM,SIDE) \
  "rtspsrc name=" NAME " location=rtsp://127.0.0.1:554/" STREAM \
  " protocols=tcp latency=750 drop-on-latency=true ntp-sync=true tcp-timestamp=true max-ts-offset-adjustment=1000000 " \
  NAME ". ! application/x-rtp,media=video,encoding-name=H264 " \
  "! queue name=ci_q_" NAME "_rtp max-size-buffers=300 max-size-bytes=8388608 max-size-time=2000000000 " \
  "! rtph264depay request-keyframe=true wait-for-keyframe=true ! video/x-h264,alignment=au " \
  "! h264parse config-interval=0 ! video/x-h264,stream-format=byte-stream,alignment=au " \
  "! avdec_h264 ! videoconvert ! videoscale ! videorate max-duplication-time=300000000 skip-to-first=true " \
  "! video/x-raw,format=I420,width=1280,height=720,framerate=15/1 " \
  "! queue name=ci_q_" NAME "_raw max-size-buffers=8 max-size-bytes=0 max-size-time=0 leaky=downstream ! mix.sink_" SIDE " "
static const char *description =
  "compositor name=mix background=black ignore-inactive-pads=true sink_0::xpos=0 sink_1::xpos=1280 "
  "! video/x-raw,width=2560,height=720,framerate=15/1 ! videoconvert ! video/x-raw,format=I420 "
  "! queue name=ci_q_out max-size-buffers=12 max-size-bytes=0 max-size-time=0 leaky=downstream "
  "! x264enc pass=qual quantizer=24 bitrate=15000 speed-preset=medium key-int-max=30 bframes=3 rc-lookahead=10 "
  "! video/x-h264,profile=high ! h264parse ! h264timestamper "
  "! splitmuxsink name=mux location=clip_%03d.mp4 max-size-time=4000000000 async-finalize=false send-keyframe-requests=true "
  INPUT("wide","stream1","0") INPUT("tele","stream6","1")
  "wide. ! application/x-rtp,media=audio ! queue name=ci_q_audio max-size-buffers=400 max-size-bytes=4194304 max-size-time=3000000000 leaky=downstream "
  "! decodebin ! audioconvert ! audioresample ! audiorate skip-to-first=true tolerance=40000000 "
  "! audio/x-raw,format=F32LE,layout=interleaved,rate=48000,channels=1 "
  "! avenc_aac bitrate=192000 aac-coder=twoloop ! aacparse ! mux.audio_0 "
  "tele. ! application/x-rtp,media=audio ! queue name=ci_q_discard max-size-buffers=8 max-size-bytes=262144 max-size-time=250000000 leaky=downstream "
  "! fakesink async=false sync=false enable-last-sample=false";
static int mapped(const wchar_t *name,const wchar_t *key){
  wchar_t a[32768],b[32768];
  HMODULE m=GetModuleHandleW(name);
  DWORD n=GetEnvironmentVariableW(key,b,32768);
  DWORD k=m?GetModuleFileNameW(m,a,32768):0;
  return n>0&&n<32768&&k>0&&k<32768&&_wcsicmp(a,b)==0;
}
static int report(unsigned index){
  PROCESS_MEMORY_COUNTERS_EX m={0};DWORD h=0;
  FILETIME create,exit,k,u;ULARGE_INTEGER kernel,user;
  LARGE_INTEGER now,freq;
  m.cb=sizeof(m);
  if(!GetProcessMemoryInfo(GetCurrentProcess(),(PROCESS_MEMORY_COUNTERS*)&m,sizeof(m))||
     !GetProcessHandleCount(GetCurrentProcess(),&h)||
     !GetProcessTimes(GetCurrentProcess(),&create,&exit,&k,&u)||
     !QueryPerformanceCounter(&now)||!QueryPerformanceFrequency(&freq))return 0;
  kernel.LowPart=k.dwLowDateTime;kernel.HighPart=k.dwHighDateTime;
  user.LowPart=u.dwLowDateTime;user.HighPart=u.dwHighDateTime;
  printf("C545D_DEFER_RECORD_RESOURCE,index=%u,private=%llu,handles=%lu,cpu100ns=%llu,qpc=%lld,freq=%lld\n",
      index,(unsigned long long)m.PrivateUsage,(unsigned long)h,
      (unsigned long long)(kernel.QuadPart+user.QuadPart),now.QuadPart,freq.QuadPart);
  fflush(stdout);return 1;
}
typedef struct {GstElement *pipeline;GMainLoop *loop;HKEY key;wchar_t name[96];unsigned cycles,closed,eos,failed;guint timer,deadline;int churn,residual_mode,continuous;C545DResidual residual;} State;
static gboolean observe(State *s,guint index){
  if(!report(index))return FALSE;
  if(s->continuous==3){
    ULARGE_INTEGER free_bytes;
    if(!GetDiskFreeSpaceExW(NULL,&free_bytes,NULL,NULL)||
       free_bytes.QuadPart<1073741824ULL||!c545d_vm_report(index))return FALSE;
  }
  if(s->residual_mode&&!c545d_residual_queues(s->pipeline,index))return FALSE;
  if(s->residual_mode==2&&!c545d_residual_objects(&s->residual,index,NULL,NULL))return FALSE;
  return TRUE;
}
static gboolean tick(gpointer data){
  State *s=data;
  if(s->cycles==CYCLES){
    s->timer=0;
    puts("C545D_DEFER_RECORD_STOP,stage=send_begin");fflush(stdout);
    gboolean accepted=gst_element_send_event(s->pipeline,gst_event_new_eos());
    printf("C545D_DEFER_RECORD_STOP,stage=send_return,accepted=%d\n",accepted?1:0);fflush(stdout);
    /* Match gst-launch -e: the aggregate return can be FALSE even when
     * EOS has reached some branches. Observe the real bus EOS or error;
     * the existing bounded deadline still rejects incomplete finalization.
     * Never fabricate EOS or force NULL as a successful stop. */
    if(!accepted){
      puts("C545D_DEFER_RECORD_STOP,stage=wait_after_false");fflush(stdout);
    }
    return G_SOURCE_REMOVE;
  }
  s->cycles++;
  if(s->churn){
    wchar_t value[128];
    _snwprintf_s(value,G_N_ELEMENTS(value),_TRUNCATE,L"Software\\C545D_NoSuchCapabilities\\%u",s->cycles);
    if(RegSetValueExW(s->key,s->name,0,REG_SZ,(const BYTE*)value,(DWORD)((wcslen(value)+1)*sizeof(wchar_t)))!=ERROR_SUCCESS){
      s->failed=1;s->timer=0;g_main_loop_quit(s->loop);return G_SOURCE_REMOVE;
    }
  }
  if(!observe(s,s->cycles)){s->failed=1;s->timer=0;g_main_loop_quit(s->loop);return G_SOURCE_REMOVE;}
  return G_SOURCE_CONTINUE;
}
static gboolean deadline(gpointer data){
  State *s=data;
  puts("C545D_DEFER_RECORD_STOP,stage=deadline");fflush(stdout);
  s->deadline=0;s->failed=1;g_main_loop_quit(s->loop);return G_SOURCE_REMOVE;
}
static gboolean bus_message(GstBus *bus,GstMessage *msg,gpointer data){
  State *s=data;(void)bus;
  if(GST_MESSAGE_TYPE(msg)==GST_MESSAGE_ERROR){
    GError *e=NULL;gchar *debug=NULL;
    gst_message_parse_error(msg,&e,&debug);
    unsigned domain=0,source=0,code=0;
    if(e){
      if(e->domain==GST_CORE_ERROR)domain=1;
      else if(e->domain==GST_LIBRARY_ERROR)domain=2;
      else if(e->domain==GST_RESOURCE_ERROR)domain=3;
      else if(e->domain==GST_STREAM_ERROR)domain=4;
      else domain=5;
      code=(unsigned)e->code;
    }
    if(GST_IS_ELEMENT(GST_MESSAGE_SRC(msg))){
      GstElementFactory *factory=gst_element_get_factory(GST_ELEMENT(GST_MESSAGE_SRC(msg)));
      const gchar *name=factory?gst_plugin_feature_get_name(GST_PLUGIN_FEATURE(factory)):NULL;
      const char *known[]={"rtspsrc","rtph264depay","h264parse","avdec_h264","compositor","x264enc","h264timestamper","splitmuxsink","mp4mux","filesink","decodebin","avenc_aac","queue","rtpbin","rtpjitterbuffer","audiorate","fakesink"};
      for(unsigned i=0;i<G_N_ELEMENTS(known);i++)if(!g_strcmp0(name,known[i])){source=i+1;break;}
    }
    printf("C545D_DEFER_RECORD_BUS_ERROR,domain=%u,code=%u,source=%u,cycles=%u\n",domain,code,source,s->cycles);fflush(stdout);
    g_clear_error(&e);g_free(debug);
    s->failed=1;g_main_loop_quit(s->loop);
  }
  if(GST_MESSAGE_TYPE(msg)==GST_MESSAGE_EOS){
    puts("C545D_DEFER_RECORD_STOP,stage=bus_eos");fflush(stdout);
    s->eos=1;g_main_loop_quit(s->loop);
  }
  if(GST_MESSAGE_TYPE(msg)==GST_MESSAGE_ELEMENT){
    const GstStructure *st=gst_message_get_structure(msg);
    if(st&&gst_structure_has_name(st,"splitmuxsink-fragment-closed")){
      s->closed++;
      if(s->continuous==3){
        guint64 running=GST_CLOCK_TIME_NONE,duration=GST_CLOCK_TIME_NONE,offset=GST_CLOCK_TIME_NONE;
        guint id=0;
        LARGE_INTEGER qpc;
        if(!gst_structure_get_uint64(st,"running-time",&running)||!GST_CLOCK_TIME_IS_VALID(running)||
           !gst_structure_get_uint64(st,"fragment-duration",&duration)||!GST_CLOCK_TIME_IS_VALID(duration)||
           !gst_structure_get_uint64(st,"fragment-offset",&offset)||!GST_CLOCK_TIME_IS_VALID(offset)||
           !gst_structure_get_uint(st,"fragment-id",&id)||!QueryPerformanceCounter(&qpc)){
          s->failed=1;g_main_loop_quit(s->loop);
        }else{
          printf("C545D_HOUR_FRAGMENT,ordinal=%u,id=%u,running_ns=%llu,duration_ns=%llu,offset_ns=%llu,qpc=%lld\n",
            s->closed,id,(unsigned long long)running,(unsigned long long)duration,(unsigned long long)offset,qpc.QuadPart);
          fflush(stdout);
        }
      }
    }
  }
  return G_SOURCE_CONTINUE;
}
int main(int argc,char **argv){
  if(g_strcmp0(g_getenv("GITHUB_ACTIONS"),"true")||g_strcmp0(g_getenv("RUNNER_OS"),"Windows")||
     g_strcmp0(g_getenv("RUNNER_ENVIRONMENT"),"github-hosted"))return 2;
  if(argc!=2||(strcmp(argv[1],"churn")&&strcmp(argv[1],"control")))return 2;
  State s={0};s.churn=!strcmp(argv[1],"churn");
  /* Only a fresh uniquely named value in a disposable runner. */
  if(s.churn){
    _snwprintf_s(s.name,G_N_ELEMENTS(s.name),_TRUNCATE,L"C545D_RecordDemand_%lu",(unsigned long)GetCurrentProcessId());
    if(RegOpenKeyExW(HKEY_CURRENT_USER,L"Software\\RegisteredApplications",0,KEY_SET_VALUE|KEY_QUERY_VALUE,&s.key)!=ERROR_SUCCESS)return 3;
    if(RegQueryValueExW(s.key,s.name,NULL,NULL,NULL,NULL)!=ERROR_FILE_NOT_FOUND){RegCloseKey(s.key);return 3;}
  }
  gst_init(&argc,&argv);
  int rc=4;
  GstBus *bus=NULL;guint watch=0;GError *err=NULL;
  const gchar *diagnostic=g_getenv("C545D_CI_RECORD_RESIDUAL");
  if(diagnostic){
    if(!strcmp(diagnostic,"queue"))s.residual_mode=1;
    else if(!strcmp(diagnostic,"trace"))s.residual_mode=2;
    else goto done;
    if(s.churn||g_strcmp0(g_getenv("C545D_CI_DEFER_APPINFO"),"1"))goto done;
    printf("C545D_RESIDUAL_BEGIN,mode=%d\n",s.residual_mode);fflush(stdout);
    if(s.residual_mode==2&&(!c545d_residual_open(&s.residual)||!c545d_residual_calibrate(&s.residual)))goto done;
  }
  const gchar *long_mode=g_getenv("C545D_CI_RECORD_CONTINUOUS");
  if(long_mode){
    if(!s.residual_mode||s.churn)goto done;
    if(!strcmp(long_mode,"1"))s.continuous=1;
    else if(!strcmp(long_mode,"2")&&s.residual_mode==1)s.continuous=2;
    else if(!strcmp(long_mode,"3")&&s.residual_mode==1)s.continuous=3;
    else goto done;
  }
  s.pipeline=gst_parse_launch(description,&err);
  if(err||!s.pipeline)goto done;
  if(s.continuous){
    GstElement *mux=gst_bin_get_by_name(GST_BIN(s.pipeline),"mux");
    guint64 actual=0;
    if(!mux)goto done;
    const guint64 split=s.continuous==3?3600000000000ULL:s.continuous==2?60000000000ULL:20000000000ULL;
    guint64 actual_bytes=0;
    g_object_set(mux,"max-size-time",split,"max-size-bytes",(guint64)0,NULL);
    g_object_get(mux,"max-size-time",&actual,"max-size-bytes",&actual_bytes,NULL);
    gst_object_unref(mux);
    if(actual!=split||actual_bytes!=0)goto done;
    if(s.continuous==3){
      puts("C545D_HOUR_CONFIG,cycles=8,interval_ms=480000,split_ns=3600000000000,max_bytes=0");
    }else if(s.continuous==2){
      puts("C545D_ENDURANCE_CONFIG,cycles=8,interval_ms=60000,split_ns=60000000000");
    }else{
      puts("C545D_CONTINUOUS_CONFIG,cycles=8,interval_ms=15000,split_ns=20000000000");
    }
    fflush(stdout);
  }
  if(!mapped(L"gio-2.0-0.dll",L"C545D_EXPECTED_GIO_DLL")||
     !mapped(L"glib-2.0-0.dll",L"C545D_EXPECTED_GLIB_DLL"))goto done;
  puts("C545D_DEFER_RECORD_IDENTITY,gio=1,glib=1");fflush(stdout);
  s.loop=g_main_loop_new(NULL,FALSE);
  bus=gst_element_get_bus(s.pipeline);watch=gst_bus_add_watch(bus,bus_message,&s);gst_object_unref(bus);
  if(!watch||gst_element_set_state(s.pipeline,GST_STATE_PLAYING)==GST_STATE_CHANGE_FAILURE)goto done;
  /* Four seconds startup warmup; eight checkpoints: 2s, 15s, or 60s (CI only). */
  Sleep(4000);
  if(!observe(&s,0))goto done;
  puts("C545D_DEFER_RECORD_WORK_BEGIN");fflush(stdout);
  s.timer=g_timeout_add(s.continuous==3?480000:s.continuous==2?60000:s.continuous==1?15000:2000,tick,&s);
  s.deadline=g_timeout_add_seconds(s.continuous==3?4500:s.continuous==2?600:s.continuous==1?180:45,deadline,&s);
  g_main_loop_run(s.loop);
  if(!s.failed&&s.eos&&s.cycles==CYCLES&&s.closed>=(s.continuous==3?2:3)&&observe(&s,CYCLES+1))rc=0;
done:
  if(s.timer)g_source_remove(s.timer);
  if(s.deadline)g_source_remove(s.deadline);
  if(watch)g_source_remove(watch);
  if(s.pipeline){
    GstStateChangeReturn change=gst_element_set_state(s.pipeline,GST_STATE_NULL);
    if(s.residual_mode&&rc==0&&(change==GST_STATE_CHANGE_FAILURE||
      !c545d_residual_queues(s.pipeline,10)))rc=6;
    gst_object_unref(s.pipeline);s.pipeline=NULL;
  }
  if(s.loop)g_main_loop_unref(s.loop);
  g_clear_error(&err);
  if(s.residual_mode&&rc==0){
    /* Post pipeline NULL/unref, bus-watch removal, and loop unref.
     * No gst_deinit claim: process-wide caches may remain. */
    if(!report(10)||(s.continuous==3&&!c545d_vm_report(10))||
       (s.residual_mode==2&&!c545d_residual_objects(&s.residual,10,NULL,NULL)))rc=6;
    else{puts("C545D_RESIDUAL_TEARDOWN,mode_complete=1");fflush(stdout);}
  }
  c545d_residual_close(&s.residual);
  if(s.key){
    LONG status=RegDeleteValueW(s.key,s.name);
    if(status!=ERROR_SUCCESS&&status!=ERROR_FILE_NOT_FOUND)rc=5;
    RegCloseKey(s.key);
  }
  printf("C545D_DEFER_RECORD_DONE,cycles=%u,closed=%u,eos=%u,failed=%u,cleanup=1,rc=%d\n",s.cycles,s.closed,s.eos,s.failed,rc);fflush(stdout);
  return rc;
}
