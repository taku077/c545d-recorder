"""Print a standalone C test of the actual reservation logic with stub source lookups.
Run from repo root, compile stdout with GLib. Does not test the SR parser.
"""
from pathlib import Path
s=Path('tests/c545d_worker_retained_output_ci.h').read_text()
w=Path('tests/c545d_native_sr_latch_recovery_ci.c').read_text()
print(r'''
#include <glib.h>
#include <stdio.h>
enum { RETAIN_AUDIO_SLOTS=8 };
typedef struct { GMutex lock; guint64 total; guint failed,invalid; } SrState;
typedef struct { SrState *sr; guint k; } Attr,RejectRtpTrace;
typedef struct { guint64 last_ref[3]; } RtClock;
typedef struct {gboolean valid;guint session;guint32 ssrc;guint rate;} RejectSource;
typedef RejectSource GstSample;
typedef struct { GstSample *slot[8]; guint head,n,retired,discarded; } RetainedAudioFifo;
static RejectSource old[3];
static RejectSource reject_video_key(Attr *a,guint64 p,guint64 r){g_assert(p==r);return old[a->k];}
static RejectSource reject_rtp_lookup(RejectRtpTrace *a,guint64 p,guint64 r,guint *v){(*v)++;return reject_video_key(a,p,r);}
static RejectSource reject_video_source(Attr *a,GstSample *s){(void)a;return *s;}
static RejectSource reject_rtp_sample(RejectRtpTrace *a,GstSample *s,guint *v){(*v)++;return reject_video_source(a,s);}
''')
print(w[w.index('static gboolean staged_source_same'):w.index('/* Caller holds s->lock. A projection')])
print(s[s.index('typedef struct { SrState *sr[2];'):s.index('/* Fixture only. The proposal and its single recheck')])
print(r'''
int main(void){
 SrState states[2]={0};states[0].total=3;states[1].total=4;
 Attr a[2]={{states,0},{states+1,1}},t={states,2};
 ReservationSr proof={0};RtClock c={0};
 GstSample samples[12],*one[3],*two[3];RejectSource keys[3];
 RetainedAudioFifo q={0};guint count=0;
 for(guint k=0;k<3;k++){
   keys[k]=old[k]=samples[k]=samples[k+3]=(RejectSource){1,k,k+1,k==2?8000:90000};
   one[k]=&samples[k];two[k]=&samples[k+3];
 }
 for(guint j=0;j<6;j++){samples[j+6]=old[2];q.slot[j]=&samples[j+6];}
 #define JOIN reservation_rejoin(&proof,a,&t,c.last_ref,&c,keys,one,two,&q)
 for(q.n=0;q.n<=7;q.n++){
   gboolean ok=q.n>=1&&q.n<=6;
   g_assert(JOIN==ok);count++;
   if(!ok)continue;
   g_assert(reservation_sr_current(&proof));
   for(guint j=0;j<9+q.n;j++){
     RejectSource *s=j<3?old+j:samples+j-3;
     s->ssrc++;g_assert(!JOIN);s->ssrc--;count++;
   }
   for(guint k=0;k<2;k++){
     states[k].total++;g_assert(!reservation_sr_current(&proof));states[k].total--;
     states[k].failed++;g_assert(!reservation_sr_current(&proof));states[k].failed--;
     states[k].invalid++;g_assert(!reservation_sr_current(&proof));states[k].invalid--;
     count+=3;
   }
 }
 printf("PASS %u cases\n",count);
}
''')
