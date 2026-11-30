/* Hosted Windows CI only. Compare socket lifecycle layers; no cameras. */
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <psapi.h>
#ifndef RAW_ONLY
#include <gio/gio.h>
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(x) do { if (!(x)) { printf("C545D_SOCKET_FAIL,line=%d\n",__LINE__); return 3; } } while(0)
static unsigned long long ids[4096];
static int trace_gate(const char *signal,const char *ack){
 char root[MAX_PATH],a[MAX_PATH],b[MAX_PATH];DWORD n;
 HANDLE h;ULONGLONG start;
 n=GetEnvironmentVariableA("C545D_SOCKET_TRACE_PRIVATE",root,MAX_PATH);
 if(!n||n>=MAX_PATH)return 0;
 if(sprintf_s(a,sizeof(a),"%s\\%s",root,signal)<0||sprintf_s(b,sizeof(b),"%s\\%s",root,ack)<0)return 0;
 h=CreateFileA(a,GENERIC_WRITE,0,NULL,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,NULL);
 if(h==INVALID_HANDLE_VALUE)return 0;
 if(!CloseHandle(h))return 0;
 start=GetTickCount64();
 while(GetFileAttributesA(b)==INVALID_FILE_ATTRIBUTES){
  if(GetTickCount64()-start>120000)return 0;
  Sleep(50);
 }
 return 1;
}
static int snapshot(int arm,int batch){
 HANDLE heap=GetProcessHeap();
 PROCESS_HEAP_ENTRY e; SIZE_T bytes=0; unsigned long count=0, entries=0; DWORD err, handles=0;
 PROCESS_MEMORY_COUNTERS_EX pm; LARGE_INTEGER begin,end,freq;
 char root[MAX_PATH],path[MAX_PATH]; unsigned long long header[3]; DWORD n,written; HANDLE file;
 memset(&e,0,sizeof(e)); memset(&pm,0,sizeof(pm)); pm.cb=sizeof(pm);
 if(!QueryPerformanceFrequency(&freq)||!QueryPerformanceCounter(&begin)||!HeapLock(heap))return 0;
 while(HeapWalk(heap,&e)){
  if(++entries>2000000){HeapUnlock(heap);return 0;}
  if(e.wFlags&PROCESS_HEAP_ENTRY_BUSY){bytes+=e.cbData;if(e.cbData==256){if(count>=4096){HeapUnlock(heap);return 0;}ids[count++]=(unsigned long long)(ULONG_PTR)e.lpData;}}
 }
 err=GetLastError();
 if(!HeapUnlock(heap)||err!=ERROR_NO_MORE_ITEMS||!QueryPerformanceCounter(&end))return 0;
 n=GetEnvironmentVariableA("C545D_SOCKET_TRACE_PRIVATE",root,MAX_PATH);
 if(!n||n>=MAX_PATH||sprintf_s(path,sizeof(path),"%s\\ids-%d.bin",root,batch+1)<0)return 0;
 file=CreateFileA(path,GENERIC_WRITE,0,NULL,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,NULL);
 if(file==INVALID_HANDLE_VALUE)return 0;
 header[0]=(unsigned long long)(batch+1);header[1]=(unsigned long long)(ULONG_PTR)heap;header[2]=count;
 if(!WriteFile(file,header,sizeof(header),&written,NULL)||written!=sizeof(header)||
    !WriteFile(file,ids,count*8,&written,NULL)||written!=count*8){CloseHandle(file);return 0;}
 if(!CloseHandle(file))return 0;
 printf("C545D_HEAP_QPC,generation=%d,phase=settle_2s,begin=%lld,end=%lld,freq=%lld\n",batch+1,begin.QuadPart,end.QuadPart,freq.QuadPart);
 printf("C545D_HEAP_EXACT,generation=%d,phase=settle_2s,size=256,blocks=%lu\n",batch+1,count);
 if(!GetProcessHandleCount(GetCurrentProcess(),&handles)||!GetProcessMemoryInfo(GetCurrentProcess(),(PROCESS_MEMORY_COUNTERS*)&pm,sizeof(pm)))return 0;
 printf("C545D_SOCKET_SNAPSHOT,arm=%d,batch=%d,default256=%lu,busy=%llu,handles=%lu,private=%llu\n",arm,batch,count,(unsigned long long)bytes,(unsigned long)handles,(unsigned long long)pm.PrivateUsage);fflush(stdout);
 return 1;
}
int main(int argc,char **argv){
 int arm,b,i,addrlen=sizeof(struct sockaddr_in),weak=0;
 WSADATA wd; SOCKET listener,peer,raw; struct sockaddr_in addr;
 WSAEVENT shared=WSA_INVALID_EVENT; unsigned int event_created=0,event_closed=0;
#ifndef RAW_ONLY
 GInetAddress *ip=NULL; GSocketAddress *ga=NULL;
#endif
 if(argc!=2||strlen(argv[1])!=1||argv[1][0]<'0'||argv[1][0]>'5')return 3;
 arm=argv[1][0]-'0';
#ifdef RAW_ONLY
 CHECK(arm==1||arm==5);CHECK(!GetModuleHandleW(L"gio-2.0-0.dll")&&!GetModuleHandleW(L"glib-2.0-0.dll"));
 printf("C545D_SOCKET_MODULE_IDENTITY,raw_only=1,gio_loaded=0,glib_loaded=0\n");
#else
 {
  const wchar_t *names[]={L"gio-2.0-0.dll",L"glib-2.0-0.dll"};
  const wchar_t *vars[]={L"C545D_SOCKET_EXPECT_GIO",L"C545D_SOCKET_EXPECT_GLIB"};
  wchar_t path[32768],expected[32768];
  for(i=0;i<2;i++){
   HMODULE m=GetModuleHandleW(names[i]);DWORD n,k;
   CHECK(m);n=GetModuleFileNameW(m,path,32768);k=GetEnvironmentVariableW(vars[i],expected,32768);
   CHECK(n>0&&n<32768&&k>0&&k<32768&&_wcsicmp(path,expected)==0);
  }
  printf("C545D_SOCKET_MODULE_IDENTITY,raw_only=0,gio_loaded=1,glib_loaded=1,exact_paths=2\n");
 }
#endif
 CHECK(trace_gate("pre.signal","go.signal"));
 CHECK(WSAStartup(MAKEWORD(2,2),&wd)==0);
 if(arm==5){shared=WSACreateEvent();CHECK(shared!=WSA_INVALID_EVENT);event_created++;}
 listener=socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);CHECK(listener!=INVALID_SOCKET);
 memset(&addr,0,sizeof(addr));addr.sin_family=AF_INET;addr.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
 CHECK(bind(listener,(struct sockaddr*)&addr,sizeof(addr))==0&&listen(listener,8)==0);
 CHECK(getsockname(listener,(struct sockaddr*)&addr,&addrlen)==0);
