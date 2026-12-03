/* Tools > hosts file: the names that this computer resolves by itself (System32\drivers\etc\hosts), as a
   list: an address and its names on each row, a check box that switches the row on and off (off: the line
   is kept, commented out with #), rows added for several names at once, rows removed.

   Nothing is written until Save. Every other line of the file - comments, blank lines - stays where it
   is, and a line that was not changed is written back exactly as it was read. The file as it was is
   kept next to it as hosts.bak. Writing it needs administrator rights: without them, Save offers to do
   that one copy with raised rights (the consent prompt of Windows).

   BC_HOSTS_FILE names another file to work on (the UI test: the real one is never touched there). */
#define UNICODE
#define _UNICODE
#define _WIN32_WINNT 0x0600
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <shellapi.h>
#include <commctrl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include "tools.h"

typedef struct {
    char *raw;                                       /* the line as it was read (NULL: added here) */
    int entry;                                       /* an address and names, in use or commented out */
    int enabled,was;                                 /* in use now / when it was read */
    char ip[64],*names,*note;                        /* names: separated by one space; note: the comment after them, or NULL */
} Line;
static Line *lines;
static int line_count,line_cap,utf8_bom;
static char *base;                                   /* the file as these lines would write it, when they were read */
static wchar_t path[600];

enum {H_ADD=1,H_PATH=100,H_LIST,H_LIP,H_IP,H_LNAMES,H_NAMES,H_LNOTE,H_NOTE,H_DELETE,H_SAVE,H_STATUS,H_RELOAD};

