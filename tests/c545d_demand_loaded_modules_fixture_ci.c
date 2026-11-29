/* Windows hosted CI fixture only; no actual GStreamer or recording. */
#include <windows.h>
#include <stdio.h>
#include <string.h>
int main(int argc,char **argv){
  char guard[32];
  if(GetEnvironmentVariableA("RUNNER_ENVIRONMENT",guard,sizeof guard)!=13||
     strcmp(guard,"github-hosted")||argc!=2)return 2;
  HMODULE gio=LoadLibraryW(L".\\gio-2.0-0.dll");
  HMODULE glib=LoadLibraryW(!strcmp(argv[1],"alternate")?
      L".\\alternate\\glib-2.0-0.dll":L".\\glib-2.0-0.dll");
  if(!gio||!glib)return 3;
  puts("C545D_MODULE_FIXTURE_READY");fflush(stdout);
  Sleep(30000);
  FreeLibrary(glib);FreeLibrary(gio);
  return 0;
}
