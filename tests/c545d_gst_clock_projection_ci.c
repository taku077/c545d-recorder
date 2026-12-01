/* Hosted Windows experiment with the same default GstSystemClock API
 * used by the RTSP sender. No calibration changes, no RTP admission. */
#include <gst/gst.h>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

typedef struct {guint64 before,after,utc,ci,ce,cn,cd;} Pair;
typedef struct {gint64 lo,hi;} Interval;
static gboolean capture(GstClock *clock,Pair *p){
  FILETIME f;GstClockTime i,e,n,d;
  p->before=gst_clock_get_time(clock);
  GetSystemTimePreciseAsFileTime(&f);
  p->after=gst_clock_get_time(clock);
  gst_clock_get_calibration(clock,&i,&e,&n,&d);
  p->ci=i;p->ce=e;p->cn=n;p->cd=d;
  guint64 ticks=((guint64)f.dwHighDateTime<<32)|f.dwLowDateTime;
  const guint64 epoch=G_GUINT64_CONSTANT(94354848000000000);
  if(ticks<epoch||ticks-epoch>=(G_GUINT64_CONSTANT(1)<<32)*10000000u)return FALSE;
  p->utc=(ticks-epoch)*100u;
  return GST_CLOCK_TIME_IS_VALID(p->before)&&GST_CLOCK_TIME_IS_VALID(p->after)&&
    p->before<=p->after&&p->after-p->before<=GST_MSECOND&&n==1&&d==1;
}
static gboolean project(const Pair *p,guint64 tick,Interval *v){
  if(tick>p->before||p->after-tick>3*GST_SECOND||p->utc>G_MAXINT64||
    p->before>G_MAXINT64||p->after>G_MAXINT64)return FALSE;
  v->lo=(gint64)p->utc-(gint64)(p->after-tick)-100;
  v->hi=(gint64)p->utc-(gint64)(p->before-tick)+100;
  return v->lo>0&&v->hi>=v->lo;
}
static guint64 dist(gint64 a,gint64 b){return (guint64)(a>=b?a-b:b-a);}
int main(void){
  if(g_strcmp0(g_getenv("GITHUB_ACTIONS"),"true")||
     g_strcmp0(g_getenv("RUNNER_ENVIRONMENT"),"github-hosted")||
     g_strcmp0(g_getenv("RUNNER_OS"),"Windows"))return 2;
  gst_init(NULL,NULL);
  GstClock *clock=gst_system_clock_obtain();
  GstClockType type=GST_CLOCK_TYPE_REALTIME;
  g_object_get(clock,"clock-type",&type,NULL);
  GstClock *master=gst_clock_get_master(clock);
  gboolean qualified=type==GST_CLOCK_TYPE_MONOTONIC&&!master;
  if(master)gst_object_unref(master);
  const guint waits[]={1200,1500,1900,2500};
  guint accepted=0;
  for(guint j=0;qualified&&j<2;j++)for(guint k=0;k<4;k++){
    Pair a={0},b={0};Interval x={0},y={0};
    gboolean early=capture(clock,&a);
    g_usleep((gulong)waits[k]*1000);
    gboolean late=capture(clock,&b);
    guint64 lag=b.before>=a.before?b.before-a.before:0;
    gboolean stable=a.ci==b.ci&&a.ce==b.ce&&a.cn==b.cn&&a.cd==b.cd;
    gboolean mapped=early&&late&&stable&&project(&a,a.before,&x)&&project(&b,a.before,&y);
    guint64 worst=mapped?MAX(dist(x.lo,y.hi),dist(x.hi,y.lo)):G_MAXUINT64;
    gboolean ok=mapped&&lag>GST_SECOND&&worst<=500000;
    g_print("C545D_GST_CLOCK_PROJECTION,round=%u,case=%u,lag_ns=%llu,early_bracket_ns=%llu,late_bracket_ns=%llu,calibration_stable=%u,worst_ns=%llu,pass=%u,publication=0\n",
      j,k,(unsigned long long)lag,(unsigned long long)(a.after>=a.before?a.after-a.before:G_MAXUINT64),
      (unsigned long long)(b.after>=b.before?b.after-b.before:G_MAXUINT64),stable?1u:0u,(unsigned long long)worst,ok?1u:0u);
    accepted+=ok?1u:0u;
  }
  gst_object_unref(clock);gst_deinit();
  g_print("C545D_GST_CLOCK_PROJECTION_DONE,accepted=%u,expected=8,bound_ns=500000,rtsp=0,publication=0\n",accepted);
  return accepted==8?0:1;
}
