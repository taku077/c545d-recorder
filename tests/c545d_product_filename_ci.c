/* Hosted-only real MP4/legacy-name compatibility. No RTSP, clock-domain
 * qualification, worker handoff, or three-track EOS assertion here. */
#include "../native/recorder/c545d_graph_bindings.h"
#include <stdio.h>
#include <windows.h>
/* Hosted candidate: only previous closed fragments, no path-based overwrite.
 * Staged names are not recognized by the legacy naming predicate. This
 * does not reserve the namespace before filesink opens or prove live handoff. */
static gboolean move_handle(HANDLE h,const gchar *dest,DWORD *error){
    glong chars=0;gunichar2 *wide=g_utf8_to_utf16(dest,-1,NULL,&chars,NULL);
    if(!wide||chars<=0||chars>32760){g_free(wide);*error=ERROR_INVALID_NAME;return FALSE;}
    size_t size=sizeof(FILE_RENAME_INFO)+((size_t)chars+1)*sizeof(WCHAR);
    FILE_RENAME_INFO *info=g_malloc0(size);
    info->ReplaceIfExists=FALSE;info->RootDirectory=NULL;
    info->FileNameLength=(DWORD)((size_t)chars*sizeof(WCHAR));
    memcpy(info->FileName,wide,((size_t)chars+1)*sizeof(WCHAR));
    gboolean ok=SetFileInformationByHandle(h,FileRenameInfo,info,(DWORD)size)!=0;
    *error=ok?ERROR_SUCCESS:GetLastError();
    g_free(info);g_free(wide);return ok;
}
static gboolean promote_closed(const gchar *stage,const gchar *legacy,const gchar *collision,guint id){
    char src[C545D_FRAGMENT_PATH_CAP],dst[C545D_FRAGMENT_PATH_CAP];
    if(!c545d_fragment_format(src,sizeof src,stage,5u,id)||
       !c545d_fragment_format(dst,sizeof dst,legacy,5u,id))return FALSE;
    gunichar2 *wide=g_utf8_to_utf16(src,-1,NULL,NULL,NULL);
    if(!wide)return FALSE;
    HANDLE h=CreateFileW((LPCWSTR)wide,GENERIC_READ|DELETE,FILE_SHARE_READ,NULL,
                         OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,NULL);
    DWORD open_error=h==INVALID_HANDLE_VALUE?GetLastError():ERROR_SUCCESS;
    g_free(wide);
    if(h==INVALID_HANDLE_VALUE){fprintf(stderr,"C545D_PROMOTE_OPEN_FAIL,id=%u,error=%lu\n",id,(unsigned long)open_error);return FALSE;}
    BY_HANDLE_FILE_INFORMATION before={0},after={0};
    gboolean ok=GetFileType(h)==FILE_TYPE_DISK&&GetFileInformationByHandle(h,&before)&&
        !(before.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))&&
        (before.nFileSizeHigh||before.nFileSizeLow);
    DWORD error=0;
    if(ok&&id==0){
        gboolean blocked=!move_handle(h,collision,&error)&&
            (error==ERROR_ALREADY_EXISTS||error==ERROR_FILE_EXISTS);
        fprintf(stderr,"C545D_PROMOTE_COLLISION,blocked=%u,error=%lu\n",(guint)blocked,(unsigned long)error);
        ok=blocked;
    }
    /* Test only: no full-file hash in a future product's handoff window. */
    GChecksum *sum=g_checksum_new(G_CHECKSUM_SHA256);guchar block[65536];DWORD n=0;
    guint64 total=0;if(!sum)ok=FALSE;
    while(ok){
        if(!ReadFile(h,block,sizeof block,&n,NULL)){ok=FALSE;break;}
        if(!n)break;
        g_checksum_update(sum,block,n);total+=n;
    }
    ok=ok&&total==(((guint64)before.nFileSizeHigh<<32)|before.nFileSizeLow);
    if(ok)ok=move_handle(h,dst,&error);
    ok=ok&&GetFileInformationByHandle(h,&after)&&
        before.dwVolumeSerialNumber==after.dwVolumeSerialNumber&&
        before.nFileIndexHigh==after.nFileIndexHigh&&before.nFileIndexLow==after.nFileIndexLow&&
        before.nFileSizeHigh==after.nFileSizeHigh&&before.nFileSizeLow==after.nFileSizeLow&&
        CompareFileTime(&before.ftLastWriteTime,&after.ftLastWriteTime)==0;
    if(!CloseHandle(h))ok=FALSE;
    if(ok)printf("C545D_PROMOTE_SOURCE_HASH,id=%u,sha256=%s\n",id,g_checksum_get_string(sum));
    fprintf(stderr,"C545D_PROMOTE_RESULT,id=%u,pass=%u,error=%lu\n",id,(guint)ok,(unsigned long)error);
    if(sum)g_checksum_free(sum);
    return ok;
}
int main(void) {
    if (g_strcmp0(g_getenv("GITHUB_ACTIONS"),"true") ||
        g_strcmp0(g_getenv("RUNNER_OS"),"Windows") ||
        g_strcmp0(g_getenv("RUNNER_ENVIRONMENT"),"github-hosted")) return 2;
    const gchar *root=g_getenv("C545D_CI_PRODUCT_FILENAME_ROOT");
    if(!root||!g_path_is_absolute(root)||!g_file_test(root,G_FILE_TEST_IS_DIR))return 2;
    gchar *legacy=g_build_filename(root,"2026-12-09_21-55-00-123_",NULL);
    gchar *prefix=g_build_filename(root,"C545D_NATIVE_2026-12-09_21-55-00-123_",NULL);
    gchar *collision=g_build_filename(root,"collision-sentinel.bin",NULL);
    gchar *pattern=g_strconcat(prefix,"%05d.mp4",NULL);
    guint promoted=0;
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
                /* Keep latest close staged until the next close or NULL. */
                if(ok&&!opened&&id>0){
                    ok=promoted==id-1&&promote_closed(prefix,legacy,collision,promoted);
                    if(ok)promoted++;
                }
            }
        }
        gst_message_unref(m);
    }
    GstState state=GST_STATE_VOID_PENDING,pending=GST_STATE_VOID_PENDING;
    gboolean null_ok=p&&gst_element_set_state(p,GST_STATE_NULL)!=GST_STATE_CHANGE_FAILURE&&
        gst_element_get_state(p,&state,&pending,5*GST_SECOND)==GST_STATE_CHANGE_SUCCESS&&
        state==GST_STATE_NULL&&pending==GST_STATE_VOID_PENDING;
    ok=ok&&eos&&null_ok&&c545d_fragment_complete(&f,&e)&&e.closed_fragments==6&&promoted==5;
    if(ok){ok=promote_closed(prefix,legacy,collision,promoted);if(ok)promoted++;}
    ok=ok&&promoted==6;
    fprintf(stderr,"C545D_PROMOTE_CENSUS,promoted=%u,final_after_null=%u,publication=0\n",promoted,(guint)(ok&&null_ok));
    fprintf(stderr,"C545D_PRODUCT_FILENAME_GRAPH,pass=%u,closed=%llu,eos=%u,null=%u,actual_rtsp=0,publication=0\n",
        (guint)ok,(unsigned long long)e.closed_fragments,(guint)eos,(guint)null_ok);
    if(bus)gst_object_unref(bus);
    if(mux)gst_object_unref(mux);
    if(p)gst_object_unref(p);
    g_free(pattern);g_free(prefix);g_free(legacy);g_free(collision);gst_deinit();
    return ok?0:1;
}
