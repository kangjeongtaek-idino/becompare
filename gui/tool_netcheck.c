/* Tools > network check: ping, the route to a host (tracert), a name lookup (nslookup), the connections
   of this computer (netstat) and whether a TCP port answers (what telnet host port is used for).

   ping, tracert, nslookup and netstat are the programs of Windows (System32), run without a window; what
   they print is shown as it comes. The port check connects by itself: the telnet client is not installed
   on most computers. The lookup first asks the system the way programs do - that answer includes the
   hosts file - and then runs nslookup, which asks the DNS server only.

   The host goes onto a command line, so it is checked first: letters, digits, '.', '-', '_' and ':' only,
   and it does not begin with '-' (it cannot become an option or a second command).
   The work is done by a thread that posts its output to the window; Stop ends the program it runs. */
#define UNICODE
#define _UNICODE
#define _WIN32_WINNT 0x0600
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include "tools.h"

enum {NC_PING,NC_PORT,NC_LOOKUP,NC_TRACE,NC_NETSTAT};
enum {C_RUN=1,C_KIND=100,C_HOST,C_PORT,C_STOP,C_OUT,C_COPY,C_STATUS,C_LKIND=120,C_LHOST,C_LPORT};
enum {M_TEXT=WM_APP+1,M_DONE=WM_APP+2};
typedef struct { HWND h; int kind,port; wchar_t host[260]; } Job;

static HANDLE worker,child;
static volatile LONG stopping;
static CRITICAL_SECTION lock;
static int lock_ready;

static void say(const Job *j,const wchar_t *text){ wchar_t *copy=_wcsdup(text); if(copy&&!PostMessageW(j->h,M_TEXT,0,(LPARAM)copy))free(copy); }
static void sayf(const Job *j,const wchar_t *format,...){
    wchar_t t[1024]; va_list a; va_start(a,format);
    int n=_vsnwprintf(t,1023,format,a); va_end(a);
    t[n<0||n>1023?1023:n]=0; say(j,t);
}
/* one line of a program: bytes in the code page of the console -> the window. port > 0 (netstat): only the
   lines of that port, and the lines that are not connections (headings). */
