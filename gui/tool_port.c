/* Tools > processes that use a port: the TCP ports that are listened on and the UDP ports that are bound,
   with the process that owns each, and a button that ends the chosen processes.

   Ending a process loses what it has not saved, so it is asked first, with the names. The system
   processes (ids 0 and 4) and this application are never ended here. A process id is reused once its
   process is gone: the process is ended only if it is still the one the list showed (same creation time). */
#define UNICODE
#define _UNICODE
#define _WIN32_WINNT 0x0600
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>
#include <tlhelp32.h>
#include <commctrl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include "tools.h"

typedef struct { int udp,v6; wchar_t addr[72]; unsigned port; DWORD pid; wchar_t name[260],path[520]; uint64_t started; } TpRow;
enum {TP_CAP=4096};
enum {TP_QUERY=1,TP_LABEL=100,TP_PORT=101,TP_LIST=103,TP_KILL=104,TP_STATUS=105};

static unsigned host_port(DWORD p){ return ((p&0xFF)<<8)|((p>>8)&0xFF); }       /* the tables hold it in network order */
static uint64_t started_of(HANDLE process){
    FILETIME c,e,k,u;
    return GetProcessTimes(process,&c,&e,&k,&u)?((uint64_t)c.dwHighDateTime<<32)|c.dwLowDateTime:0;
}
/* one of the four tables of the system; free() it */
static void *table(int udp,ULONG family){
    DWORD size=0; void *t=NULL;
    for(int i=0;i<8;i++){
        DWORD e=udp?GetExtendedUdpTable(t,&size,FALSE,family,UDP_TABLE_OWNER_PID,0)
                   :GetExtendedTcpTable(t,&size,FALSE,family,TCP_TABLE_OWNER_PID_LISTENER,0);
        if(e==NO_ERROR&&t)return t;
        if(e!=ERROR_INSUFFICIENT_BUFFER&&e!=NO_ERROR)break;
        free(t); size+=4096;                         /* it may have grown since it was measured */
        if(!(t=malloc(size)))return NULL;
    }
    free(t); return NULL;
}
static void add(TpRow *out,int *n,int cap,int port,int udp,int v6,const void *addr,DWORD scope,DWORD net_port,DWORD pid){
    unsigned p=host_port(net_port);
    if(*n>=cap||(port>=0&&(unsigned)port!=p))return;
    TpRow *r=&out[(*n)++]; memset(r,0,sizeof *r);
    r->udp=udp; r->v6=v6; r->port=p; r->pid=pid;
    if(!InetNtopW(v6?AF_INET6:AF_INET,(void*)addr,r->addr,56))r->addr[0]=0;
    if(v6&&scope){ wchar_t s[16]; swprintf(s,16,L"%%%lu",(unsigned long)scope); wcscat(r->addr,s); }
}
static int by_port(const void *a,const void *b){
    const TpRow *x=a,*y=b;
    if(x->port!=y->port)return x->port<y->port?-1:1;
    if(x->udp!=y->udp)return x->udp-y->udp;
    if(x->v6!=y->v6)return x->v6-y->v6;
    return x->pid<y->pid?-1:x->pid>y->pid;
}
/* tp_list(port, out, cap) -> count: the ports in use (port < 0: all of them), sorted by port */
int tp_list(int port,TpRow *out,int cap){
    int n=0; void *t;
    if((t=table(0,AF_INET))){ MIB_TCPTABLE_OWNER_PID *x=t;
        for(DWORD i=0;i<x->dwNumEntries;i++)add(out,&n,cap,port,0,0,&x->table[i].dwLocalAddr,0,x->table[i].dwLocalPort,x->table[i].dwOwningPid);
        free(t); }
    if((t=table(0,AF_INET6))){ MIB_TCP6TABLE_OWNER_PID *x=t;
        for(DWORD i=0;i<x->dwNumEntries;i++)add(out,&n,cap,port,0,1,x->table[i].ucLocalAddr,x->table[i].dwLocalScopeId,x->table[i].dwLocalPort,x->table[i].dwOwningPid);
        free(t); }
    if((t=table(1,AF_INET))){ MIB_UDPTABLE_OWNER_PID *x=t;
        for(DWORD i=0;i<x->dwNumEntries;i++)add(out,&n,cap,port,1,0,&x->table[i].dwLocalAddr,0,x->table[i].dwLocalPort,x->table[i].dwOwningPid);
        free(t); }
    if((t=table(1,AF_INET6))){ MIB_UDP6TABLE_OWNER_PID *x=t;
        for(DWORD i=0;i<x->dwNumEntries;i++)add(out,&n,cap,port,1,1,x->table[i].ucLocalAddr,x->table[i].dwLocalScopeId,x->table[i].dwLocalPort,x->table[i].dwOwningPid);
        free(t); }
    /* the name of each process: from the snapshot, which also names processes that cannot be opened */
    HANDLE snap=CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS,0);
    if(snap!=INVALID_HANDLE_VALUE){
        PROCESSENTRY32W e; e.dwSize=sizeof e;
        if(Process32FirstW(snap,&e))do{
            for(int i=0;i<n;i++)if(out[i].pid==e.th32ProcessID){ wcsncpy(out[i].name,e.szExeFile,259); out[i].name[259]=0; }
        }while(Process32NextW(snap,&e));
        CloseHandle(snap);
    }
    for(int i=0;i<n;i++){
        TpRow *r=&out[i];
        if(r->pid==0)wcscpy(r->name,L"System Idle Process");
        else if(r->pid==4&&!r->name[0])wcscpy(r->name,L"System");
        HANDLE p=r->pid?OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,r->pid):NULL;
        if(p){
            DWORD len=519;
            if(!QueryFullProcessImageNameW(p,0,r->path,&len))r->path[0]=0;
            r->started=started_of(p);
            CloseHandle(p);
        }
    }
    qsort(out,n,sizeof *out,by_port);
    return n;
}
/* tp_kill(pid, started) -> 0: ended. Otherwise a Windows error code; ERROR_NOT_FOUND when the process
   with that id is no longer the one that was listed (started: its creation time, 0 when unknown). */
