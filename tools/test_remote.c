/* Remote sides (gui/remote.c) against servers on this machine, started by tools/test_regressions.py:
   tools/manual/mini_ftpd.py with TLS for FTPS, and an sftp-server on the pipes for SFTP.

   test_remote urls
   test_remote open URL INI batch(0|1) answer(yes|no) expect(ok|fail) prompts
   test_remote walk URL INI LOCALDIR content(0|1)      prints how long listing (and downloading) the whole tree takes
   test_remote time URL INI FILE                    prints how long the download of FILE takes
   test_remote tree URL INI LOCALDIR precise(0|1)     the remote tree must equal LOCALDIR: names, kinds,
                                                       sizes, times, and the bytes of every file */
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

typedef struct { wchar_t *name; uint32_t attr, pad; uint64_t size, mtime; } RmEnt;
extern int rm_is_url(const wchar_t*);
extern void *rm_open(const wchar_t*,wchar_t*);
extern void rm_close(void*);
extern void *rm_list(void*,const wchar_t*,uint64_t*);
extern void rm_list_free(void*,uint64_t);
extern int rm_get(void*,const wchar_t*,const wchar_t*);
extern int rm_precise(void*);
extern void rm_want(void*,const wchar_t*,const RmEnt*,uint64_t,const RmEnt*,uint64_t);
extern const wchar_t *rm_error(void);

wchar_t g_ini[600]; uint64_t g_batch; HWND g_hframe;
static int prompts,answer=IDNO,warned_changed,checks,failed;
int msgbox(HWND h,const wchar_t *text,uint64_t flags){
    (void)h; (void)flags; prompts++;
    if(wcsstr(text,L"다른 인증서"))warned_changed=1;
    return answer;
}
static void check(int ok,const char *name){ checks++; printf("%s %s\n",ok?"PASS":"FAIL",name); if(!ok)failed++; }

static unsigned char *slurp(const wchar_t *path,DWORD *n){
    HANDLE f=CreateFileW(path,GENERIC_READ,7,NULL,OPEN_EXISTING,0,NULL); *n=0;
    if(f==INVALID_HANDLE_VALUE)return 0;
    DWORD size=GetFileSize(f,NULL); unsigned char *p=malloc(size+1);
    if(!ReadFile(f,p,size,n,NULL)||*n!=size){ free(p); p=0; }
    CloseHandle(f); return p;
}
static int trees_ok=1,files_seen,dirs_seen,bytes_ok=1,times_ok=1;
static wchar_t scratch[600];
static int lists_only;
static int by_name(const void *a,const void *b){ return _wcsicmp(((const RmEnt*)a)->name,((const RmEnt*)b)->name); }
/* what the scan of Folder Compare does before it compares the files of a directory by content: both listings
   in name order go to rm_want, which may start fetching ahead */
static void hint(void *h,const wchar_t *remote,const wchar_t *local,RmEnt *e,uint64_t n){
    wchar_t pat[900]; WIN32_FIND_DATAW fd; RmEnt *o=0; uint64_t m=0,cap=0;
    swprintf(pat,900,L"%ls\\*",local);
    HANDLE f=FindFirstFileW(pat,&fd); if(f==INVALID_HANDLE_VALUE)return;
    do {
        if(!wcscmp(fd.cFileName,L".")||!wcscmp(fd.cFileName,L".."))continue;
        if(m==cap){ cap=cap?cap*2:64; o=realloc(o,cap*sizeof *o); }
        o[m].name=_wcsdup(fd.cFileName); o[m].attr=fd.dwFileAttributes; o[m].pad=0;
        o[m].size=(uint64_t)fd.nFileSizeHigh<<32|fd.nFileSizeLow; o[m].mtime=0; m++;
    } while(FindNextFileW(f,&fd));
    FindClose(f);
    if(n)qsort(e,n,sizeof *e,by_name);
    if(m)qsort(o,m,sizeof *o,by_name);
    rm_want(h,remote,e,n,o,m);
    for(uint64_t i=0;i<m;i++)free(o[i].name);
    free(o);
}
static void walk(void *h,const wchar_t *remote,const wchar_t *local,int precise){
    uint64_t n; RmEnt *e=rm_list(h,remote,&n); wchar_t pat[900],lp[900],rp[1200]; WIN32_FIND_DATAW fd; uint64_t found=0;
    if(n==(uint64_t)-1){ trees_ok=0; return; }
    if(!lists_only)hint(h,remote,local,e,n);
    swprintf(pat,900,L"%ls\\*",local);
    HANDLE f=FindFirstFileW(pat,&fd);
    if(f==INVALID_HANDLE_VALUE){ trees_ok=0; rm_list_free(e,n); return; }
    do {
        if(!wcscmp(fd.cFileName,L".")||!wcscmp(fd.cFileName,L".."))continue;
        RmEnt *m=0; for(uint64_t i=0;i<n;i++)if(!wcscmp(e[i].name,fd.cFileName))m=&e[i];
        if(!m){ trees_ok=0; printf("  missing on the server side: %ls\n",fd.cFileName); continue; }
        found++;
        swprintf(lp,900,L"%ls\\%ls",local,fd.cFileName); swprintf(rp,1200,L"%ls/%ls",remote,fd.cFileName);
        int dir=(fd.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)!=0;
        if(dir!=((m->attr&FILE_ATTRIBUTE_DIRECTORY)!=0)){ trees_ok=0; continue; }
        if(dir){ dirs_seen++; walk(h,rp,lp,precise); continue; }
        files_seen++;
        if(lists_only)continue;
        uint64_t size=(uint64_t)fd.nFileSizeHigh<<32|fd.nFileSizeLow, mt=(uint64_t)fd.ftLastWriteTime.dwHighDateTime<<32|fd.ftLastWriteTime.dwLowDateTime;
        if(m->size!=size){ trees_ok=0; printf("  size of %ls: %llu, expected %llu\n",fd.cFileName,(unsigned long long)m->size,(unsigned long long)size); }
        uint64_t apart=m->mtime>mt?m->mtime-mt:mt-m->mtime;
        if(apart>(precise?0ull:600000000ull)){ times_ok=0; printf("  time of %ls is %lld s apart\n",fd.cFileName,(long long)(apart/10000000)); }
        DWORD an,bn; unsigned char *a,*b=slurp(lp,&bn);
        int got=rm_get(h,rp,scratch); a=got?slurp(scratch,&an):0;
        if(!a||!b||an!=bn||memcmp(a,b,an)){ bytes_ok=0; printf("  bytes of %ls differ\n",fd.cFileName); }
        free(a); free(b); DeleteFileW(scratch);
    } while(FindNextFileW(f,&fd));
    FindClose(f);
    if(found!=n){ trees_ok=0; printf("  the server side lists %llu entries, %llu expected\n",(unsigned long long)n,(unsigned long long)found); }
    rm_list_free(e,n);
}