static char *dup_n(const char *s,size_t n){ char *d=malloc(n+1); if(d){ memcpy(d,s,n); d[n]=0; } return d; }
static void free_lines(void){
    for(int i=0;i<line_count;i++){ free(lines[i].raw); free(lines[i].names); free(lines[i].note); }
    free(lines); lines=NULL; line_count=line_cap=0;
    free(base); base=NULL;
}
static Line *new_line(void){
    if(line_count==line_cap){
        int cap=line_cap?line_cap*2:64; Line *p=realloc(lines,cap*sizeof *p);
        if(!p)return NULL;
        lines=p; line_cap=cap;
    }
    Line *l=&lines[line_count++]; memset(l,0,sizeof *l);
    return l;
}
static int is_space(char c){ return c==' '||c=='\t'; }
static int valid_ip(const char *s){ unsigned char b[16]; return inet_pton(AF_INET,s,b)==1||inet_pton(AF_INET6,s,b)==1; }
/* a host name as the hosts file takes it: letters, digits, '-', '_' and '.', at most 253 characters */
static int valid_name(const char *s,size_t n){
    if(!n||n>253||s[0]=='.'||s[0]=='-'||s[n-1]=='.')return 0;
    for(size_t i=0;i<n;i++){
        char c=s[i];
        if(!((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='-'||c=='_'||c=='.'))return 0;
        if(c=='.'&&i&&s[i-1]=='.')return 0;
    }
    return 1;
}
/* "address name [name ...] [# note]", or the same behind '#': then it is an entry that is switched off */
static void parse(Line *l){
    const char *p=l->raw; char names[1024]; size_t at=0; int count=0;
    while(is_space(*p))p++;
    int off=*p=='#';
    while(*p=='#')p++;
    while(is_space(*p))p++;
    const char *e=p; while(*e&&!is_space(*e)&&*e!='#')e++;
    if(e==p||(size_t)(e-p)>=sizeof l->ip)return;
    memcpy(l->ip,p,e-p); l->ip[e-p]=0;
    if(!valid_ip(l->ip))return;
    for(p=e;;){
        while(is_space(*p))p++;
        if(!*p||*p=='#')break;
        e=p; while(*e&&!is_space(*e)&&*e!='#')e++;
        if(!valid_name(p,e-p)||at+(e-p)+2>sizeof names)return;
        if(count++)names[at++]=' ';
        memcpy(names+at,p,e-p); at+=e-p; p=e;
    }
    if(!count)return;
    names[at]=0;
    if(*p=='#'){
        p++; while(is_space(*p))p++;
        size_t n=strlen(p); while(n&&is_space(p[n-1]))n--;
        if(n)l->note=dup_n(p,n);
    }
    l->names=dup_n(names,at);
    if(!l->names)return;
    l->entry=1; l->enabled=l->was=!off;
}
/* the file these lines make: a line that was not changed is the line that was read */
static char *serialize(void){
    size_t cap=64,n=0; char *out,one[1400];
    for(int i=0;i<line_count;i++)cap+=(lines[i].raw?strlen(lines[i].raw):0)+1400;
    if(!(out=malloc(cap)))return NULL;
    if(utf8_bom){ memcpy(out,"\xEF\xBB\xBF",3); n=3; }
    for(int i=0;i<line_count;i++){
        Line *l=&lines[i]; const char *text=l->raw;
        if(!text||(l->entry&&l->enabled!=l->was)){
            snprintf(one,sizeof one,"%s%s\t%s%s%s",l->enabled?"":"# ",l->ip,l->names,l->note?"\t# ":"",l->note?l->note:"");
            text=one;
        }
        size_t len=strlen(text); memcpy(out+n,text,len); n+=len; out[n++]='\r'; out[n++]='\n';
    }
    out[n]=0;
    return out;
}
static void find_path(void){
    if(GetEnvironmentVariableW(L"BC_HOSTS_FILE",path,600)-1<599)return;
    UINT n=GetSystemDirectoryW(path,400);
    if(!n||n>=400)wcscpy(path,L"C:\\Windows\\System32");
    wcscat(path,L"\\drivers\\etc\\hosts");
}
/* the bytes of the file; free() them. NULL with *missing set when there is no such file. */
static char *read_file(const wchar_t *file,size_t *size,int *missing){
    HANDLE f=CreateFileW(file,GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,NULL,OPEN_EXISTING,0,NULL); LARGE_INTEGER len; DWORD got=0;
    *size=0; *missing=0;
    if(f==INVALID_HANDLE_VALUE){ DWORD e=GetLastError(); *missing=e==ERROR_FILE_NOT_FOUND||e==ERROR_PATH_NOT_FOUND; return NULL; }
    char *data=NULL;
    if(GetFileSizeEx(f,&len)&&len.QuadPart<=(8<<20)&&(data=malloc((size_t)len.QuadPart+1))){
        if(!ReadFile(f,data,(DWORD)len.QuadPart,&got,NULL)||got!=(DWORD)len.QuadPart){ free(data); data=NULL; }
        else{ data[got]=0; *size=got; }
    }
    CloseHandle(f);
    return data;
}
/* load() -> 1: the lines of the file are in memory (a file that is not there has none) */
static int load(void){
    size_t size; int missing; char *data=read_file(path,&size,&missing);
    if(!data&&!missing)return 0;
    free_lines(); utf8_bom=0;
    const char *p=data?data:"";
    if(size>=3&&!memcmp(p,"\xEF\xBB\xBF",3)){ utf8_bom=1; p+=3; }
    while(*p){
        const char *e=strchr(p,'\n'); size_t n=e?(size_t)(e-p):strlen(p);
        Line *l=new_line();
        if(!l||!(l->raw=dup_n(p,n&&p[n-1]=='\r'?n-1:n))){ free(data); return 0; }
        parse(l);
        p=e?e+1:p+n;
    }
    free(data);
    base=serialize();
    return base!=NULL;
}
static int changed(void){ char *now=serialize(); int differs=!now||!base||strcmp(now,base); free(now); return differs; }

static void wide(const char *s,wchar_t *out,int cap){
    if(!MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s,-1,out,cap)&&!MultiByteToWideChar(CP_ACP,0,s,-1,out,cap))out[0]=0;
    out[cap-1]=0;
}
static void status(HWND h,const wchar_t *text){ SetDlgItemTextW(h,H_STATUS,text); }
/* the check boxes of the list -> the lines */
static void read_checks(HWND h){
    HWND list=GetDlgItem(h,H_LIST); int rows=(int)SendMessageW(list,LVM_GETITEMCOUNT,0,0);
    for(int i=0;i<rows;i++){
        LVITEMW it; memset(&it,0,sizeof it); it.mask=LVIF_PARAM; it.iItem=i;
        if(!SendMessageW(list,LVM_GETITEMW,0,(LPARAM)&it)||it.lParam<0||it.lParam>=line_count)continue;
        lines[it.lParam].enabled=(SendMessageW(list,LVM_GETITEMSTATE,i,LVIS_STATEIMAGEMASK)>>12)==2;
    }
}
static void fill(HWND h){
    HWND list=GetDlgItem(h,H_LIST); int row=0; wchar_t t[1100];
    SendMessageW(list,WM_SETREDRAW,0,0);
    SendMessageW(list,LVM_DELETEALLITEMS,0,0);
    for(int i=0;i<line_count;i++){
        Line *l=&lines[i];
        if(!l->entry)continue;
        LVITEMW it; memset(&it,0,sizeof it); it.mask=LVIF_TEXT|LVIF_PARAM; it.iItem=row; it.lParam=i;
        wide(l->ip,t,1100); it.pszText=t;
        SendMessageW(list,LVM_INSERTITEMW,0,(LPARAM)&it);
        wide(l->names,t,1100); tl_cell(list,row,1,t);
        wide(l->note?l->note:"",t,1100); tl_cell(list,row,2,t);
        memset(&it,0,sizeof it); it.stateMask=LVIS_STATEIMAGEMASK; it.state=INDEXTOSTATEIMAGEMASK(l->enabled?2:1);
        SendMessageW(list,LVM_SETITEMSTATE,row,(LPARAM)&it);
        row++;
    }
    SendMessageW(list,WM_SETREDRAW,1,0); InvalidateRect(list,NULL,TRUE);
}
static void reload(HWND h){
    if(!load()){ status(h,L"hosts 파일을 읽지 못했습니다."); fill(h); return; }
    fill(h);
    wchar_t t[80]; int n=0; for(int i=0;i<line_count;i++)n+=lines[i].entry;
    swprintf(t,80,L"항목 %d개",n); status(h,t);
}
/* the names of the field, separated by blanks, commas, semicolons or line ends -> lines for that address */
static void add(HWND h){
    wchar_t wip[80],wnote[300],*wnames=tl_text(GetDlgItem(h,H_NAMES)); char ip[80],note[900]; int added=0,skipped=0;
    GetDlgItemTextW(h,H_IP,wip,80); GetDlgItemTextW(h,H_NOTE,wnote,300);
    if(!wnames)return;
    { wchar_t *s=wip,*e; while(*s==L' ')s++; e=s+wcslen(s); while(e>s&&e[-1]==L' ')*--e=0;
      if(!WideCharToMultiByte(CP_ACP,0,s,-1,ip,80,NULL,NULL)||!valid_ip(ip)){
          msgbox(h,L"IP 주소가 올바르지 않습니다. 예: 127.0.0.1, 192.168.0.10, ::1",MB_OK|MB_ICONWARNING); free(wnames); return; } }
    { wchar_t *s=wnote,*e; while(*s==L' ')s++; e=s+wcslen(s); while(e>s&&e[-1]==L' ')*--e=0;
      note[0]=0; WideCharToMultiByte(utf8_bom?CP_UTF8:CP_ACP,0,s,-1,note,900,NULL,NULL); }
    /* every name is checked before any line is added: a list with a mistake adds nothing */
    static const wchar_t seps[]=L" \t\r\n,;";
    int count=0;
    for(wchar_t *p=wnames;*p;){
        p+=wcsspn(p,seps); size_t n=wcscspn(p,seps); char a[300]; int ok=n&&n<254;
        if(!n)break;
        for(size_t i=0;ok&&i<n;i++){ if(p[i]>127)ok=0; a[i]=(char)p[i]; }
        if(!ok||!valid_name(a,n)){
            wchar_t m[500],bad[80]; wcsncpy(bad,p,n<79?n:79); bad[n<79?n:79]=0;
            swprintf(m,500,L"도메인 이름이 올바르지 않습니다: %ls\n\n영문자, 숫자, '-', '_', '.'만 쓸 수 있습니다. 한글 도메인은 퓨니코드(xn--...)로 넣으세요.",bad);
            msgbox(h,m,MB_OK|MB_ICONWARNING); free(wnames); return;
        }
        count++; p+=n;
    }
    if(!count){ msgbox(h,L"도메인 이름을 넣으세요. 여러 개는 줄바꿈, 공백 또는 쉼표로 나눕니다.",MB_OK|MB_ICONWARNING); free(wnames); return; }
    read_checks(h);
    for(wchar_t *p=wnames;*p;){
        p+=wcsspn(p,seps); size_t n=wcscspn(p,seps); char a[300]; int have=0;
        if(!n)break;
        for(size_t i=0;i<n;i++)a[i]=(char)p[i];
        a[n]=0; p+=n;
        for(int i=0;i<line_count;i++)if(lines[i].entry&&!_stricmp(lines[i].ip,ip)&&!_stricmp(lines[i].names,a))have=1;
        if(have){ skipped++; continue; }                  /* the same address for the same name is there already */
        Line *l=new_line(); if(!l)break;
        strcpy(l->ip,ip); l->names=dup_n(a,n); l->note=note[0]?dup_n(note,strlen(note)):NULL;
        if(!l->names){ line_count--; break; }
        l->entry=l->enabled=1; added++;
    }
    free(wnames);
    fill(h);
    SetDlgItemTextW(h,H_NAMES,L"");
    wchar_t t[160];
    if(skipped)swprintf(t,160,L"%d개 추가, 이미 있는 %d개는 건너뜀. 저장을 눌러야 적용됩니다.",added,skipped);
    else swprintf(t,160,L"%d개 추가. 저장을 눌러야 적용됩니다.",added);
    status(h,t);
    SendDlgItemMessageW(h,H_LIST,LVM_ENSUREVISIBLE,SendDlgItemMessageW(h,H_LIST,LVM_GETITEMCOUNT,0,0)-1,0);
}
static void remove_selected(HWND h){
    HWND list=GetDlgItem(h,H_LIST); int i=-1,removed=0;
    read_checks(h);
    while((i=(int)SendMessageW(list,LVM_GETNEXTITEM,i,LVNI_SELECTED))>=0){
        LVITEMW it; memset(&it,0,sizeof it); it.mask=LVIF_PARAM; it.iItem=i;
        if(SendMessageW(list,LVM_GETITEMW,0,(LPARAM)&it)&&it.lParam>=0&&it.lParam<line_count){ lines[it.lParam].entry=-1; removed++; }
    }
    if(!removed){ msgbox(h,L"삭제할 줄을 목록에서 고르세요.",MB_OK|MB_ICONINFORMATION); return; }
    int to=0;
    for(int k=0;k<line_count;k++){
        if(lines[k].entry<0){ free(lines[k].raw); free(lines[k].names); free(lines[k].note); continue; }
        lines[to++]=lines[k];
    }
    line_count=to;
    fill(h);
    wchar_t t[120]; swprintf(t,120,L"%d개 삭제. 저장을 눌러야 적용됩니다.",removed); status(h,t);
}
static int write_file(const wchar_t *file,const char *data,size_t n){
    HANDLE f=CreateFileW(file,GENERIC_WRITE,0,NULL,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,NULL); DWORD put=0;
    if(f==INVALID_HANDLE_VALUE)return 0;
    int ok=WriteFile(f,data,(DWORD)n,&put,NULL)&&put==n&&FlushFileBuffers(f);
    CloseHandle(f);
    return ok;
}
static int same_on_disk(const char *data,size_t n){
    size_t size; int missing; char *now=read_file(path,&size,&missing);
    int same=now&&size==n&&!memcmp(now,data,n);
    free(now); return same;
}
/* the copy that needs administrator rights, done by the command processor with raised rights */
static int write_raised(HWND h,const char *data,size_t n){
    wchar_t tmp[600],args[2000]; SHELLEXECUTEINFOW x;
    if(msgbox(h,L"hosts 파일을 바꾸려면 관리자 권한이 필요합니다.\nWindows의 권한 확인 창을 거쳐 저장할까요?",MB_YESNO|MB_ICONQUESTION)!=IDYES)return 0;
    DWORD len=GetTempPathW(500,tmp); if(!len||len>=500)return 0;
    swprintf(tmp+len,90,L"bc_hosts_%lX.tmp",(unsigned long)GetCurrentProcessId());
    if(wcschr(path,L'"')||wcschr(tmp,L'"')||!write_file(tmp,data,n)){ msgbox(h,L"임시 파일을 만들지 못했습니다.",MB_OK|MB_ICONWARNING); return 0; }
    swprintf(args,2000,L"/c attrib -r \"%ls\" & copy /y \"%ls\" \"%ls.bak\" & copy /y \"%ls\" \"%ls\"",path,path,path,tmp,path);
    memset(&x,0,sizeof x); x.cbSize=sizeof x; x.fMask=SEE_MASK_NOCLOSEPROCESS|SEE_MASK_NOASYNC; x.hwnd=h; x.lpVerb=L"runas"; x.lpFile=L"cmd.exe"; x.lpParameters=args; x.nShow=SW_HIDE;
    int ok=0;
    if(ShellExecuteExW(&x)&&x.hProcess){ WaitForSingleObject(x.hProcess,60000); CloseHandle(x.hProcess); ok=same_on_disk(data,n); }
    DeleteFileW(tmp);
    if(!ok)msgbox(h,L"hosts 파일을 저장하지 못했습니다. (권한 확인을 취소했거나 다른 프로그램이 파일을 막고 있습니다)",MB_OK|MB_ICONWARNING);
    return ok;
}
/* save(h) -> 1: the file holds what the list shows */
static int save(HWND h){
    read_checks(h);
    char *data=serialize(); if(!data)return 0;
    size_t n=strlen(data); int ok;
    if(base&&!strcmp(data,base)&&same_on_disk(data,n)){ free(data); status(h,L"바뀐 것이 없습니다."); return 1; }
    wchar_t bak[620]; swprintf(bak,620,L"%ls.bak",path);
    CopyFileW(path,bak,FALSE);                           /* the file as it was; there is none the first time */
    ok=write_file(path,data,n);
    if(!ok){
        DWORD e=GetLastError();
        if(e==ERROR_ACCESS_DENIED)ok=write_raised(h,data,n);
        else{ wchar_t m[200]; swprintf(m,200,L"hosts 파일을 저장하지 못했습니다. (오류 %lu)",(unsigned long)e); msgbox(h,m,MB_OK|MB_ICONWARNING); }
    }
    free(data);
    if(!ok)return 0;
    reload(h);
    status(h,L"저장했습니다. 이전 내용은 hosts.bak에 있습니다.");
    return 1;
}
static void build(HWND h){
    find_path();
    tl_child(h,L"STATIC",path,SS_CENTERIMAGE|SS_PATHELLIPSIS|SS_NOPREFIX,H_PATH);
    HWND list=tl_child(h,L"SysListView32",L"",WS_TABSTOP|WS_BORDER|LVS_REPORT|LVS_SHOWSELALWAYS|LVS_NOSORTHEADER,H_LIST);
    SendMessageW(list,LVM_SETEXTENDEDLISTVIEWSTYLE,0,LVS_EX_CHECKBOXES|LVS_EX_FULLROWSELECT);
    tl_column(list,0,L"사용 / IP 주소",tl_sc(190)); tl_column(list,1,L"도메인",tl_sc(300)); tl_column(list,2,L"설명",tl_sc(180));
    tl_child(h,L"STATIC",L"IP 주소",SS_CENTERIMAGE,H_LIP);
    SendMessageW(tl_child(h,L"EDIT",L"127.0.0.1",WS_TABSTOP|WS_BORDER|ES_AUTOHSCROLL,H_IP),EM_SETLIMITTEXT,60,0);
    tl_child(h,L"STATIC",L"설명",SS_CENTERIMAGE,H_LNOTE);
    SendMessageW(tl_child(h,L"EDIT",L"",WS_TABSTOP|WS_BORDER|ES_AUTOHSCROLL,H_NOTE),EM_SETLIMITTEXT,200,0);
    tl_child(h,L"STATIC",L"도메인\n(여러 개: 줄바꿈·공백·쉼표)",0,H_LNAMES);
    tl_child(h,L"EDIT",L"",WS_TABSTOP|WS_BORDER|WS_VSCROLL|ES_MULTILINE|ES_AUTOVSCROLL|ES_WANTRETURN,H_NAMES);
    tl_child(h,L"BUTTON",L"추가",WS_TABSTOP|BS_DEFPUSHBUTTON,H_ADD);
    tl_child(h,L"BUTTON",L"선택 삭제",WS_TABSTOP|BS_PUSHBUTTON,H_DELETE);
    tl_child(h,L"BUTTON",L"다시 읽기",WS_TABSTOP|BS_PUSHBUTTON,H_RELOAD);
    tl_child(h,L"STATIC",L"",SS_CENTERIMAGE|SS_ENDELLIPSIS,H_STATUS);
    tl_child(h,L"BUTTON",L"저장",WS_TABSTOP|BS_PUSHBUTTON,H_SAVE);
    tl_child(h,L"BUTTON",L"닫기",WS_TABSTOP|BS_PUSHBUTTON,IDCANCEL);
    reload(h);
}
static void layout(HWND h,int w,int ht){
    int m=tl_sc(14),row=tl_sc(26),bh=tl_sc(30),bw=tl_sc(92),gap=tl_sc(8),by=ht-m-bh,box=tl_sc(76);
    int ny=by-tl_sc(12)-box,iy=ny-tl_sc(8)-row,top=m+row+tl_sc(6),lw=tl_sc(150);
    tl_move(h,H_PATH,m,m,w-2*m,row);
    tl_move(h,H_LIST,m,top,w-2*m,iy-tl_sc(10)-top);
    tl_move(h,H_LIP,m,iy,lw,row);
    tl_move(h,H_IP,m+lw,iy,tl_sc(200),row);
    tl_move(h,H_LNOTE,m+lw+tl_sc(216),iy,tl_sc(36),row);
    tl_move(h,H_NOTE,m+lw+tl_sc(256),iy,w-m-(m+lw+tl_sc(256)),row);
    tl_move(h,H_LNAMES,m,ny,lw,box);
    tl_move(h,H_NAMES,m+lw,ny,w-2*m-lw-bw-gap,box);
    tl_move(h,H_ADD,w-m-bw,ny,bw,bh);
    tl_move(h,H_DELETE,m,by,bw,bh);
    tl_move(h,H_RELOAD,m+bw+gap,by,bw,bh);
    tl_move(h,H_STATUS,m+2*(bw+gap),by,w-2*m-4*(bw+gap),bh);
    tl_move(h,H_SAVE,w-m-2*bw-gap,by,bw,bh);
    tl_move(h,IDCANCEL,w-m-bw,by,bw,bh);
}
static void command(HWND h,int id,int code){
    if(code!=BN_CLICKED)return;
    if(id==H_ADD)add(h);
    else if(id==H_DELETE)remove_selected(h);
    else if(id==H_SAVE)save(h);
    else if(id==H_RELOAD){
        read_checks(h);
        if(changed()&&msgbox(h,L"저장하지 않은 변경을 버리고 파일을 다시 읽을까요?",MB_YESNO|MB_ICONQUESTION)!=IDYES)return;
        reload(h);
    }
}
static int closing(HWND h){
    read_checks(h);
    if(changed()){
        int answer=msgbox(h,L"hosts 파일에 저장하지 않은 변경이 있습니다. 저장할까요?",MB_YESNOCANCEL|MB_ICONQUESTION);
        if(answer==IDCANCEL||(answer==IDYES&&!save(h)))return 0;
    }
    free_lines();
    return 1;
}
/* tool_hosts_show(frame): Tools > hosts file */
void tool_hosts_show(HWND frame){
    static const ToolDlg d={L"BCToolHosts",L"hosts 파일 편집",760,560,620,400,build,layout,command,closing,NULL};
    tl_modal(frame,&d);
}
