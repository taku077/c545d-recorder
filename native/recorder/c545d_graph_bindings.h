/* Candidate native settings binding, not a production recorder entry point.
 * The serialized graph owner calls this only on newly constructed NULL
 * elements. Credentials are supplied by the caller from its secure settings,
 * never interpolated into parse-launch text or printed here. */
#ifndef C545D_GRAPH_BINDINGS_H
#define C545D_GRAPH_BINDINGS_H
#include <gst/gst.h>
#include <gio/gio.h>
#include "c545d_fragment_gate.h"

static inline gboolean c545d_binding_null_factory(GstElement *element,const gchar *factory){
    if(!element)return FALSE;
    GstElementFactory *f=gst_element_get_factory(element);
    GstState state=GST_STATE_VOID_PENDING,pending=GST_STATE_VOID_PENDING;
    return f&&!g_strcmp0(gst_plugin_feature_get_name(GST_PLUGIN_FEATURE(f)),factory)&&
        gst_element_get_state(element,&state,&pending,0)==GST_STATE_CHANGE_SUCCESS&&
        state==GST_STATE_NULL&&pending==GST_STATE_VOID_PENDING;
}

/* The existing saved settings specify IPv4 and a shared credential pair.
 * Anonymous mode is explicit, for the owned synthetic source only in CI.
 * This does not change the negotiated transport, clocks, codec or queues. */
static inline gboolean c545d_bind_camera_inputs(GstElement *wide,GstElement *tele,
        const gchar *ipv4,const gchar *user,const gchar *password,gboolean anonymous){
    if(wide==tele||!ipv4||!c545d_binding_null_factory(wide,"rtspsrc")||
       !c545d_binding_null_factory(tele,"rtspsrc")||
       (anonymous?(user||password):(!user||!*user||!password||!*password)))return FALSE;
    GInetAddress *address=g_inet_address_new_from_string(ipv4);
    if(!address)return FALSE;
    if(g_inet_address_get_family(address)!=G_SOCKET_FAMILY_IPV4){
        g_object_unref(address);return FALSE;
    }
    gchar *host=g_inet_address_to_string(address);
    g_object_unref(address);
    gchar *urls[2]={g_strdup_printf("rtsp://%s:554/stream1",host),
                   g_strdup_printf("rtsp://%s:554/stream6",host)};
    GstElement *sources[2]={wide,tele};
    gboolean ok=TRUE;
    for(guint i=0;i<2;i++){
        g_object_set(sources[i],"location",urls[i],"user-id",user,"user-pw",password,NULL);
        gchar *actual=NULL;
        g_object_get(sources[i],"location",&actual,NULL);
        if(g_strcmp0(actual,urls[i]))ok=FALSE;
        g_free(actual);
    }
    g_free(urls[0]);g_free(urls[1]);g_free(host);
    return ok;
}

/* Select the same explicit width in the bus gate and output property.
 * Default fixture remains %010d; product-style %05d is opt-in only.
 * No file creation, namespace reservation or naming conversion here. */
static inline gboolean c545d_bind_native_output_width(GstElement *mux,const gchar *pattern,unsigned digits){
    if(!pattern||!g_path_is_absolute(pattern)||!g_utf8_validate(pattern,-1,NULL)||
       !c545d_binding_null_factory(mux,"splitmuxsink"))return FALSE;
    const gchar *suffix=c545d_fragment_suffix(digits),*slot=strchr(pattern,'%');
    if(!suffix||!slot||slot==pattern||strcmp(slot,suffix)||
       (size_t)(slot-pattern)>C545D_FRAGMENT_PATH_CAP-15u)return FALSE;
    g_object_set(mux,"location",pattern,NULL);
    gchar *actual=NULL;g_object_get(mux,"location",&actual,NULL);
    gboolean ok=!g_strcmp0(actual,pattern);
    g_free(actual);return ok;
}
static inline gboolean c545d_bind_native_output(GstElement *mux,const gchar *pattern){
    return c545d_bind_native_output_width(mux,pattern,10u);
}
#endif