int wmain(int argc,wchar_t **argv){
    wchar_t base[520],path[1200];
    if(argc>1&&!wcscmp(argv[1],L"urls")){
        const wchar_t *good[]={L"ftpes://h/",L"FTPS://u:p@h:990/x",L"sftp://u@h",L"SFTP://h:22/a/b"};
        const wchar_t *other[]={L"ftp://h/",L"C:\\folder",L"http://h/",L"sftp:/h",L"",L"ftpes"};
        int ok=1; for(int i=0;i<4;i++)ok&=rm_is_url(good[i]); check(ok,"ftpes, ftps and sftp addresses belong to the module");
        ok=1; for(int i=0;i<6;i++)ok&=!rm_is_url(other[i]); check(ok,"plain ftp, local paths and other schemes do not");
        /* refused while reading the address: no connection is tried (an sftp one would start a program) */
        const wchar_t *bad[]={L"sftp://-oProxyCommand=calc/x",L"sftp://-u@host/x",L"sftp://u@host:0/x",L"sftp://u@host:65536/x",L"sftp://u@host:/x",
            L"sftp://u@host:22x/x",L"sftp://u@/x",L"sftp:///x",L"sftp://u@ho st/x",L"sftp://u@ho\"st/x",L"sftp://u s@host/x",L"ftpes://host:99999999999/",
            L"ftps://[::1/x",L"sftp://u@host/a\nb"};
        SetEnvironmentVariableW(L"BC_SFTP_SERVER",L"cmd /c echo started> started.txt");
        DeleteFileW(L"started.txt");
        ok=1; for(size_t i=0;i<sizeof bad/sizeof *bad;i++){ void *h=rm_open(bad[i],base); if(h){ ok=0; rm_close(h); printf("  accepted: %ls\n",bad[i]); } if(!rm_error())ok=0; }
        check(ok,"addresses with a bad host, user or port are refused with a reason");
        check(GetFileAttributesW(L"started.txt")==INVALID_FILE_ATTRIBUTES,"a refused address starts no program");
        wchar_t longurl[1300]=L"sftp://u@host/"; for(int i=14;i<1200;i++)longurl[i]=L'a'; longurl[1200]=0;
        check(!rm_open(longurl,base),"an oversized path is refused");
        /* a program that ends without speaking SFTP: a failure with the reason, not a hang */
        void *h=rm_open(L"sftp://u@host/x",base); const wchar_t *why=rm_error();
        check(!h&&why&&wcsstr(why,L"SFTP"),"an ssh that gives up is a failed open with a reason");
        check(GetFileAttributesW(L"started.txt")!=INVALID_FILE_ATTRIBUTES,"a valid sftp address starts the ssh program");
        DeleteFileW(L"started.txt");
        SetEnvironmentVariableW(L"BC_SFTP_SERVER",L"Z:\\no\\such\\program.exe");
        check(!rm_open(L"sftp://u@host/x",base)&&rm_error(),"an ssh that cannot be started is a failed open");
    } else if(argc==8&&!wcscmp(argv[1],L"open")){
        wcscpy(g_ini,argv[3]); g_batch=_wtoi(argv[4])?4:0; answer=!wcscmp(argv[5],L"yes")?IDYES:IDNO;
        int expect=!wcscmp(argv[6],L"ok"),want=_wtoi(argv[7]);
        void *h=rm_open(argv[2],base); const wchar_t *why=rm_error();
        check(!!h==expect,expect?"the connection opens":"the connection is refused");
        check(prompts==want,want?"the user is asked once":"nobody is asked");
        check(h||(why&&*why),"a refusal carries its reason");
        if(wcsstr(argv[2],L"changed"))check(warned_changed,"a certificate other than the accepted one is called out");
        if(h)rm_close(h);
    } else if(argc==6&&!wcscmp(argv[1],L"tree")){
        wcscpy(g_ini,argv[3]); g_batch=4; int precise=_wtoi(argv[5]); uint64_t n;
        GetTempPathW(500,scratch); wcscat(scratch,L"bc_remote_test.bin");
        void *h=rm_open(argv[2],base);
        check(h!=0,"the connection opens");
        if(h){
            check(rm_precise(h)==precise,precise?"the listing carries times to the second":"the listing is known to be coarse");
            walk(h,base,argv[4],precise);
            check(trees_ok&&files_seen>=5&&dirs_seen>=3,"names, kinds and sizes equal the local tree");
            check(times_ok,precise?"modification times are exact":"modification times are within a minute");
            check(bytes_ok,"every file downloads byte for byte");
            swprintf(path,1200,L"%ls/no-such-dir",base);
            check(!rm_list(h,path,&n)&&n==(uint64_t)-1,"a directory that is not there is a failure, not an empty listing");
            swprintf(path,1200,L"%ls/empty",base);
            check(!rm_list(h,path,&n)&&n==0,"an empty directory is an empty listing");
            swprintf(path,1200,L"%ls/no-such-file",base);
            check(!rm_get(h,path,scratch)&&GetFileAttributesW(scratch)==INVALID_FILE_ATTRIBUTES,"a failed download leaves no file");
            swprintf(path,1200,L"%ls/a.txt",base);
            check(rm_get(h,path,scratch),"the connection still works after the failures"); DeleteFileW(scratch);
            rm_close(h);
            swprintf(path,1200,L"%ls/no-such-dir",argv[2]);
            check(!rm_open(path,base)&&rm_error(),"an address whose directory is not there does not open");
        }
    } else if(argc==5&&!wcscmp(argv[1],L"time")){               /* how long one download takes (measurements, no checks) */
        wcscpy(g_ini,argv[3]); g_batch=4;
        GetTempPathW(500,scratch); wcscat(scratch,L"bc_remote_time.bin");
        void *h=rm_open(argv[2],base); if(!h){ printf("open failed\n"); return 1; }
        swprintf(path,1200,L"%ls/%ls",base,argv[4]);
        LARGE_INTEGER f,t0,t1; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&t0);
        int ok=rm_get(h,path,scratch); QueryPerformanceCounter(&t1);
        WIN32_FILE_ATTRIBUTE_DATA d; memset(&d,0,sizeof d); GetFileAttributesExW(scratch,GetFileExInfoStandard,&d);
        printf("ok=%d bytes=%llu ms=%lld\n",ok,(unsigned long long)d.nFileSizeHigh<<32|d.nFileSizeLow,(long long)((t1.QuadPart-t0.QuadPart)*1000/f.QuadPart));
        DeleteFileW(scratch); rm_close(h); return !ok;
    } else if(argc==6&&!wcscmp(argv[1],L"walk")){               /* how long the whole tree takes, the way a scan asks for it */
        wcscpy(g_ini,argv[3]); g_batch=4; lists_only=!_wtoi(argv[5]);
        GetTempPathW(500,scratch); wcscat(scratch,L"bc_remote_walk.bin");
        LARGE_INTEGER f,t0,t1; QueryPerformanceFrequency(&f);
        void *h=rm_open(argv[2],base); if(!h){ printf("open failed\n"); return 1; }
        QueryPerformanceCounter(&t0); walk(h,base,argv[4],1); QueryPerformanceCounter(&t1);
        printf("ok=%d dirs=%d files=%d ms=%lld\n",trees_ok&&bytes_ok,dirs_seen,files_seen,(long long)((t1.QuadPart-t0.QuadPart)*1000/f.QuadPart));
        QueryPerformanceCounter(&t0); rm_close(h); QueryPerformanceCounter(&t1);
        printf("close ms=%lld\n",(long long)((t1.QuadPart-t0.QuadPart)*1000/f.QuadPart));
        return !(trees_ok&&bytes_ok);
    } else { printf("usage\n"); return 2; }
    printf("%d checks, %d failures\n",checks,failed);
    return failed!=0;
}
