/* Cheap SDK-only preflight: validate actual tracer API and queue schema before
 * spending time building GLib. Hosted CI only, no recording, no registry change.
 */
#include <gst/gst.h>
#include "c545d_record_residual_ci.h"
int main(int argc,char **argv){
  if(g_strcmp0(g_getenv("GITHUB_ACTIONS"),"true")||
     g_strcmp0(g_getenv("RUNNER_OS"),"Windows")||
     g_strcmp0(g_getenv("RUNNER_ENVIRONMENT"),"github-hosted"))return 2;
  gst_init(&argc,&argv);
  C545DResidual r={0};
  if(!c545d_residual_open(&r))return 3;
  gboolean ok=c545d_residual_calibrate(&r);
  GError *error=NULL;
  GstElement *pipeline=gst_parse_launch(
    "queue name=ci_q_out ! fakesink "
    "queue name=ci_q_wide_rtp ! fakesink "
    "queue name=ci_q_tele_rtp ! fakesink "
    "queue name=ci_q_wide_raw ! fakesink "
    "queue name=ci_q_tele_raw ! fakesink "
    "queue name=ci_q_audio ! fakesink "
    "queue name=ci_q_discard ! fakesink",&error);
  if(!pipeline||error||!c545d_residual_queues(pipeline,0))ok=FALSE;
  if(pipeline)gst_object_unref(pipeline);
  g_clear_error(&error);
  c545d_residual_close(&r);
  if(!ok)return 4;
  puts("C545D_RESIDUAL_SDK_PREFLIGHT_PASS,fixture=1,queue_schema=1,stock_sdk=1");
  fflush(stdout);
  return 0;
}
