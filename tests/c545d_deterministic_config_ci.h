/* Matrix fixture only. Production 3600s split is unchanged. */
#ifndef C545D_DETERMINISTIC_CONFIG_CI_H
#define C545D_DETERMINISTIC_CONFIG_CI_H
static guint fixture_seconds(void){
  const gchar *v=g_getenv("C545D_CI_MEDIA_SECONDS");
  if(!v||!g_strcmp0(v,"30"))return 30;
  if(!g_strcmp0(v,"120"))return 120;
  if(!g_strcmp0(v,"300"))return 300;
  if(!g_strcmp0(v,"600"))return 600;
  if(!g_strcmp0(v,"1800"))return 1800;
  if(!g_strcmp0(v,"3900"))return 3900;
  return 0;
}
#endif
