/* Hosted Windows CI only. Compare socket lifecycle layers; no cameras. */
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <psapi.h>
#include <gio/gio.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(x) do { if (!(x)) { printf("C545D_SOCKET_FAIL,line=%d\n",__LINE__); return 3; } } while(0)
static int snapshot(int arm,int batch){
 HANDLE heap=GetProcessHeap();
 PROCESS_HEAP_ENTRY e; SIZE_T bytes=0; unsigned long count=0, entries=0; DWORD err, handles=0;
 PROCESS_MEMORY_COUNTERS_EX pm;
 memset(&e,0,sizeof(e)); memset(&pm,0,sizeof(pm)); pm.cb=sizeof(pm);
 if(!HeapLock(heap))return 0;
 while(HeapWalk(heap,&e)){
  if(++entries>2000000){HeapUnlock(heap);return 0;}
  if(e.wFlags&PROCESS_HEAP_ENTRY_BUSY){bytes+=e.cbData;if(e.cbData==256)count++;}
 }
 err=GetLastError();
 if(!HeapUnlock(heap)||err!=ERROR_NO_MORE_ITEMS)return 0;
 if(!GetProcessHandleCount(GetCurrentProcess(),&handles)||!GetProcessMemoryInfo(GetCurrentProcess(),(PROCESS_MEMORY_COUNTERS*)&pm,sizeof(pm)))return 0;
 printf("C545D_SOCKET_SNAPSHOT,arm=%d,batch=%d,default256=%lu,busy=%llu,handles=%lu,private=%llu\n",arm,batch,count,(unsigned long long)bytes,(unsigned long)handles,(unsigned long long)pm.PrivateUsage);fflush(stdout);
 return 1;
}
int main(int argc,char **argv){
 int arm,b,i,addrlen=sizeof(struct sockaddr_in),weak=0;
 WSADATA wd; SOCKET listener,peer,raw; struct sockaddr_in addr;
 GInetAddress *ip=NULL; GSocketAddress *ga=NULL;
 if(argc!=2||strlen(argv[1])!=1||argv[1][0]<'0'||argv[1][0]>'4')return 3;
 arm=argv[1][0]-'0';
 CHECK(WSAStartup(MAKEWORD(2,2),&wd)==0);
 listener=socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);CHECK(listener!=INVALID_SOCKET);
 memset(&addr,0,sizeof(addr));addr.sin_family=AF_INET;addr.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
 CHECK(bind(listener,(struct sockaddr*)&addr,sizeof(addr))==0&&listen(listener,8)==0);
 CHECK(getsockname(listener,(struct sockaddr*)&addr,&addrlen)==0);
 if(arm>=2){ip=g_inet_address_new_loopback(G_SOCKET_FAMILY_IPV4);CHECK(ip);ga=g_inet_socket_address_new(ip,ntohs(addr.sin_port));CHECK(ga);}
 for(b=0;b<5;b++){
  for(i=0;i<16;i++){
   GSocket *gs=NULL; GSocketConnection *connection=NULL; GWeakRef ref,cref; gpointer survivor;
   WSAEVENT event=WSA_INVALID_EVENT; char data=0; fd_set readset; struct timeval tv={3,0};
   if(arm<2){
    raw=socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);CHECK(raw!=INVALID_SOCKET);
    CHECK(connect(raw,(struct sockaddr*)&addr,sizeof(addr))==0);
   }else{
    gs=g_socket_new(G_SOCKET_FAMILY_IPV4,G_SOCKET_TYPE_STREAM,G_SOCKET_PROTOCOL_TCP,NULL);CHECK(gs);
    g_weak_ref_init(&ref,gs);g_socket_set_timeout(gs,3);
    CHECK(g_socket_connect(gs,ga,NULL,NULL));
   }
   FD_ZERO(&readset);FD_SET(listener,&readset);CHECK(select(0,&readset,NULL,NULL,&tv)==1);
   peer=accept(listener,NULL,NULL);CHECK(peer!=INVALID_SOCKET);
   if(arm==1){event=WSACreateEvent();CHECK(event!=WSA_INVALID_EVENT);CHECK(WSAEventSelect(raw,event,FD_READ|FD_CLOSE)==0);}
   CHECK(send(peer,"x",1,0)==1);
   if(arm<2){
    if(arm==1){WSANETWORKEVENTS ne;CHECK(WSAWaitForMultipleEvents(1,&event,FALSE,3000,FALSE)==WSA_WAIT_EVENT_0);CHECK(WSAEnumNetworkEvents(raw,event,&ne)==0&&(ne.lNetworkEvents&FD_READ));}
    else{FD_ZERO(&readset);FD_SET(raw,&readset);tv.tv_sec=3;tv.tv_usec=0;CHECK(select(0,&readset,NULL,NULL,&tv)==1);}
    CHECK(recv(raw,&data,1,0)==1&&data=='x');
    if(arm==1)CHECK(WSAEventSelect(raw,NULL,0)==0);
    CHECK(closesocket(raw)==0);
    if(arm==1)CHECK(WSACloseEvent(event));
   }else{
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
   CHECK(closesocket(peer)==0);
  }
  Sleep(2000);
  CHECK(snapshot(arm,b));
 }
 if(ga)g_object_unref(ga);if(ip)g_object_unref(ip);
 CHECK(closesocket(listener)==0);CHECK(WSACleanup()==0);
 printf("C545D_SOCKET_LAYER_PASS,arm=%d,cycles=80,weak_released=%d,loopback=1,leak_proven=0\n",arm,weak);
 return 0;
}