#ifndef RAW_ONLY
 if(arm>=2){ip=g_inet_address_new_loopback(G_SOCKET_FAMILY_IPV4);CHECK(ip);ga=g_inet_socket_address_new(ip,ntohs(addr.sin_port));CHECK(ga);}
#endif
 for(b=0;b<5;b++){
  for(i=0;i<64;i++){
#ifndef RAW_ONLY
   GSocket *gs=NULL; GSocketConnection *connection=NULL; GWeakRef ref,cref; gpointer survivor;
#endif
   WSAEVENT event=WSA_INVALID_EVENT; char data=0; fd_set readset; struct timeval tv={3,0};
   if(arm<2||arm==5){
    raw=socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);CHECK(raw!=INVALID_SOCKET);
    CHECK(connect(raw,(struct sockaddr*)&addr,sizeof(addr))==0);
   }
#ifndef RAW_ONLY
   else{
    gs=g_socket_new(G_SOCKET_FAMILY_IPV4,G_SOCKET_TYPE_STREAM,G_SOCKET_PROTOCOL_TCP,NULL);CHECK(gs);
    g_weak_ref_init(&ref,gs);g_socket_set_timeout(gs,3);
    CHECK(g_socket_connect(gs,ga,NULL,NULL));
   }
#endif
   FD_ZERO(&readset);FD_SET(listener,&readset);CHECK(select(0,&readset,NULL,NULL,&tv)==1);
   peer=accept(listener,NULL,NULL);CHECK(peer!=INVALID_SOCKET);
   if(arm==1||arm==5){
    if(arm==5){event=shared;CHECK(WSAResetEvent(event));}
    else{event=WSACreateEvent();CHECK(event!=WSA_INVALID_EVENT);event_created++;}
    CHECK(WSAEventSelect(raw,event,FD_READ|FD_CLOSE)==0);
   }
   CHECK(send(peer,"x",1,0)==1);
   if(arm<2||arm==5){
    if(arm==1||arm==5){WSANETWORKEVENTS ne;CHECK(WSAWaitForMultipleEvents(1,&event,FALSE,3000,FALSE)==WSA_WAIT_EVENT_0);CHECK(WSAEnumNetworkEvents(raw,event,&ne)==0&&(ne.lNetworkEvents&FD_READ));}
    else{FD_ZERO(&readset);FD_SET(raw,&readset);tv.tv_sec=3;tv.tv_usec=0;CHECK(select(0,&readset,NULL,NULL,&tv)==1);}
    CHECK(recv(raw,&data,1,0)==1&&data=='x');
    if(arm==1||arm==5)CHECK(WSAEventSelect(raw,NULL,0)==0);
    CHECK(closesocket(raw)==0);
    if(arm==1){CHECK(WSACloseEvent(event));event_closed++;}
   }
#ifndef RAW_ONLY
   else{
    if(arm>=3)CHECK(g_socket_condition_wait(gs,G_IO_IN,NULL,NULL));
    CHECK(g_socket_receive(gs,&data,1,NULL,NULL)==1&&data=='x');
    if(arm==4){
     connection=g_socket_connection_factory_create_connection(gs);CHECK(connection);
     g_weak_ref_init(&cref,connection);
     CHECK(g_io_stream_close(G_IO_STREAM(connection),NULL,NULL));
     g_object_unref(connection);
     survivor=g_weak_ref_get(&cref);CHECK(!survivor);g_weak_ref_clear(&cref);weak++;
    }else CHECK(g_socket_close(gs,NULL));
    g_object_unref(gs);
    survivor=g_weak_ref_get(&ref);CHECK(!survivor);g_weak_ref_clear(&ref);weak++;
   }
#endif
   CHECK(closesocket(peer)==0);
  }
  Sleep(2000);
  CHECK(snapshot(arm,b));
 }
#ifndef RAW_ONLY
 if(ga)g_object_unref(ga);if(ip)g_object_unref(ip);
#endif
 CHECK(closesocket(listener)==0);
 if(shared!=WSA_INVALID_EVENT){CHECK(WSACloseEvent(shared));event_closed++;}
 CHECK(event_created==(arm==5?1:320)&&event_created==event_closed);
 printf("C545D_SOCKET_EVENT_COUNTS,arm=%d,created=%u,closed=%u\n",arm,event_created,event_closed);fflush(stdout);
 CHECK(trace_gate("post.signal","ack.signal"));
 CHECK(WSACleanup()==0);
#ifdef RAW_ONLY
 CHECK(!GetModuleHandleW(L"gio-2.0-0.dll")&&!GetModuleHandleW(L"glib-2.0-0.dll"));
#endif
 printf("C545D_SOCKET_LAYER_PASS,arm=%d,cycles=320,weak_released=%d,loopback=1,leak_proven=0\n",arm,weak);
 return 0;
}