DWORD tp_kill(DWORD pid,uint64_t started){
    if(pid==0||pid==4||pid==GetCurrentProcessId())return ERROR_ACCESS_DENIED;
    HANDLE p=OpenProcess(PROCESS_TERMINATE|SYNCHRONIZE|PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid);
    if(!p){ DWORD e=GetLastError(); return e==ERROR_INVALID_PARAMETER?ERROR_NOT_FOUND:e?e:ERROR_ACCESS_DENIED; }
    DWORD e=0;
    if(started&&started_of(p)!=started)e=ERROR_NOT_FOUND;
    else if(!TerminateProcess(p,1)){ e=GetLastError(); if(!e)e=ERROR_ACCESS_DENIED; }
    else WaitForSingleObject(p,3000);                /* its ports are free once it is gone */
    CloseHandle(p);
    return e;
}

/* ---------------------------------------------------------------- the window */
static TpRow rows[TP_CAP];
static int row_count;

static void fill(HWND h){
    HWND list=GetDlgItem(h,TP_LIST); wchar_t t[80],status[160]; int port=-1;
    GetDlgItemTextW(h,TP_PORT,t,20);
    { wchar_t *s=t,*end; while(*s==L' ')s++;
      if(*s){
          unsigned long v=wcstoul(s,&end,10); while(*end==L' ')end++;
          if(*end||v<1||v>65535){ msgbox(h,L"포트 번호는 1에서 65535 사이의 숫자입니다. 비워 두면 모든 포트를 보여 줍니다.",MB_OK|MB_ICONWARNING); return; }
          port=(int)v;
      } }
    row_count=tp_list(port,rows,TP_CAP);
    SendMessageW(list,WM_SETREDRAW,0,0);
    SendMessageW(list,LVM_DELETEALLITEMS,0,0);
    for(int i=0;i<row_count;i++){
        TpRow *r=&rows[i];
        tl_cell(list,i,0,r->udp?(r->v6?L"UDP (IPv6)":L"UDP"):(r->v6?L"TCP (IPv6)":L"TCP"));
        tl_cell(list,i,1,r->addr);
        swprintf(t,80,L"%u",r->port); tl_cell(list,i,2,t);
        swprintf(t,80,L"%lu",(unsigned long)r->pid); tl_cell(list,i,3,t);
        tl_cell(list,i,4,r->name[0]?r->name:L"(알 수 없음)");
        tl_cell(list,i,5,r->path);
    }
    SendMessageW(list,WM_SETREDRAW,1,0); InvalidateRect(list,NULL,TRUE);
    if(port<0)swprintf(status,160,L"사용 중인 포트 %d개 (TCP는 듣고 있는 포트, UDP는 열린 포트)",row_count);
    else if(row_count)swprintf(status,160,L"포트 %d: %d개",port,row_count);
    else swprintf(status,160,L"포트 %d: 사용 중인 프로세스 없음",port);
    SetDlgItemTextW(h,TP_STATUS,status);
}
static void explain(DWORD e,wchar_t *out,int cap){
    if(e==ERROR_ACCESS_DENIED)wcsncpy(out,L"권한이 없습니다. BeCompare를 관리자 권한으로 실행해야 합니다.",cap);
    else if(e==ERROR_NOT_FOUND)wcsncpy(out,L"이미 끝난 프로세스입니다.",cap);
    else swprintf(out,cap,L"오류 %lu",(unsigned long)e);
    out[cap-1]=0;
}
static void kill_selected(HWND h){
    HWND list=GetDlgItem(h,TP_LIST); int picked[64],n=0,i=-1; TlBuf text={0};
    while((i=(int)SendMessageW(list,LVM_GETNEXTITEM,i,LVNI_SELECTED))>=0&&i<row_count){
        int seen=0;
        for(int k=0;k<n;k++)if(rows[picked[k]].pid==rows[i].pid)seen=1;      /* one process may hold several ports */
        if(!seen&&n<64)picked[n++]=i;
    }
    if(!n){ msgbox(h,L"종료할 프로세스의 줄을 목록에서 고르세요.",MB_OK|MB_ICONINFORMATION); return; }
    for(int k=0;k<n;k++){
        DWORD pid=rows[picked[k]].pid;
        if(pid==0||pid==4){ msgbox(h,L"시스템 프로세스(PID 0, 4)는 종료할 수 없습니다.",MB_OK|MB_ICONWARNING); return; }
        if(pid==GetCurrentProcessId()){ msgbox(h,L"BeCompare 자신은 여기서 종료할 수 없습니다.",MB_OK|MB_ICONWARNING); return; }
    }
    tl_cat(&text,L"다음 프로세스를 강제로 종료합니다. 그 프로세스에서 저장하지 않은 작업은 사라집니다.\n\n");
    for(int k=0;k<n;k++){ TpRow *r=&rows[picked[k]]; tl_catf(&text,L"    %ls (PID %lu, 포트 %u)\n",r->name[0]?r->name:L"(알 수 없음)",(unsigned long)r->pid,r->port); }
    tl_cat(&text,L"\n계속할까요?");
    int go=text.p&&!text.failed&&msgbox(h,text.p,MB_YESNO|MB_ICONWARNING)==IDYES;
    free(text.p);
    if(!go)return;
    TlBuf failed={0};
    for(int k=0;k<n;k++){
        TpRow *r=&rows[picked[k]]; DWORD e=tp_kill(r->pid,r->started);
        if(e){ wchar_t why[120]; explain(e,why,120); tl_catf(&failed,L"    %ls (PID %lu): %ls\n",r->name[0]?r->name:L"(알 수 없음)",(unsigned long)r->pid,why); }
    }
    fill(h);
    if(failed.p){
        TlBuf m={0}; tl_cat(&m,L"종료하지 못한 프로세스가 있습니다.\n\n"); tl_cat(&m,failed.p);
        if(m.p)msgbox(h,m.p,MB_OK|MB_ICONWARNING);
        free(m.p); free(failed.p);
    }
}
static void build(HWND h){
    tl_child(h,L"STATIC",L"포트 번호",SS_CENTERIMAGE,TP_LABEL);
    HWND port=tl_child(h,L"EDIT",L"",WS_TABSTOP|WS_BORDER|ES_NUMBER|ES_AUTOHSCROLL,TP_PORT);
    SendMessageW(port,EM_SETLIMITTEXT,5,0);
    tl_child(h,L"BUTTON",L"조회",WS_TABSTOP|BS_DEFPUSHBUTTON,TP_QUERY);
    tl_child(h,L"STATIC",L"",SS_CENTERIMAGE|SS_ENDELLIPSIS,TP_STATUS);
    HWND list=tl_child(h,L"SysListView32",L"",WS_TABSTOP|WS_BORDER|LVS_REPORT|LVS_SHOWSELALWAYS|LVS_NOSORTHEADER,TP_LIST);
    SendMessageW(list,LVM_SETEXTENDEDLISTVIEWSTYLE,0,LVS_EX_FULLROWSELECT);
    tl_column(list,0,L"프로토콜",tl_sc(86)); tl_column(list,1,L"주소",tl_sc(130)); tl_column(list,2,L"포트",tl_sc(60));
    tl_column(list,3,L"PID",tl_sc(64)); tl_column(list,4,L"프로세스",tl_sc(150)); tl_column(list,5,L"경로",tl_sc(300));
    tl_child(h,L"BUTTON",L"프로세스 종료",WS_TABSTOP|BS_PUSHBUTTON,TP_KILL);
    tl_child(h,L"BUTTON",L"닫기",WS_TABSTOP|BS_PUSHBUTTON,IDCANCEL);
    fill(h);
}
static void layout(HWND h,int w,int ht){
    int m=tl_sc(14),row=tl_sc(26),bw=tl_sc(112),bh=tl_sc(30),by=ht-m-bh,top=m+row+tl_sc(10);
    tl_move(h,TP_LABEL,m,m,tl_sc(64),row);
    tl_move(h,TP_PORT,m+tl_sc(68),m,tl_sc(80),row);
    tl_move(h,TP_QUERY,m+tl_sc(156),m,tl_sc(72),row);
    tl_move(h,TP_STATUS,m+tl_sc(240),m,w-2*m-tl_sc(240),row);
    tl_move(h,TP_LIST,m,top,w-2*m,by-top-tl_sc(12));
    tl_move(h,TP_KILL,m,by,bw,bh);
    tl_move(h,IDCANCEL,w-m-tl_sc(92),by,tl_sc(92),bh);
}
static void command(HWND h,int id,int code){
    (void)code;
    if(id==TP_QUERY)fill(h);
    else if(id==TP_KILL)kill_selected(h);
}
/* tool_port_show(frame): Tools > processes that use a port */
void tool_port_show(HWND frame){
    static const ToolDlg d={L"BCToolPort",L"포트 사용 프로세스",860,480,520,280,build,layout,command,NULL,NULL};
    tl_modal(frame,&d);
}
