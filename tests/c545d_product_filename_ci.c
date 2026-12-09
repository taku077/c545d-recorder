/* Hosted-only real MP4/legacy-name compatibility. No RTSP, clock-domain
 * qualification, worker handoff, or three-track EOS assertion here. */
#include "../native/recorder/c545d_graph_bindings.h"
#include <stdio.h>
int main(void) {
    if (g_strcmp0(g_getenv("GITHUB_ACTIONS"),"true") ||
        g_strcmp0(g_getenv("RUNNER_OS"),"Windows") ||
        g_strcmp0(g_getenv("RUNNER_ENVIRONMENT"),"github-hosted")) return 2;
    const gchar *root=g_getenv("C545D_CI_PRODUCT_FILENAME_ROOT");
    if(!root||!g_path_is_absolute(root)||!g_file_test(root,G_FILE_TEST_IS_DIR))return 2;
    gchar *prefix=g_build_filename(root,"2026-12-09_21-55-00-123_",NULL);
    gchar *pattern=g_strconcat(prefix,"%05d.mp4",NULL);
    gst_init(NULL,NULL);
    GError *err=NULL;
    GstElement *p=gst_parse_launch(
        "videotestsrc num-buffers=180 pattern=ball ! video/x-raw,format=I420,width=320,height=180,framerate=15/1 ! "
        "queue ! x264enc tune=zerolatency speed-preset=veryfast key-int-max=15 bframes=0 ! h264parse ! queue ! mux.video "
        "audiotestsrc num-buffers=600 samplesperbuffer=960 wave=sine ! audio/x-raw,rate=48000,channels=1 ! "
        "audioconvert ! avenc_aac bitrate=192000 ! aacparse ! queue ! mux.audio_0 "
        "splitmuxsink name=mux max-size-time=2000000000 max-size-bytes=0 async-finalize=false send-keyframe-requests=true",&err);
    GstElement *mux=p?gst_bin_get_by_name(GST_BIN(p),"mux"):NULL;
    GstBus *bus=p?gst_element_get_bus(p):NULL;
    C545dEpochGate e={0}; C545dFragmentGate f={0};
    gboolean ok=!err&&p&&mux&&bus&&c545d_epoch_begin(&e,1)&&
        c545d_fragment_begin_width(&f,&e,prefix,5u)&&
        !c545d_bind_native_output_width(mux,pattern,10u)&&
        c545d_bind_native_output_width(mux,pattern,5u);
    if(err)g_error_free(err);
    gboolean eos=FALSE;
    if(ok)ok=gst_element_set_state(p,GST_STATE_PLAYING)!=GST_STATE_CHANGE_FAILURE;
    guint64 deadline=gst_util_get_timestamp()+45*GST_SECOND;
    while(ok&&!eos&&gst_util_get_timestamp()<deadline){
        GstMessage *m=gst_bus_timed_pop_filtered(bus,100*GST_MSECOND,
            GST_MESSAGE_ERROR|GST_MESSAGE_EOS|GST_MESSAGE_ELEMENT);
        if(!m)continue;
        if(GST_MESSAGE_TYPE(m)==GST_MESSAGE_ERROR)ok=FALSE;
        else if(GST_MESSAGE_TYPE(m)==GST_MESSAGE_EOS){
            eos=GST_MESSAGE_SRC(m)==GST_OBJECT(p);if(!eos)ok=FALSE;
        }else{
            const GstStructure *s=gst_message_get_structure(m);
            gboolean opened=s&&gst_structure_has_name(s,"splitmuxsink-fragment-opened");
            if(opened||(s&&gst_structure_has_name(s,"splitmuxsink-fragment-closed"))){
                guint id=0;guint64 time=GST_CLOCK_TIME_NONE;
                const gchar *location=gst_structure_get_string(s,"location");
                ok=GST_MESSAGE_SRC(m)==GST_OBJECT(mux)&&gst_structure_get_uint(s,"fragment-id",&id)&&
                   gst_structure_get_uint64(s,"running-time",&time)&&
                   c545d_fragment_event(&f,&e,1,id,location,time,opened!=FALSE);
                fprintf(stderr,"C545D_PRODUCT_FILENAME_FRAGMENT,id=%u,opened=%u,valid=%u\n",
                        id,(guint)opened,(guint)ok);
            }
        }
        gst_message_unref(m);
    }
    GstState state=GST_STATE_VOID_PENDING,pending=GST_STATE_VOID_PENDING;
    gboolean null_ok=p&&gst_element_set_state(p,GST_STATE_NULL)!=GST_STATE_CHANGE_FAILURE&&
        gst_element_get_state(p,&state,&pending,5*GST_SECOND)==GST_STATE_CHANGE_SUCCESS&&
        state==GST_STATE_NULL&&pending==GST_STATE_VOID_PENDING;
    ok=ok&&eos&&null_ok&&c545d_fragment_complete(&f,&e)&&e.closed_fragments==6;
    fprintf(stderr,"C545D_PRODUCT_FILENAME_GRAPH,pass=%u,closed=%llu,eos=%u,null=%u,actual_rtsp=0,publication=0\n",
        (guint)ok,(unsigned long long)e.closed_fragments,(guint)eos,(guint)null_ok);
    if(bus)gst_object_unref(bus);
    if(mux)gst_object_unref(mux);
    if(p)gst_object_unref(p);
    g_free(pattern);g_free(prefix);gst_deinit();
    return ok?0:1;
}