static void line_out(const Job *j,const char *s,int n,int port){
    wchar_t w[4200];
    if(port>0){
        char key[16],copy[2048]; int len=n<2047?n:2047,keep=0; memcpy(copy,s,len); copy[len]=0;
        snprintf(key,16,":%d",port);
        if(!strstr(copy,"TCP")&&!strstr(copy,"UDP"))keep=1;
        for(const char *p=copy;!keep&&(p=strstr(p,key));p++){ char c=p[strlen(key)]; if(c<'0'||c>'9')keep=1; }
        if(!keep)return;
    }
    int m=MultiByteToWideChar(CP_OEMCP,0,s,n,w,4190);
    while(m&&(w[m-1]==L'\r'||w[m-1]==L'\n'))m--;
    w[m]=L'\r'; w[m+1]=L'\n'; w[m+2]=0;
    say(j,w);
}
/* runs a program of System32 and shows what it prints; -> its exit code, -1 when it could not be started */
static int run(const Job *j,const wchar_t *program,const wchar_t *args,int port){
    wchar_t cmd[1200],sys[400]; HANDLE rd,wr,nul; SECURITY_ATTRIBUTES sa={sizeof sa,NULL,TRUE}; STARTUPINFOW si; PROCESS_INFORMATION pi;
    UINT n=GetSystemDirectoryW(sys,400); if(!n||n>=400)return -1;
    swprintf(cmd,1200,L"\"%ls\\%ls\" %ls",sys,program,args);
    sayf(j,L"> %ls %ls\r\n",program,args);
    if(!CreatePipe(&rd,&wr,&sa,0))return -1;
    SetHandleInformation(rd,HANDLE_FLAG_INHERIT,0);
    nul=CreateFileW(L"NUL",GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,&sa,OPEN_EXISTING,0,NULL);
    memset(&si,0,sizeof si); si.cb=sizeof si; si.dwFlags=STARTF_USESTDHANDLES; si.hStdOutput=wr; si.hStdError=wr; si.hStdInput=nul;
    BOOL started=CreateProcessW(NULL,cmd,NULL,NULL,TRUE,CREATE_NO_WINDOW,NULL,sys,&si,&pi);
    CloseHandle(wr); if(nul!=INVALID_HANDLE_VALUE)CloseHandle(nul);
    if(!started){ CloseHandle(rd); sayf(j,L"%ls 실행 실패 (오류 %lu)\r\n",program,(unsigned long)GetLastError()); return -1; }
    CloseHandle(pi.hThread);
    EnterCriticalSection(&lock); child=pi.hProcess; LeaveCriticalSection(&lock);
    if(stopping)TerminateProcess(pi.hProcess,1);
    char buf[4096]; int have=0; DWORD got;
    while(ReadFile(rd,buf+have,sizeof buf-have,&got,NULL)&&got){
        have+=got; int start=0;
        for(int i=0;i<have;i++)if(buf[i]=='\n'){ line_out(j,buf+start,i+1-start,port); start=i+1; }
        if(start==0&&have==(int)sizeof buf){ line_out(j,buf,have,port); start=have; }      /* a line longer than the buffer */
        memmove(buf,buf+start,have-start); have-=start;
    }
    if(have)line_out(j,buf,have,port);
    CloseHandle(rd);
    WaitForSingleObject(pi.hProcess,5000);
    DWORD code=0; GetExitCodeProcess(pi.hProcess,&code);
    EnterCriticalSection(&lock); child=NULL; LeaveCriticalSection(&lock);
    CloseHandle(pi.hProcess);
    return (int)code;
}
static void address(const struct sockaddr *a,wchar_t *out){            /* out: wchar[80] */
    out[0]=0;
    if(a->sa_family==AF_INET)InetNtopW(AF_INET,&((struct sockaddr_in*)a)->sin_addr,out,64);
    else if(a->sa_family==AF_INET6)InetNtopW(AF_INET6,&((struct sockaddr_in6*)a)->sin6_addr,out,64);
}
/* the addresses the system gives for the name, the way a program gets them (hosts file, then DNS) */
static ADDRINFOW *resolve(const Job *j,int port){
    ADDRINFOW hints,*list=NULL; wchar_t service[16]; WSADATA d;
    if(WSAStartup(0x0202,&d)){ say(j,L"네트워크를 쓸 수 없습니다.\r\n"); return NULL; }
    memset(&hints,0,sizeof hints); hints.ai_family=AF_UNSPEC; hints.ai_socktype=SOCK_STREAM;
    swprintf(service,16,L"%d",port);
    int e=GetAddrInfoW(j->host,port?service:NULL,&hints,&list);
    if(e||!list){ sayf(j,L"이름을 찾지 못했습니다: %ls (오류 %d)\r\n",j->host,e); return NULL; }
    return list;
}
static const wchar_t *why(int e,wchar_t *other){
    switch(e){
    case WSAECONNREFUSED: return L"연결 거부 (그 포트를 듣는 프로그램이 없음)";
    case WSAETIMEDOUT: return L"응답 없음 (시간 초과)";
    case WSAENETUNREACH: case WSAEHOSTUNREACH: return L"대상에 도달할 수 없음";
    case WSAEACCES: return L"허용되지 않음 (방화벽)";
    }
    swprintf(other,40,L"오류 %d",e); return other;
}
/* does the port answer: connects to each address of the host in turn until one answers */
static int port_check(const Job *j){
    ADDRINFOW *list=resolve(j,j->port); int answered=0,tried=0; wchar_t t[80],other[40];
    if(!list)return 1;
    for(ADDRINFOW *a=list;a&&!answered&&!stopping&&tried<8;a=a->ai_next,tried++){
        address(a->ai_addr,t);
        sayf(j,a->ai_family==AF_INET6?L"[%ls]:%d 연결 중... ":L"%ls:%d 연결 중... ",t,j->port);
        SOCKET s=socket(a->ai_family,SOCK_STREAM,IPPROTO_TCP); u_long on=1; DWORD t0=GetTickCount(); int e=0,finished=0;
        if(s==INVALID_SOCKET){ sayf(j,L"실패: 오류 %d\r\n",WSAGetLastError()); continue; }
        ioctlsocket(s,FIONBIO,&on);
        if(connect(s,a->ai_addr,(int)a->ai_addrlen)==0)finished=1;
        else if(WSAGetLastError()!=WSAEWOULDBLOCK){ e=WSAGetLastError(); finished=1; }
        while(!finished&&!stopping&&GetTickCount()-t0<5000){             /* in short waits: Stop is heard at once */
            fd_set wr,ex; struct timeval tv={0,100000}; FD_ZERO(&wr); FD_ZERO(&ex); FD_SET(s,&wr); FD_SET(s,&ex);
            if(select(0,NULL,&wr,&ex,&tv)>0){
                int len=sizeof e; e=0;
                if(FD_ISSET(s,&ex)){ getsockopt(s,SOL_SOCKET,SO_ERROR,(char*)&e,&len); if(!e)e=WSAECONNREFUSED; }
                finished=1;
            }
        }
        closesocket(s);
        if(stopping&&!finished){ say(j,L"중지\r\n"); break; }
        if(!finished)e=WSAETIMEDOUT;
        if(e)sayf(j,L"실패: %ls\r\n",why(e,other));
        else{ sayf(j,L"연결 성공 (%lu ms)\r\n",(unsigned long)(GetTickCount()-t0)); answered=1; }
    }
    FreeAddrInfoW(list);
    if(!stopping)sayf(j,answered?L"\r\n포트 %d: 열려 있음\r\n":L"\r\n포트 %d: 연결 실패\r\n",j->port);
    return !answered;
}
static DWORD WINAPI work(void *arg){
    Job *j=arg; int code=0; wchar_t args[400];
    switch(j->kind){
    case NC_PING: swprintf(args,400,L"-n 4 %ls",j->host); code=run(j,L"ping.exe",args,0); break;
    case NC_TRACE: swprintf(args,400,L"-d -w 2000 %ls",j->host); code=run(j,L"tracert.exe",args,0); break;
    case NC_NETSTAT: code=run(j,L"netstat.exe",L"-ano",j->port); break;
    case NC_PORT: code=port_check(j); break;
    case NC_LOOKUP: {
        say(j,L"[시스템 해석: 프로그램이 실제로 쓰는 주소, hosts 파일 포함]\r\n");
        ADDRINFOW *list=resolve(j,0); wchar_t t[80];
        for(ADDRINFOW *a=list;a;a=a->ai_next){ address(a->ai_addr,t); if(t[0])sayf(j,L"    %ls\r\n",t); }
        if(list)FreeAddrInfoW(list);
        if(!stopping){ say(j,L"\r\n[DNS 서버 조회: nslookup, hosts 파일은 보지 않음]\r\n"); code=run(j,L"nslookup.exe",j->host,0); }
        break; }
    }
    PostMessageW(j->h,M_DONE,(WPARAM)code,stopping);
    free(j);
    return 0;
}

/* ---------------------------------------------------------------- the window */
static int kind_of(HWND h){ return (int)SendDlgItemMessageW(h,C_KIND,CB_GETCURSEL,0,0); }
static void enable(HWND h){
    int k=kind_of(h),busy=worker!=NULL;
    EnableWindow(GetDlgItem(h,C_HOST),k!=NC_NETSTAT); EnableWindow(GetDlgItem(h,C_LHOST),k!=NC_NETSTAT);
    EnableWindow(GetDlgItem(h,C_PORT),k==NC_PORT||k==NC_NETSTAT); EnableWindow(GetDlgItem(h,C_LPORT),k==NC_PORT||k==NC_NETSTAT);
    EnableWindow(GetDlgItem(h,C_RUN),!busy); EnableWindow(GetDlgItem(h,C_STOP),busy); EnableWindow(GetDlgItem(h,C_KIND),!busy);
    SetDlgItemTextW(h,C_LPORT,k==NC_NETSTAT?L"포트(선택)":L"포트");
}
static int valid_host(const wchar_t *s){
    size_t n=wcslen(s);
    if(!n||n>253||s[0]==L'-')return 0;
    for(size_t i=0;i<n;i++){
        wchar_t c=s[i];
        if(!((c>=L'a'&&c<=L'z')||(c>=L'A'&&c<=L'Z')||(c>=L'0'&&c<=L'9')||c==L'.'||c==L'-'||c==L'_'||c==L':'))return 0;
    }
    return 1;
}
static void start(HWND h){
    wchar_t host[300],port[16],*s=host,*e; int k=kind_of(h),p=0;
    if(worker)return;
    GetDlgItemTextW(h,C_HOST,host,300); GetDlgItemTextW(h,C_PORT,port,16);
    while(*s==L' ')s++;
    e=s+wcslen(s); while(e>s&&e[-1]==L' ')*--e=0;
    if(k!=NC_NETSTAT&&!valid_host(s)){
        msgbox(h,L"대상에 호스트 이름이나 IP 주소를 넣으세요. 영문자, 숫자, '.', '-', '_', ':'만 쓸 수 있습니다.\n예: example.com, 192.168.0.1",MB_OK|MB_ICONWARNING); return; }
    if(k==NC_PORT||k==NC_NETSTAT){
        wchar_t *end; const wchar_t *t=port; while(*t==L' ')t++;
        unsigned long v=wcstoul(t,&end,10); while(*end==L' ')end++;
        if(*t&&(*end||v<1||v>65535)){ msgbox(h,L"포트는 1에서 65535 사이의 숫자입니다.",MB_OK|MB_ICONWARNING); return; }
        if(!*t&&k==NC_PORT){ msgbox(h,L"연결을 확인할 포트 번호를 넣으세요. 예: 80, 443, 3306",MB_OK|MB_ICONWARNING); return; }
        p=*t?(int)v:0;
    }
    Job *j=calloc(1,sizeof *j); if(!j)return;
    j->h=h; j->kind=k; j->port=p; wcscpy(j->host,k==NC_NETSTAT?L"":s);
    if(!lock_ready){ InitializeCriticalSection(&lock); lock_ready=1; }
    stopping=0;
    SetDlgItemTextW(h,C_OUT,L"");
    worker=CreateThread(NULL,0,work,j,0,NULL);
    if(!worker){ free(j); return; }
    SetDlgItemTextW(h,C_STATUS,L"실행 중...");
    enable(h);
}
static void stop(void){
    if(!worker)return;
    InterlockedExchange(&stopping,1);
    EnterCriticalSection(&lock); if(child)TerminateProcess(child,1); LeaveCriticalSection(&lock);
}
static int message(HWND h,UINT msg,WPARAM w,LPARAM l){
    if(msg==M_TEXT){
        HWND out=GetDlgItem(h,C_OUT); wchar_t *text=(wchar_t*)l;
        int end=GetWindowTextLengthW(out);
        SendMessageW(out,EM_SETSEL,end,end); SendMessageW(out,EM_REPLACESEL,FALSE,(LPARAM)text);
        free(text);
        return 1;
    }
    if(msg==M_DONE){
        wchar_t t[80];
        if(worker){ WaitForSingleObject(worker,5000); CloseHandle(worker); worker=NULL; }
        if(l)wcscpy(t,L"중지됨"); else swprintf(t,80,L"끝남 (종료 코드 %d)",(int)w);
        SetDlgItemTextW(h,C_STATUS,t);
        enable(h);
        return 1;
    }
    return 0;
}
static void build(HWND h){
    static const wchar_t *const kinds[]={L"Ping (응답 확인)",L"포트 연결 확인 (telnet)",L"이름 조회 (nslookup)",L"경로 추적 (tracert)",L"연결 목록 (netstat)"};
    tl_child(h,L"STATIC",L"종류",SS_CENTERIMAGE,C_LKIND);
    HWND kind=tl_child(h,L"COMBOBOX",L"",WS_TABSTOP|WS_VSCROLL|CBS_DROPDOWNLIST,C_KIND);
    for(int i=0;i<5;i++)SendMessageW(kind,CB_ADDSTRING,0,(LPARAM)kinds[i]);
    SendMessageW(kind,CB_SETCURSEL,0,0);
    tl_child(h,L"STATIC",L"대상",SS_CENTERIMAGE,C_LHOST);
    SendMessageW(tl_child(h,L"EDIT",L"",WS_TABSTOP|WS_BORDER|ES_AUTOHSCROLL,C_HOST),EM_SETLIMITTEXT,253,0);
    tl_child(h,L"STATIC",L"포트",SS_CENTERIMAGE,C_LPORT);
    SendMessageW(tl_child(h,L"EDIT",L"",WS_TABSTOP|WS_BORDER|ES_NUMBER|ES_AUTOHSCROLL,C_PORT),EM_SETLIMITTEXT,5,0);
    tl_child(h,L"BUTTON",L"실행",WS_TABSTOP|BS_DEFPUSHBUTTON,C_RUN);
    tl_child(h,L"BUTTON",L"중지",WS_TABSTOP|BS_PUSHBUTTON,C_STOP);
    HWND out=tl_child(h,L"EDIT",L"",WS_TABSTOP|WS_BORDER|WS_VSCROLL|WS_HSCROLL|ES_MULTILINE|ES_AUTOVSCROLL|ES_AUTOHSCROLL|ES_READONLY|ES_NOHIDESEL,C_OUT);
    SendMessageW(out,EM_SETLIMITTEXT,0,0); tl_mono(out);
    tl_child(h,L"STATIC",L"",SS_CENTERIMAGE|SS_ENDELLIPSIS,C_STATUS);
    tl_child(h,L"BUTTON",L"복사",WS_TABSTOP|BS_PUSHBUTTON,C_COPY);
    tl_child(h,L"BUTTON",L"닫기",WS_TABSTOP|BS_PUSHBUTTON,IDCANCEL);
    enable(h);
}
static void layout(HWND h,int w,int ht){
    int m=tl_sc(14),row=tl_sc(26),bh=tl_sc(30),bw=tl_sc(92),gap=tl_sc(8),by=ht-m-bh,top=m+row+tl_sc(10),x=m;
    int hostw=w-2*m-tl_sc(40+200+16+40+16+76+70+16+72+8+72);
    tl_move(h,C_LKIND,x,m,tl_sc(36),row);       x+=tl_sc(40);
    tl_move(h,C_KIND,x,m,tl_sc(200),tl_sc(240)); x+=tl_sc(216);
    tl_move(h,C_LHOST,x,m,tl_sc(36),row);       x+=tl_sc(40);
    tl_move(h,C_HOST,x,m,hostw,row);            x+=hostw+tl_sc(16);
    tl_move(h,C_LPORT,x,m,tl_sc(72),row);       x+=tl_sc(76);
    tl_move(h,C_PORT,x,m,tl_sc(70),row);        x+=tl_sc(86);
    tl_move(h,C_RUN,x,m,tl_sc(72),row);         x+=tl_sc(80);
    tl_move(h,C_STOP,x,m,tl_sc(72),row);
    tl_move(h,C_OUT,m,top,w-2*m,by-top-tl_sc(12));
    tl_move(h,C_STATUS,m,by,w-2*m-2*(bw+gap),bh);
    tl_move(h,C_COPY,w-m-2*bw-gap,by,bw,bh);
    tl_move(h,IDCANCEL,w-m-bw,by,bw,bh);
}
static void command(HWND h,int id,int code){
    if(id==C_KIND&&code==CBN_SELCHANGE)enable(h);
    else if(id==C_RUN&&code==BN_CLICKED)start(h);
    else if(id==C_STOP&&code==BN_CLICKED)stop();
    else if(id==C_COPY&&code==BN_CLICKED){
        wchar_t *t=tl_text(GetDlgItem(h,C_OUT));
        if(t&&*t&&!tl_copy(h,t))msgbox(h,L"클립보드에 복사하지 못했습니다.",MB_OK|MB_ICONWARNING);
        free(t);
    }
}
/* closing: what runs is ended first, and what the thread posted but nobody will read is let go */
static int closing(HWND h){
    MSG m;
    if(worker){ stop(); WaitForSingleObject(worker,8000); CloseHandle(worker); worker=NULL; }
    while(PeekMessageW(&m,h,M_TEXT,M_DONE,PM_REMOVE))if(m.message==M_TEXT)free((void*)m.lParam);
    return 1;
}
/* tool_netcheck_show(frame): Tools > network check */
void tool_netcheck_show(HWND frame){
    static const ToolDlg d={L"BCToolNetCheck",L"네트워크 확인",900,560,760,300,build,layout,command,closing,message};
    tl_modal(frame,&d);
}
