/* Remote sides of Folder Compare over an encrypted connection (read only: list and download).

   ftpes://[user[:pass]@]host[:port]/path   FTP over TLS, explicit (AUTH TLS on the FTP port, default 21)
   ftps://[user[:pass]@]host[:port]/path    FTP over TLS, implicit (TLS from the first byte, default 990)
   sftp://[user[:pass]@]host[:port]/path    SFTP (default 22; no path = the home directory)

   FTPS: the TLS records come from Schannel, the FTP dialogue is here. The certificate is checked against
   the Windows trust store and the host name. One that fails the check is refused unless its SHA-256
   fingerprint was accepted before ([RemoteTrust] host:port=fingerprint); an interactive run may ask, an
   unattended run never does. The data connection must present the same certificate.

   SFTP: the SSH connection (key exchange, host keys in known_hosts, keys, agent, ssh_config) belongs to
   the OpenSSH client of Windows, started as "ssh -s host sftp"; the SFTP packets (version 3) on its pipes
   are spoken here. Questions of ssh (password, passphrase, unknown host key) arrive through SSH_ASKPASS,
   which points back at this program (rm_askpass). An unattended run answers none of them.

   Plain ftp:// stays with WinInet (ftp.inc). */
#define UNICODE
#define _UNICODE
#define _WIN32_WINNT 0x0600
#define SECURITY_WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <security.h>
#include <schannel.h>
#include <wincrypt.h>
#include <shellapi.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

extern wchar_t g_ini[];
extern uint64_t g_batch;
extern HWND g_hframe;
extern int msgbox(HWND,const wchar_t*,uint64_t);

enum { K_FTPS=1, K_SFTP=2 };
enum { OK=1, NO=0, LOST=-1 };                    /* LOST: the connection is gone, a reconnect may help */
typedef struct { wchar_t *name; uint32_t attr, pad; uint64_t size, mtime; } RmEnt;   /* = TE of folder.asm */
typedef struct { unsigned char *p; size_t n, cap; int bad; } Buf;
typedef struct {
    SOCKET s; int tls, eof; CtxtHandle ctx; SecPkgContext_StreamSizes sz;
    unsigned char *in; size_t inlen, incap;       /* received, not yet decrypted */
    unsigned char *pl; size_t plen, ppos, plcap;  /* decrypted, not yet handed out */
} Conn;
typedef struct Rm {
    int kind, implicit, port, precise, haspass, batch;
    wchar_t host[260], user[260], pass[260];
    CRITICAL_SECTION cs;
    /* FTPS */
    CredHandle cred; int hascred, mlsd, noepsv; Conn ctl; unsigned char certhash[32];
    char rb[4096]; int rlen, rpos;
    /* SFTP */
    HANDLE proc, hin, hout, herr, pwonce; uint32_t id;
} Rm;

static wchar_t rm_err[900];
static int rm_err_set;
static void err(const wchar_t *fmt,...){
    va_list a; va_start(a,fmt); _vsnwprintf(rm_err,899,fmt,a); va_end(a); rm_err[899]=0; rm_err_set=1;
}
/* rm_error() -> why the last rm_open failed (once), or 0 */
const wchar_t *rm_error(void){ if(!rm_err_set)return 0; rm_err_set=0; return rm_err; }

/* ------------------------------------------------------------------------------------------ small things */
static void b_need(Buf *b,size_t k){
    if(b->bad||b->n+k<=b->cap)return;
    size_t c=b->cap?b->cap*2:256; while(c<b->n+k)c*=2;
    unsigned char *p=realloc(b->p,c); if(!p){b->bad=1;return;} b->p=p; b->cap=c;
}
static void b_put(Buf *b,const void *p,size_t k){ b_need(b,k); if(!b->bad){memcpy(b->p+b->n,p,k);b->n+=k;} }
static void b_u8(Buf *b,unsigned v){ unsigned char c=(unsigned char)v; b_put(b,&c,1); }
static void b_u32(Buf *b,uint32_t v){ unsigned char c[4]={v>>24,v>>16,v>>8,v}; b_put(b,c,4); }
static void b_u64(Buf *b,uint64_t v){ b_u32(b,(uint32_t)(v>>32)); b_u32(b,(uint32_t)v); }
static void b_str(Buf *b,const void *p,size_t k){ b_u32(b,(uint32_t)k); b_put(b,p,k); }
typedef struct { const unsigned char *p; size_t n, pos; int bad; } Rd;
static uint32_t r_u32(Rd *r){
    if(r->bad||r->n-r->pos<4){r->bad=1;return 0;}
    const unsigned char *c=r->p+r->pos; r->pos+=4; return (uint32_t)c[0]<<24|(uint32_t)c[1]<<16|(uint32_t)c[2]<<8|c[3];
}
static uint64_t r_u64(Rd *r){ uint64_t h=r_u32(r); return h<<32|r_u32(r); }
static const unsigned char *r_str(Rd *r,uint32_t *len){
    uint32_t k=r_u32(r); if(r->bad||r->n-r->pos<k){r->bad=1;*len=0;return (const unsigned char*)"";}
    const unsigned char *p=r->p+r->pos; r->pos+=k; *len=k; return p;
}
static char *to_utf8(const wchar_t *w){
    int k=WideCharToMultiByte(CP_UTF8,0,w,-1,NULL,0,NULL,NULL); char *s=malloc(k>0?k:1);
    if(s){ if(k>0)WideCharToMultiByte(CP_UTF8,0,w,-1,s,k,NULL,NULL); else *s=0; }
    return s;
}
static wchar_t *from_utf8(const char *s,int n){
    int k=n?MultiByteToWideChar(CP_UTF8,0,s,n,NULL,0):0; wchar_t *w=malloc(((size_t)k+1)*sizeof *w);
    if(w){ if(k)MultiByteToWideChar(CP_UTF8,0,s,n,w,k); w[k]=0; }
    return w;
}
static uint64_t unix_ft(uint64_t t){ return (t+11644473600ull)*10000000ull; }
static uint64_t ymd_ft(int y,int mo,int d,int h,int mi,int s){
    SYSTEMTIME st={(WORD)y,(WORD)mo,0,(WORD)d,(WORD)h,(WORD)mi,(WORD)s,0}; FILETIME ft;
    if(!SystemTimeToFileTime(&st,&ft))return 0;
    return (uint64_t)ft.dwHighDateTime<<32|ft.dwLowDateTime;
}
/* a name that can be one path component on this machine's side of the comparison */
static int name_ok(const char *s,int n){
    if(n<=0||n>255||(n==1&&s[0]=='.')||(n==2&&s[0]=='.'&&s[1]=='.'))return 0;
    for(int i=0;i<n;i++)if(s[i]=='/'||s[i]=='\\'||(unsigned char)s[i]<32)return 0;
    return 1;
}
typedef struct { RmEnt *e; size_t n, cap; } List;
static void l_add(List *l,const char *name,int n,int dir,uint64_t size,uint64_t mtime){
    if(!name_ok(name,n))return;
    if(l->n==l->cap){ size_t c=l->cap?l->cap*2:64; RmEnt *p=realloc(l->e,c*sizeof *p); if(!p)return; l->e=p; l->cap=c; }
    wchar_t *w=from_utf8(name,n); if(!w)return;
    RmEnt *e=&l->e[l->n++]; e->name=w; e->attr=dir?FILE_ATTRIBUTE_DIRECTORY:FILE_ATTRIBUTE_NORMAL; e->pad=0;
    e->size=dir?0:size; e->mtime=mtime;
}

/* ------------------------------------------------------------------------------------------ TLS (Schannel) */
static void conn_init(Conn *c){ memset(c,0,sizeof *c); c->s=INVALID_SOCKET; }
static int sock_send(SOCKET s,const void *p,size_t n){
    const char *b=p;
    while(n){ int k=send(s,b,(int)(n>65536?65536:n),0); if(k<=0)return 0; b+=k; n-=(size_t)k; }
    return 1;
}
static int conn_fill(Conn *c){
    if(c->incap-c->inlen<8192){
        size_t cap=c->incap?c->incap*2:32768; unsigned char *p=realloc(c->in,cap); if(!p)return 0; c->in=p; c->incap=cap;
    }
    int k=recv(c->s,(char*)c->in+c->inlen,(int)(c->incap-c->inlen),0);
    if(k<=0)return 0;
    c->inlen+=(size_t)k; return 1;
}
/* conn_read -> bytes, 0 at the end of the stream, -1 on an error */
static int conn_read(Conn *c,void *out,int cap){
    if(!c->tls){ int k=recv(c->s,out,cap,0); return k<0?-1:k; }
    for(;;){
        if(c->ppos<c->plen){
            size_t k=c->plen-c->ppos; if(k>(size_t)cap)k=(size_t)cap;
            memcpy(out,c->pl+c->ppos,k); c->ppos+=k; return (int)k;
        }
        if(c->eof)return 0;
        if(c->inlen){
            SecBuffer b[4]={{(ULONG)c->inlen,SECBUFFER_DATA,c->in},{0,SECBUFFER_EMPTY,0},{0,SECBUFFER_EMPTY,0},{0,SECBUFFER_EMPTY,0}};
            SecBufferDesc d={SECBUFFER_VERSION,4,b};
            SECURITY_STATUS st=DecryptMessage(&c->ctx,&d,0,NULL);
            if(st==SEC_E_OK){
                SecBuffer *data=0,*extra=0;
                for(int i=0;i<4;i++){ if(b[i].BufferType==SECBUFFER_DATA)data=&b[i]; else if(b[i].BufferType==SECBUFFER_EXTRA)extra=&b[i]; }
                c->plen=c->ppos=0;
                if(data&&data->cbBuffer){
                    if(data->cbBuffer>c->plcap){ unsigned char *p=realloc(c->pl,data->cbBuffer); if(!p)return -1; c->pl=p; c->plcap=data->cbBuffer; }
                    memcpy(c->pl,data->pvBuffer,data->cbBuffer); c->plen=data->cbBuffer;
                }
                if(extra&&extra->cbBuffer){ memmove(c->in,extra->pvBuffer,extra->cbBuffer); c->inlen=extra->cbBuffer; }
                else c->inlen=0;
                continue;
            }
            if(st==SEC_I_CONTEXT_EXPIRED){ c->eof=1; return 0; }
            if(st!=SEC_E_INCOMPLETE_MESSAGE)return -1;   /* a renegotiation included: not supported */
        }
        if(!conn_fill(c)){ c->eof=1; return c->inlen?-1:0; }   /* half a record = a cut stream */
    }
}
static int conn_write(Conn *c,const void *p,size_t n){
    if(!c->tls)return sock_send(c->s,p,n);
    const unsigned char *b=p; int ok=1;
    unsigned char *buf=malloc((size_t)c->sz.cbHeader+c->sz.cbMaximumMessage+c->sz.cbTrailer);
    if(!buf)return 0;
    while(n&&ok){
        size_t k=n>c->sz.cbMaximumMessage?c->sz.cbMaximumMessage:n;
        memcpy(buf+c->sz.cbHeader,b,k);
        SecBuffer sb[4]={{c->sz.cbHeader,SECBUFFER_STREAM_HEADER,buf},{(ULONG)k,SECBUFFER_DATA,buf+c->sz.cbHeader},
                         {c->sz.cbTrailer,SECBUFFER_STREAM_TRAILER,buf+c->sz.cbHeader+k},{0,SECBUFFER_EMPTY,0}};
        SecBufferDesc d={SECBUFFER_VERSION,4,sb};
        ok=EncryptMessage(&c->ctx,0,&d,0)==SEC_E_OK&&sock_send(c->s,buf,(size_t)sb[0].cbBuffer+sb[1].cbBuffer+sb[2].cbBuffer);
        b+=k; n-=k;
    }
    free(buf); return ok;
}
static void conn_close(Rm *r,Conn *c){
    if(c->tls){
        DWORD t=SCHANNEL_SHUTDOWN; SecBuffer tb={sizeof t,SECBUFFER_TOKEN,&t}; SecBufferDesc td={SECBUFFER_VERSION,1,&tb};
        if(c->s!=INVALID_SOCKET&&ApplyControlToken(&c->ctx,&td)==SEC_E_OK){       /* close_notify */
            SecBuffer ob={0,SECBUFFER_TOKEN,0}; SecBufferDesc od={SECBUFFER_VERSION,1,&ob}; DWORD out;
            DWORD fl=ISC_REQ_SEQUENCE_DETECT|ISC_REQ_REPLAY_DETECT|ISC_REQ_CONFIDENTIALITY|ISC_REQ_ALLOCATE_MEMORY|ISC_REQ_STREAM;
            InitializeSecurityContextW(&r->cred,&c->ctx,NULL,fl,0,0,NULL,0,&c->ctx,&od,&out,NULL);
            if(ob.pvBuffer){ sock_send(c->s,ob.pvBuffer,ob.cbBuffer); FreeContextBuffer(ob.pvBuffer); }
        }
        DeleteSecurityContext(&c->ctx);
    }
    if(c->s!=INVALID_SOCKET)closesocket(c->s);
    free(c->in); free(c->pl); conn_init(c);
}
static void hex_print(const unsigned char *h,wchar_t *out){          /* 32 bytes -> "AB:CD:..." (96 wchar) */
    for(int i=0;i<32;i++)swprintf(out+i*3,4,L"%02X%ls",h[i],i<31?L":":L"");
}
static const wchar_t *cert_reason(DWORD e){
    switch(e){
    case CERT_E_UNTRUSTEDROOT: case CERT_E_CHAINING: case CERT_E_UNTRUSTEDTESTROOT: return L"신뢰할 수 있는 기관이 발급한 인증서가 아닙니다(자체 서명 포함).";
    case CERT_E_CN_NO_MATCH: return L"인증서의 이름이 서버 주소와 다릅니다.";
    case CERT_E_EXPIRED: case CERT_E_VALIDITYPERIODNESTING: return L"인증서의 유효 기간이 지났거나 아직 시작되지 않았습니다.";
    case CERT_E_WRONG_USAGE: return L"서버 인증용 인증서가 아닙니다.";
    case CERT_E_REVOKED: return L"폐기된 인증서입니다.";
    }
    return L"인증서를 검증하지 못했습니다.";
}
/* the certificate of the control connection: the Windows trust store first, then what was accepted before */
static int cert_check(Rm *r,PCCERT_CONTEXT cert){
    DWORD error=(DWORD)CERT_E_CHAINING;
    LPSTR usage[]={(LPSTR)szOID_PKIX_KP_SERVER_AUTH};
    CERT_CHAIN_PARA cp; memset(&cp,0,sizeof cp); cp.cbSize=sizeof cp;
    cp.RequestedUsage.dwType=USAGE_MATCH_TYPE_OR; cp.RequestedUsage.Usage.cUsageIdentifier=1; cp.RequestedUsage.Usage.rgpszUsageIdentifier=usage;
    PCCERT_CHAIN_CONTEXT chain=0;
    if(CertGetCertificateChain(NULL,cert,NULL,cert->hCertStore,&cp,0,NULL,&chain)){
        SSL_EXTRA_CERT_CHAIN_POLICY_PARA ssl; memset(&ssl,0,sizeof ssl); ssl.cbSize=sizeof ssl; ssl.dwAuthType=AUTHTYPE_SERVER; ssl.pwszServerName=r->host;
        CERT_CHAIN_POLICY_PARA pp; memset(&pp,0,sizeof pp); pp.cbSize=sizeof pp; pp.pvExtraPolicyPara=&ssl;
        CERT_CHAIN_POLICY_STATUS ps; memset(&ps,0,sizeof ps); ps.cbSize=sizeof ps;
        if(CertVerifyCertificateChainPolicy(CERT_CHAIN_POLICY_SSL,chain,&pp,&ps))error=ps.dwError;
        CertFreeCertificateChain(chain);
    }
    if(!error)return 1;
    wchar_t key[300],now[100],kept[100],text[900];
    swprintf(key,300,L"%ls:%d",r->host,r->port);
    hex_print(r->certhash,now);
    GetPrivateProfileStringW(L"RemoteTrust",key,L"",kept,100,g_ini);
    if(!_wcsicmp(kept,now))return 1;
    if(r->batch){ err(L"%ls 서버의 인증서를 확인할 수 없어 연결하지 않았습니다. %ls",key,cert_reason(error)); return 0; }
    swprintf(text,900,L"%ls 서버의 인증서를 확인할 수 없습니다.\n%ls%ls\n\nSHA-256 지문:\n%ls\n\n이 인증서를 믿고 연결할까요? [예]를 누르면 이 지문을 기억해 다음부터 묻지 않습니다.",
             key,*kept?L"전에 받아들인 인증서와 다른 인증서입니다. 서버가 인증서를 바꾼 것이 아니라면 연결을 가로챈 것일 수 있습니다.\n":L"",cert_reason(error),now);
    if(msgbox(g_hframe,text,MB_YESNO|MB_ICONWARNING|MB_DEFBUTTON2)!=IDYES){ err(L"%ls 서버의 인증서를 받아들이지 않아 연결하지 않았습니다.",key); return 0; }
    WritePrivateProfileStringW(L"RemoteTrust",key,now,g_ini);
    return 1;
}
/* tls_start(r, c, data): the client handshake on a connected socket; data = a data connection */
static int tls_start(Rm *r,Conn *c,int data){
    DWORD fl=ISC_REQ_SEQUENCE_DETECT|ISC_REQ_REPLAY_DETECT|ISC_REQ_CONFIDENTIALITY|ISC_REQ_ALLOCATE_MEMORY|ISC_REQ_STREAM|ISC_REQ_MANUAL_CRED_VALIDATION, out;
    SecBuffer ob={0,SECBUFFER_TOKEN,0}; SecBufferDesc od={SECBUFFER_VERSION,1,&ob};
    SECURITY_STATUS st=InitializeSecurityContextW(&r->cred,NULL,r->host,fl,0,0,NULL,0,&c->ctx,&od,&out,NULL);
    if(st!=SEC_I_CONTINUE_NEEDED){ err(L"TLS 연결을 시작하지 못했습니다(0x%08X).",(unsigned)st); return 0; }
    c->tls=1;                                                 /* the context exists from here on */
    int sent=sock_send(c->s,ob.pvBuffer,ob.cbBuffer); FreeContextBuffer(ob.pvBuffer);
    if(!sent)goto cut;
    int more=1;
    for(;;){
        if(more&&!conn_fill(c))goto cut;
        SecBuffer ib[2]={{(ULONG)c->inlen,SECBUFFER_TOKEN,c->in},{0,SECBUFFER_EMPTY,0}}; SecBufferDesc id={SECBUFFER_VERSION,2,ib};
        ob.cbBuffer=0; ob.pvBuffer=0; ob.BufferType=SECBUFFER_TOKEN;
        st=InitializeSecurityContextW(&r->cred,&c->ctx,r->host,fl,0,0,&id,0,NULL,&od,&out,NULL);
        if(st==SEC_E_INCOMPLETE_MESSAGE){ more=1; continue; }
        if(ob.pvBuffer){ sent=!ob.cbBuffer||sock_send(c->s,ob.pvBuffer,ob.cbBuffer); FreeContextBuffer(ob.pvBuffer); if(!sent)goto cut; }
        if(ib[1].BufferType==SECBUFFER_EXTRA&&ib[1].cbBuffer){ memmove(c->in,c->in+c->inlen-ib[1].cbBuffer,ib[1].cbBuffer); c->inlen=ib[1].cbBuffer; }
        else c->inlen=0;
        if(st==SEC_E_OK)break;
        if(st!=SEC_I_CONTINUE_NEEDED){ err(L"TLS 연결을 맺지 못했습니다(0x%08X). 서버가 지원하는 TLS 버전이나 암호 방식이 맞지 않을 수 있습니다.",(unsigned)st); return 0; }
        more=c->inlen==0;
    }
    if(QueryContextAttributesW(&c->ctx,SECPKG_ATTR_STREAM_SIZES,&c->sz)!=SEC_E_OK)goto cut;
    PCCERT_CONTEXT cert=0; unsigned char hash[32]; DWORD n=32; int ok=0;
    if(QueryContextAttributesW(&c->ctx,SECPKG_ATTR_REMOTE_CERT_CONTEXT,&cert)!=SEC_E_OK||!cert){ err(L"서버가 인증서를 보내지 않았습니다."); return 0; }
    if(CertGetCertificateContextProperty(cert,CERT_SHA256_HASH_PROP_ID,hash,&n)&&n==32){
        if(data){ ok=!memcmp(hash,r->certhash,32); if(!ok)err(L"데이터 연결의 인증서가 제어 연결의 것과 달라 전송을 중단했습니다."); }
        else { memcpy(r->certhash,hash,32); ok=cert_check(r,cert); }
    }
    CertFreeCertificateContext(cert);
    return ok;
cut:
    err(L"TLS 연결을 맺는 중에 서버와의 연결이 끊겼습니다.");
    return 0;
}

/* ------------------------------------------------------------------------------------------ FTPS */
static SOCKET sock_tune(SOCKET s){
    DWORD ms=30000; int on=1;
    setsockopt(s,SOL_SOCKET,SO_RCVTIMEO,(const char*)&ms,sizeof ms);
    setsockopt(s,SOL_SOCKET,SO_SNDTIMEO,(const char*)&ms,sizeof ms);
    setsockopt(s,IPPROTO_TCP,TCP_NODELAY,(const char*)&on,sizeof on);
    return s;
}
static SOCKET tcp_connect(const wchar_t *host,int port){
    ADDRINFOW hints,*res=0; memset(&hints,0,sizeof hints); hints.ai_socktype=SOCK_STREAM;
    wchar_t ps[8]; swprintf(ps,8,L"%d",port);
    if(GetAddrInfoW(host,ps,&hints,&res))return INVALID_SOCKET;
    SOCKET s=INVALID_SOCKET;
    for(ADDRINFOW *a=res;a&&s==INVALID_SOCKET;a=a->ai_next){
        s=socket(a->ai_family,a->ai_socktype,a->ai_protocol);
        if(s!=INVALID_SOCKET&&connect(s,a->ai_addr,(int)a->ai_addrlen)){ closesocket(s); s=INVALID_SOCKET; }
    }
    FreeAddrInfoW(res);
    return s==INVALID_SOCKET?s:sock_tune(s);
}
/* one line of the control connection without its CRLF -> length or -1 */
static int ftp_line(Rm *r,char *out,int cap){
    int n=0;
    for(;;){
        if(r->rpos==r->rlen){
            int k=conn_read(&r->ctl,r->rb,sizeof r->rb); if(k<=0)return -1;
            r->rlen=k; r->rpos=0;
        }
        char c=r->rb[r->rpos++];
        if(c=='\n'){ if(n&&out[n-1]=='\r')n--; out[n]=0; return n; }
        if(n<cap-1)out[n++]=c;
    }
}
/* a whole reply -> its code (or -1); text receives every line */
static int ftp_reply(Rm *r,char *text,int cap){
    char line[1024]; int code=-1,used=0;
    if(text&&cap)*text=0;
    for(int i=0;i<400;i++){
        int n=ftp_line(r,line,sizeof line); if(n<0)return -1;
        if(text&&used+n+2<cap){ memcpy(text+used,line,(size_t)n); used+=n; text[used++]='\n'; text[used]=0; }
        int numbered=n>=3&&line[0]>='0'&&line[0]<='9'&&line[1]>='0'&&line[1]<='9'&&line[2]>='0'&&line[2]<='9';
        if(code<0){
            if(!numbered)return -1;
            code=atoi(line);
            if(n==3||line[3]!='-')return code;
        } else if(numbered&&atoi(line)==code&&(n==3||line[3]==' '))return code;
    }
    return -1;
}
static int ftp_cmd(Rm *r,char *text,int cap,const char *fmt,...){
    char line[2400]; va_list a; va_start(a,fmt); int n=vsnprintf(line,sizeof line-2,fmt,a); va_end(a);
    if(n<0||n>=(int)sizeof line-2||strpbrk(line,"\r\n"))return 0;            /* 0: refused here, nothing was sent */
    line[n++]='\r'; line[n++]='\n';
    if(!conn_write(&r->ctl,line,(size_t)n))return -1;
    return ftp_reply(r,text,cap);
}
static void ftps_drop(Rm *r){ conn_close(r,&r->ctl); r->rlen=r->rpos=0; }
static int ftps_connect(Rm *r){
    char text[2000]; int code;
    if(!r->hascred){
        SCHANNEL_CRED sc; memset(&sc,0,sizeof sc); sc.dwVersion=SCHANNEL_CRED_VERSION;
        sc.dwFlags=SCH_CRED_MANUAL_CRED_VALIDATION|SCH_CRED_NO_DEFAULT_CREDS|SCH_USE_STRONG_CRYPTO;
        if(AcquireCredentialsHandleW(NULL,(wchar_t*)UNISP_NAME_W,SECPKG_CRED_OUTBOUND,NULL,&sc,NULL,NULL,&r->cred,NULL)!=SEC_E_OK){ err(L"TLS를 준비하지 못했습니다."); return 0; }
        r->hascred=1;
    }
    ftps_drop(r);
    r->ctl.s=tcp_connect(r->host,r->port);
    if(r->ctl.s==INVALID_SOCKET){ err(L"%ls:%d 서버에 연결하지 못했습니다.",r->host,r->port); return 0; }
    if(r->implicit&&!tls_start(r,&r->ctl,0))goto fail;
    if(ftp_reply(r,text,sizeof text)!=220){ err(L"%ls:%d 서버가 FTP 인사를 보내지 않았습니다.",r->host,r->port); goto fail; }
    if(!r->implicit){
        if(ftp_cmd(r,0,0,"AUTH TLS")!=234){ err(L"%ls:%d 서버가 TLS(AUTH TLS)를 받아들이지 않았습니다. 평문 FTP 서버라면 ftp:// 주소를 쓰세요.",r->host,r->port); goto fail; }
        if(!tls_start(r,&r->ctl,0))goto fail;
    }
    char *u=to_utf8(r->user),*p=to_utf8(r->pass);
    code=u&&p?ftp_cmd(r,0,0,"USER %s",u):-1;
    if(code==331)code=ftp_cmd(r,0,0,"PASS %s",p);
    free(u); if(p)SecureZeroMemory(p,strlen(p)); free(p);
    if(code!=230&&code!=232){ err(L"%ls:%d 서버가 로그인을 받아들이지 않았습니다. 사용자 이름과 암호를 확인하세요.",r->host,r->port); goto fail; }
    ftp_cmd(r,0,0,"PBSZ 0");
    if(ftp_cmd(r,0,0,"PROT P")/100!=2){ err(L"%ls:%d 서버가 데이터 연결의 암호화(PROT P)를 받아들이지 않았습니다.",r->host,r->port); goto fail; }
    r->mlsd=ftp_cmd(r,text,sizeof text,"FEAT")==211&&(strstr(text,"MLST")||strstr(text,"MLSD"));
    r->precise=r->mlsd;
    ftp_cmd(r,0,0,"OPTS UTF8 ON");
    if(ftp_cmd(r,0,0,"TYPE I")/100!=2){ err(L"%ls:%d 서버가 이진 전송을 받아들이지 않았습니다.",r->host,r->port); goto fail; }
    return 1;
fail:
    ftps_drop(r); return 0;
}
typedef int (*Sink)(void *ctx,const void *p,int n);
/* a passive data transfer: cmd is sent once the data connection stands; everything received goes to sink */
static int ftp_xfer(Rm *r,const char *cmd,Sink sink,void *ctx){
    char text[600]; int port=0,code=0;
    if(!r->noepsv){
        code=ftp_cmd(r,text,sizeof text,"EPSV"); if(code<0)return LOST;
        char *p=code==229?strstr(text,"(|||"):0;
        if(p)port=atoi(p+4); else r->noepsv=1;
    }
    if(!port){
        int h[6]; code=ftp_cmd(r,text,sizeof text,"PASV"); if(code<0)return LOST;
        char *p=code==227?text+3:0;
        while(p&&*p&&!(*p>='0'&&*p<='9'))p++;
        if(!p||sscanf(p,"%d,%d,%d,%d,%d,%d",&h[0],&h[1],&h[2],&h[3],&h[4],&h[5])!=6)return NO;
        port=(h[4]&255)*256+(h[5]&255);              /* the address in the reply is ignored: same host as the control connection */
    }
    if(port<=0||port>65535)return NO;
    struct sockaddr_storage peer; int plen=sizeof peer;
    if(getpeername(r->ctl.s,(struct sockaddr*)&peer,&plen))return LOST;
    if(peer.ss_family==AF_INET6)((struct sockaddr_in6*)&peer)->sin6_port=htons((u_short)port);
    else ((struct sockaddr_in*)&peer)->sin_port=htons((u_short)port);
    Conn d; conn_init(&d);
    d.s=socket(peer.ss_family,SOCK_STREAM,IPPROTO_TCP);
    if(d.s==INVALID_SOCKET)return NO;
    sock_tune(d.s);
    if(connect(d.s,(struct sockaddr*)&peer,plen)){ conn_close(r,&d); return NO; }
    code=ftp_cmd(r,0,0,"%s",cmd);
    if(code/100!=1){ conn_close(r,&d); return code<0?LOST:NO; }
    int ok=tls_start(r,&d,1);
    if(ok){
        char *buf=malloc(65536); int k=-1;
        while(buf&&(k=conn_read(&d,buf,65536))>0)if(!sink(ctx,buf,k)){ k=-1; break; }
        free(buf); ok=k==0;
    }
    conn_close(r,&d);
    code=ftp_reply(r,0,0);
    if(code<0)return LOST;
    return ok&&code/100==2?OK:NO;
}
static int sink_buf(void *ctx,const void *p,int n){ Buf *b=ctx; b_put(b,p,(size_t)n); return !b->bad&&b->n<(64u<<20); }
static int sink_file(void *ctx,const void *p,int n){ DWORD w; return WriteFile((HANDLE)ctx,p,(DWORD)n,&w,NULL)&&w==(DWORD)n; }
static int digits(const char *s,int n,int *out){
    int v=0; for(int i=0;i<n;i++){ if(s[i]<'0'||s[i]>'9')return 0; v=v*10+s[i]-'0'; } *out=v; return 1;
}
/* "type=file;size=12;modify=20261130041400; name" (RFC 3659) */
static void parse_mlsd(List *l,char *line){
    char *sp=strchr(line,' '); if(!sp)return;
    *sp=0; const char *name=sp+1; int dir=-1; uint64_t size=0,mt=0;
    for(char *f=strtok(line,";");f;f=strtok(NULL,";")){
        char *eq=strchr(f,'='); if(!eq)continue;
        *eq++=0;
        if(!_stricmp(f,"type")){ if(!_stricmp(eq,"file"))dir=0; else if(!_stricmp(eq,"dir"))dir=1; }
        else if(!_stricmp(f,"size"))size=_strtoui64(eq,NULL,10);
        else if(!_stricmp(f,"modify")){
            int y,mo,d,h,mi,s;
            if(strlen(eq)>=14&&digits(eq,4,&y)&&digits(eq+4,2,&mo)&&digits(eq+6,2,&d)&&digits(eq+8,2,&h)&&digits(eq+10,2,&mi)&&digits(eq+12,2,&s))mt=ymd_ft(y,mo,d,h,mi,s);
        }
    }
    if(dir>=0)l_add(l,name,(int)strlen(name),dir,size,mt);          /* cdir, pdir and links are left out */
}
/* "drwxr-xr-x 1 owner group 123 Nov 30 13:14 name" / "... Nov 30  2025 name" / "11-30-26  01:14PM <DIR> name" */
static void parse_list(List *l,char *line){
    static const char months[]="janfebmaraprmayjunjulaugsepoctnovdec";
    char *tok[9]; int nt=0; char *p=line;
    if(*p>='0'&&*p<='9'){                                             /* the DOS form */
        int mo,d,y,h,mi; char ap[3]="",what[40]=""; int used=0;
        if(sscanf(p,"%d-%d-%d %d:%d%2s %39s %n",&mo,&d,&y,&h,&mi,ap,what,&used)<7||!used)return;
        if(y<70)y+=2000; else if(y<100)y+=1900;
        if((ap[0]|32)=='p'&&h<12)h+=12; else if((ap[0]|32)=='a'&&h==12)h=0;
        int dir=!_stricmp(what,"<DIR>");
        l_add(l,p+used,(int)strlen(p+used),dir,dir?0:_strtoui64(what,NULL,10),ymd_ft(y,mo,d,h,mi,0));
        return;
    }
    if(*p!='d'&&*p!='-'&&*p!='l')return;
    while(nt<8){
        while(*p==' ')p++;
        if(!*p)return;
        tok[nt++]=p;
        while(*p&&*p!=' ')p++;
        if(*p)*p++=0;                                                 /* one separator; the name may begin with more */
        int m=nt-3;                                                   /* the month, once day and time/year are in */
        if(m>=3&&strlen(tok[m])==3&&strspn(tok[m-1],"0123456789")==strlen(tok[m-1])){
            char mm[4]={(char)(tok[m][0]|32),(char)(tok[m][1]|32),(char)(tok[m][2]|32),0}; const char *hit=strstr(months,mm);
            if(hit&&(hit-months)%3==0){
                int mo=(int)(hit-months)/3+1,d=atoi(tok[m+1]),y,h=0,mi=0;
                SYSTEMTIME now; GetSystemTime(&now);
                if(strchr(tok[m+2],':')){                             /* no year: the most recent such date */
                    sscanf(tok[m+2],"%d:%d",&h,&mi); y=now.wYear;
                    if(mo>now.wMonth||(mo==now.wMonth&&d>now.wDay+1))y--;
                } else y=atoi(tok[m+2]);
                char *name=p,*arrow=line[0]=='l'?strstr(name," -> "):0;
                if(arrow)*arrow=0;
                if(line[0]!='l')l_add(l,name,(int)strlen(name),line[0]=='d',_strtoui64(tok[m-1],NULL,10),ymd_ft(y,mo,d,h,mi,0));
                return;                                               /* a link: kind unknown, left out */
            }
        }
    }
}
static int ftps_list(Rm *r,const char *path,List *l){
    int code=ftp_cmd(r,0,0,"CWD %s",*path?path:"/");
    if(code<0)return LOST;
    if(code/100!=2)return NO;
    Buf b={0}; int res=NO;
    if(r->mlsd){
        res=ftp_xfer(r,"MLSD",sink_buf,&b);
        if(res==NO&&!b.n){ r->mlsd=r->precise=0; }                    /* announced but refused: the old listing */
    }
    if(!r->mlsd){ b.n=0; res=ftp_xfer(r,"LIST",sink_buf,&b); }
    if(res==OK&&!b.bad){
        b_u8(&b,0);
        for(char *line=(char*)b.p,*next;line&&*line;line=next){
            next=strchr(line,'\n'); if(next)*next++=0;
            size_t n=strlen(line); if(n&&line[n-1]=='\r')line[n-1]=0;
            if(r->mlsd)parse_mlsd(l,line); else parse_list(l,line);
        }
    }
    free(b.p);
    return res;
}
static int ftps_get(Rm *r,const char *path,HANDLE file){
    char cmd[2300];
    if(snprintf(cmd,sizeof cmd,"RETR %s",path)>=(int)sizeof cmd||strpbrk(cmd,"\r\n"))return NO;
    return ftp_xfer(r,cmd,sink_file,file);
}

/* ------------------------------------------------------------------------------------------ SFTP */
enum { FXP_INIT=1,FXP_VERSION=2,FXP_OPEN=3,FXP_CLOSE=4,FXP_READ=5,FXP_OPENDIR=11,FXP_READDIR=12,FXP_REALPATH=16,FXP_STAT=17,
       FXP_STATUS=101,FXP_HANDLE=102,FXP_DATA=103,FXP_NAME=104,FXP_ATTRS=105, FX_EOF=1 };
typedef struct { int has_size,has_perm,has_time; uint64_t size; uint32_t perm,mtime; } Attr;
static int pipe_write(HANDLE h,const void *p,size_t n){
    const char *b=p; DWORD k;
    while(n){ if(!WriteFile(h,b,(DWORD)(n>65536?65536:n),&k,NULL)||!k)return 0; b+=k; n-=k; }
    return 1;
}
static int pipe_read(HANDLE h,void *p,size_t n){
    char *b=p; DWORD k;
    while(n){ if(!ReadFile(h,b,(DWORD)n,&k,NULL)||!k)return 0; b+=k; n-=k; }
    return 1;
}
/* sf_send(r, type, payload): the payload buffer is consumed */
static int sf_send(Rm *r,int type,Buf *pl){
    unsigned char head[5]; uint32_t len=(uint32_t)pl->n+1; int ok=!pl->bad;
    head[0]=len>>24; head[1]=len>>16; head[2]=len>>8; head[3]=len; head[4]=(unsigned char)type;
    ok=ok&&pipe_write(r->hin,head,5)&&pipe_write(r->hin,pl->p,pl->n);
    free(pl->p); memset(pl,0,sizeof *pl);
    return ok;
}
/* sf_recv(r, out) -> the type of the packet (payload in out, to be freed) or -1 */
static int sf_recv(Rm *r,Buf *out){
    unsigned char head[5]; memset(out,0,sizeof *out);
    if(!pipe_read(r->hout,head,5))return -1;
    uint32_t len=(uint32_t)head[0]<<24|(uint32_t)head[1]<<16|(uint32_t)head[2]<<8|head[3];
    if(!len||len>(1u<<20))return -1;
    out->n=len-1; out->p=malloc(out->n+1);
    if(!out->p||!pipe_read(r->hout,out->p,out->n)){ free(out->p); out->p=0; return -1; }
    return head[4];
}
/* a request that carries one string (path or handle) -> the reply packet with its id checked and consumed */
static int sf_ask(Rm *r,int type,const void *s,size_t n,Buf *reply,Rd *rd){
    Buf q={0}; uint32_t id=++r->id; b_u32(&q,id); b_str(&q,s,n);
    if(type==FXP_OPEN){ b_u32(&q,1); b_u32(&q,0); }                   /* read, no attributes */
    if(!sf_send(r,type,&q))return -1;
    int t=sf_recv(r,reply); if(t<0)return -1;
    rd->p=reply->p; rd->n=reply->n; rd->pos=0; rd->bad=0;
    if(r_u32(rd)!=id||rd->bad){ free(reply->p); reply->p=0; return -1; }
    return t;
}
static void sf_attr(Rd *rd,Attr *a){
    memset(a,0,sizeof *a);
    uint32_t fl=r_u32(rd),n;
    if(fl&1){ a->size=r_u64(rd); a->has_size=1; }
    if(fl&2){ r_u32(rd); r_u32(rd); }
    if(fl&4){ a->perm=r_u32(rd); a->has_perm=1; }
    if(fl&8){ r_u32(rd); a->mtime=r_u32(rd); a->has_time=1; }
    if(fl&0x80000000u)for(uint32_t c=r_u32(rd);c&&!rd->bad;c--){ r_str(rd,&n); r_str(rd,&n); }
}
static void sf_close_handle(Rm *r,const unsigned char *h,uint32_t hn){
    Buf rep; Rd rd; if(sf_ask(r,FXP_CLOSE,h,hn,&rep,&rd)>=0)free(rep.p);
}
static int sf_list(Rm *r,const char *path,List *l){
    Buf rep; Rd rd; int t=sf_ask(r,FXP_OPENDIR,path,strlen(path),&rep,&rd);
    if(t<0)return LOST;
    if(t!=FXP_HANDLE){ free(rep.p); return NO; }
    uint32_t hn; const unsigned char *hp=r_str(&rd,&hn);
    unsigned char h[256]; if(rd.bad||hn>sizeof h){ free(rep.p); return LOST; }
    memcpy(h,hp,hn); free(rep.p);
    int res=OK;
    for(;;){
        t=sf_ask(r,FXP_READDIR,h,hn,&rep,&rd);
        if(t<0)return LOST;
        if(t!=FXP_NAME){ if(t!=FXP_STATUS||r_u32(&rd)!=FX_EOF)res=NO; free(rep.p); break; }
        uint32_t count=r_u32(&rd);
        for(uint32_t i=0;i<count&&!rd.bad;i++){
            uint32_t nn,ln; const unsigned char *name=r_str(&rd,&nn),*lname=r_str(&rd,&ln); Attr a; sf_attr(&rd,&a);
            if(rd.bad)break;
            int kind=a.has_perm?(int)(a.perm&0170000):ln&&lname[0]=='d'?0040000:ln&&lname[0]=='l'?0120000:0100000;
            if(kind==0120000&&name_ok((const char*)name,(int)nn)){        /* a link counts as what it points to */
                Buf full={0},rep2; Rd rd2; b_put(&full,path,strlen(path)); b_u8(&full,'/'); b_put(&full,name,nn);
                int t2=full.bad?-2:sf_ask(r,FXP_STAT,full.p,full.n,&rep2,&rd2);
                free(full.p);
                if(t2==-1){ free(rep.p); return LOST; }
                kind=0;
                if(t2==FXP_ATTRS){ sf_attr(&rd2,&a); if(!rd2.bad&&a.has_perm)kind=(int)(a.perm&0170000); }
                if(t2>=0)free(rep2.p);
            }
            if(kind==0040000||kind==0100000)l_add(l,(const char*)name,(int)nn,kind==0040000,a.size,a.has_time?unix_ft(a.mtime):0);
        }
        if(rd.bad){ free(rep.p); return LOST; }
        free(rep.p);
    }
    sf_close_handle(r,h,hn);
    return res;
}
static int sf_get(Rm *r,const char *path,HANDLE file){
    enum { CH=32768, WIN=8 };
    Buf rep; Rd rd; int t=sf_ask(r,FXP_OPEN,path,strlen(path),&rep,&rd);
    if(t<0)return LOST;
    if(t!=FXP_HANDLE){ free(rep.p); return NO; }
    uint32_t hn; const unsigned char *hp=r_str(&rd,&hn);
    unsigned char h[256]; if(rd.bad||hn>sizeof h){ free(rep.p); return LOST; }
    memcpy(h,hp,hn); free(rep.p);
    uint64_t off=0; int end=0,res=OK,one=0;
    while(!end&&res==OK){                              /* a window of reads is asked for at once, answered in order */
        int k=one?1:WIN; uint32_t ids[WIN]; uint64_t next=off+(uint64_t)k*CH; int stop=0;
        for(int i=0;i<k;i++){
            Buf q={0}; ids[i]=++r->id; b_u32(&q,ids[i]); b_str(&q,h,hn); b_u64(&q,off+(uint64_t)i*CH); b_u32(&q,CH);
            if(!sf_send(r,FXP_READ,&q))return LOST;
        }
        for(int i=0;i<k;i++){
            t=sf_recv(r,&rep); if(t<0)return LOST;
            rd.p=rep.p; rd.n=rep.n; rd.pos=0; rd.bad=0;
            if(r_u32(&rd)!=ids[i]){ free(rep.p); return LOST; }
            if(!stop){                                 /* after a short read or the end, the rest of the window is void */
                if(t==FXP_DATA){
                    uint32_t n; const unsigned char *p=r_str(&rd,&n); DWORD w;
                    if(rd.bad||n>CH){ free(rep.p); return LOST; }
                    if(!WriteFile(file,p,n,&w,NULL)||w!=n){ res=NO; stop=1; }
                    else if(n<CH){ stop=1; one=1; next=off+(uint64_t)i*CH+n; }
                } else { stop=1; if(t==FXP_STATUS&&r_u32(&rd)==FX_EOF)end=1; else res=NO; }
            }
            free(rep.p);
        }
        off=next;
    }
    sf_close_handle(r,h,hn);
    return res;
}
static void sf_drop(Rm *r){
    if(r->hin)CloseHandle(r->hin);
    if(r->hout)CloseHandle(r->hout);
    if(r->proc){ if(WaitForSingleObject(r->proc,1500)!=WAIT_OBJECT_0)TerminateProcess(r->proc,1); CloseHandle(r->proc); }
    if(r->herr)CloseHandle(r->herr);
    r->hin=r->hout=r->proc=r->herr=0;
}
/* the last line ssh wrote before it gave up */
static void sf_why(Rm *r,wchar_t *out,int cap){
    char buf[4000]; DWORD n=0; *out=0;
    if(!r->herr)return;
    LARGE_INTEGER size; if(!GetFileSizeEx(r->herr,&size))return;
    LARGE_INTEGER at; at.QuadPart=size.QuadPart>3999?size.QuadPart-3999:0;
    if(!SetFilePointerEx(r->herr,at,NULL,FILE_BEGIN)||!ReadFile(r->herr,buf,3999,&n,NULL))return;
    while(n&&(buf[n-1]=='\n'||buf[n-1]=='\r'||buf[n-1]==' '))n--;
    DWORD s=n; while(s&&buf[s-1]!='\n')s--;
    int k=MultiByteToWideChar(CP_UTF8,0,buf+s,(int)(n-s),out,cap-1); out[k>0?k:0]=0;
}
static void env_add(Buf *b,const wchar_t *name,const wchar_t *value){
    b_put(b,name,wcslen(name)*2); b_put(b,L"=",2); b_put(b,value,(wcslen(value)+1)*2);
}
static int sftp_connect(Rm *r){
    wchar_t cmd[2400],ssh[600],self[600],self_short[600],test[1200],why[500],evname[80];
    sf_drop(r);
    if(GetEnvironmentVariableW(L"BC_SFTP_SERVER",test,1200)-1<1199)wcscpy(cmd,test);      /* tests: an sftp-server on the pipes */
    else {
        GetPrivateProfileStringW(L"Remote",L"Ssh",L"",ssh,600,g_ini);
        if(!*ssh){
            wchar_t sys[300]; GetSystemDirectoryW(sys,300); swprintf(ssh,600,L"%ls\\OpenSSH\\ssh.exe",sys);
            if(GetFileAttributesW(ssh)==INVALID_FILE_ATTRIBUTES&&!SearchPathW(NULL,L"ssh.exe",NULL,600,ssh,NULL)){
                err(L"OpenSSH 클라이언트(ssh.exe)를 찾지 못했습니다. Windows 설정의 선택적 기능에서 'OpenSSH 클라이언트'를 설치하세요.");
                return 0;
            }
        }
        wchar_t user[300]=L"";
        if(*r->user)swprintf(user,300,L" -l \"%ls\"",r->user);
        swprintf(cmd,2400,L"\"%ls\" -x -oClearAllForwardings=yes -oPermitLocalCommand=no -oConnectTimeout=20 -oServerAliveInterval=15 -oServerAliveCountMax=3%ls%ls -p %d%ls -s -- \"%ls\" sftp",
                 ssh,r->batch&&!r->haspass?L" -oBatchMode=yes":L"",r->haspass?L" -oNumberOfPasswordPrompts=1":L"",r->port,user,r->host);
    }
    /* the environment of ssh: its questions come back to this program */
    Buf env={0}; wchar_t *cur=GetEnvironmentStringsW();
    for(const wchar_t *e=cur;e&&*e;e+=wcslen(e)+1)
        if(_wcsnicmp(e,L"SSH_ASKPASS",11)&&_wcsnicmp(e,L"BC_ASKPASS",10)&&_wcsnicmp(e,L"DISPLAY=",8))b_put(&env,e,(wcslen(e)+1)*2);
    if(cur)FreeEnvironmentStringsW(cur);
    GetModuleFileNameW(NULL,self,600);
    if(wcschr(self,L' ')&&GetShortPathNameW(self,self_short,600)-1<599)wcscpy(self,self_short);
    env_add(&env,L"SSH_ASKPASS",self); env_add(&env,L"SSH_ASKPASS_REQUIRE",L"force"); env_add(&env,L"DISPLAY",L":0");
    env_add(&env,L"BC_ASKPASS",r->batch?L"batch":L"ask");
    if(r->haspass){                                     /* the password of the address answers one password question */
        if(r->pwonce)CloseHandle(r->pwonce);
        swprintf(evname,80,L"BeCompareAsmAskpass_%lu_%p",GetCurrentProcessId(),(void*)r);
        r->pwonce=CreateEventW(NULL,TRUE,FALSE,evname);
        env_add(&env,L"BC_ASKPASS_ONCE",evname); env_add(&env,L"BC_ASKPASS_PW",r->pass);
    }
    b_put(&env,L"",2);
    SECURITY_ATTRIBUTES sa={sizeof sa,NULL,TRUE}; HANDLE inr=0,inw=0,outr=0,outw=0;
    wchar_t tmp[MAX_PATH],errpath[MAX_PATH];
    int ok=!env.bad&&CreatePipe(&inr,&inw,&sa,1<<16)&&CreatePipe(&outr,&outw,&sa,1<<16);
    if(ok){
        SetHandleInformation(inw,HANDLE_FLAG_INHERIT,0); SetHandleInformation(outr,HANDLE_FLAG_INHERIT,0);
        if(GetTempPathW(MAX_PATH,tmp)&&GetTempFileNameW(tmp,L"bcs",0,errpath))
            r->herr=CreateFileW(errpath,GENERIC_READ|GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,&sa,CREATE_ALWAYS,FILE_ATTRIBUTE_TEMPORARY|FILE_FLAG_DELETE_ON_CLOSE,NULL);
        if(r->herr==INVALID_HANDLE_VALUE)r->herr=0;
        STARTUPINFOW si; memset(&si,0,sizeof si); si.cb=sizeof si; si.dwFlags=STARTF_USESTDHANDLES;
        si.hStdInput=inr; si.hStdOutput=outw; si.hStdError=r->herr;
        PROCESS_INFORMATION pi;
        ok=CreateProcessW(NULL,cmd,NULL,NULL,TRUE,CREATE_NO_WINDOW|CREATE_UNICODE_ENVIRONMENT,env.p,NULL,&si,&pi);
        if(ok){ CloseHandle(pi.hThread); r->proc=pi.hProcess; r->hin=inw; r->hout=outr; inw=outr=0; }
    }
    if(inr)CloseHandle(inr);
    if(outw)CloseHandle(outw);
    if(inw)CloseHandle(inw);
    if(outr)CloseHandle(outr);
    if(env.p)SecureZeroMemory(env.p,env.n);
    free(env.p);
    if(!ok){ err(L"OpenSSH 클라이언트(ssh.exe)를 실행하지 못했습니다."); sf_drop(r); return 0; }
    Buf q={0},rep; b_u32(&q,3);
    if(!sf_send(r,FXP_INIT,&q)||sf_recv(r,&rep)!=FXP_VERSION){
        WaitForSingleObject(r->proc,2000);
        sf_why(r,why,500);
        err(L"%ls 서버에 SFTP로 연결하지 못했습니다.%ls%ls",r->host,*why?L"\n\nssh: ":L"",why);
        sf_drop(r); return 0;
    }
    free(rep.p);
    r->precise=1; r->id=0;
    return 1;
}
/* the absolute form of a path on the server ("" = where the session starts) -> malloc'ed UTF-8 or 0 */
static char *sf_realpath(Rm *r,const char *path){
    Buf rep; Rd rd; char *out=0;
    int t=sf_ask(r,FXP_REALPATH,*path?path:".",*path?strlen(path):1,&rep,&rd);
    if(t<0)return 0;
    if(t==FXP_NAME&&r_u32(&rd)>=1){
        uint32_t n; const unsigned char *p=r_str(&rd,&n);
        if(!rd.bad&&n<2000&&(out=malloc(n+1))){ memcpy(out,p,n); out[n]=0; }
    }
    free(rep.p); return out;
}

/* ------------------------------------------------------------------------------------------ the interface */
static const wchar_t *scheme_of(const wchar_t *url,int *kind,int *implicit,int *port){
    static const struct { const wchar_t *s; int n,kind,implicit,port; } t[]={
        {L"ftpes://",8,K_FTPS,0,21},{L"ftps://",7,K_FTPS,1,990},{L"sftp://",7,K_SFTP,0,22}};
    for(int i=0;i<3;i++)if(!_wcsnicmp(url,t[i].s,(size_t)t[i].n)){ *kind=t[i].kind; *implicit=t[i].implicit; *port=t[i].port; return url+t[i].n; }
    return 0;
}
/* rm_is_url(path) -> 1 for the addresses this module opens */
int rm_is_url(const wchar_t *url){ int a,b,c; return scheme_of(url,&a,&b,&c)!=0; }
static int part(wchar_t *out,const wchar_t *s,const wchar_t *e){
    size_t n=(size_t)(e-s); if(n>=260)return 0;
    memcpy(out,s,n*sizeof *s); out[n]=0; return 1;
}
static int connect_now(Rm *r){ return r->kind==K_FTPS?ftps_connect(r):sftp_connect(r); }
void rm_close(void *h);
void *rm_list(void *h,const wchar_t *path,uint64_t *count);
void rm_list_free(void *list,uint64_t count);
/* rm_open(url, base) -> a connection or 0 (rm_error says why); base (wchar[520]) receives the remote directory */
void *rm_open(const wchar_t *url,wchar_t *base){
    static int wsa;
    Rm *r=calloc(1,sizeof *r); if(!r)return 0;
    const wchar_t *s=scheme_of(url,&r->kind,&r->implicit,&r->port);
    InitializeCriticalSection(&r->cs); conn_init(&r->ctl); r->batch=(g_batch&4)!=0;
    *base=0;
    if(!s)goto bad;
    const wchar_t *end=s; while(*end&&*end!=L'/')end++;
    const wchar_t *at=0; for(const wchar_t *p=s;p<end;p++)if(*p==L'@')at=p;
    if(at){
        const wchar_t *colon=s; while(colon<at&&*colon!=L':')colon++;
        if(!part(r->user,s,colon))goto bad;
        if(colon<at){ if(!part(r->pass,colon+1,at))goto bad; r->haspass=1; }
        s=at+1;
    }
    const wchar_t *he=end;
    if(*s==L'['){                                          /* [IPv6] */
        const wchar_t *close=s; while(close<end&&*close!=L']')close++;
        if(close==end||!part(r->host,s+1,close))goto bad;
        he=close+1; if(he<end&&*he!=L':')goto bad;
    } else {
        he=s; while(he<end&&*he!=L':')he++;
        if(!part(r->host,s,he))goto bad;
    }
    if(he<end){                                            /* :port */
        int v=0; const wchar_t *p=he+1; if(p==end)goto bad;
        for(;p<end;p++){ if(*p<L'0'||*p>L'9')goto bad; v=v*10+(*p-L'0'); if(v>65535)goto bad; }
        if(!v)goto bad;
        r->port=v;
    }
    if(!*r->host||r->host[0]==L'-'||r->user[0]==L'-'||wcspbrk(r->host,L" \t\"'\\%")||wcspbrk(r->user,L" \t\"\\%"))goto bad;
    if(wcslen(end)>=520)goto bad;
    for(const wchar_t *p=url;*p;p++)if(*p<32)goto bad;
    wcscpy(base,end);
    size_t bn=wcslen(base); while(bn>1&&base[bn-1]==L'/')base[--bn]=0;
    if(bn==1&&base[0]==L'/'&&r->kind==K_FTPS)base[0]=0;    /* the root: ftp_remote adds the separator */
    if(r->kind==K_FTPS&&!*r->user){ wcscpy(r->user,L"anonymous"); if(!r->haspass)wcscpy(r->pass,L"becompare@asm"); }
    if(r->kind==K_FTPS&&!wsa){ WSADATA w; if(WSAStartup(MAKEWORD(2,2),&w)){ err(L"네트워크를 초기화하지 못했습니다."); rm_close(r); return 0; } wsa=1; }
    if(!connect_now(r)){ rm_close(r); *base=0; return 0; }
    if(r->kind==K_SFTP){                                   /* no path: the home directory; "/": the root as "" */
        if(!*base){
            char *home=sf_realpath(r,""); wchar_t *w=home?from_utf8(home,(int)strlen(home)):0;
            if(w&&wcslen(w)<520)wcscpy(base,w);
            free(w); free(home);
        }
        if(base[0]==L'/'&&!base[1])base[0]=0;
    }
    uint64_t n; void *first=rm_list(r,base,&n); rm_list_free(first,n==(uint64_t)-1?0:n);   /* a directory that is not there is not an empty one */
    if(n==(uint64_t)-1){
        err(L"%ls 서버에 연결했지만 폴더 %ls 을(를) 열 수 없습니다. 경로와 권한을 확인하세요.",r->host,*base?base:L"/");
        rm_close(r); *base=0; return 0;
    }
    return r;
bad:
    err(L"원격 주소를 읽을 수 없습니다. ftpes://사용자:암호@서버:포트/경로, ftps://…, sftp://사용자@서버/경로 형식으로 적으세요.");
    rm_close(r); return 0;
}
void rm_close(void *h){
    Rm *r=h; if(!r)return;
    if(r->kind==K_FTPS){
        if(r->ctl.s!=INVALID_SOCKET){ const char q[]="QUIT\r\n"; conn_write(&r->ctl,q,6); }
        ftps_drop(r);
        if(r->hascred)FreeCredentialsHandle(&r->cred);
    } else sf_drop(r);
    if(r->pwonce)CloseHandle(r->pwonce);
    SecureZeroMemory(r->pass,sizeof r->pass);
    DeleteCriticalSection(&r->cs);
    free(r);
}
/* rm_precise(h) -> 1 when the listing carries times to the second */
int rm_precise(void *h){ return ((Rm*)h)->precise; }
static char *remote_path(const wchar_t *path){
    char *p=to_utf8(path);
    if(p)for(char *c=p;*c;c++)if(*c=='\r'||*c=='\n'){ free(p); return 0; }
    return p;
}
/* rm_list(h, directory, &count) -> RmEnt[count] (rm_list_free), or 0 with count 0 for an empty directory
   and count -1 for one that could not be listed */
void *rm_list(void *h,const wchar_t *path,uint64_t *count){
    Rm *r=h; List l={0}; char *p=remote_path(path); int res=NO;
    *count=(uint64_t)-1; if(!p)return 0;
    EnterCriticalSection(&r->cs);
    for(int pass=0;pass<2;pass++){
        res=r->kind==K_FTPS?ftps_list(r,p,&l):sf_list(r,*p?p:"/",&l);
        if(res!=LOST)break;
        for(size_t i=0;i<l.n;i++)free(l.e[i].name);         /* an idle connection the server closed: once more */
        l.n=0;
        if(pass||!connect_now(r))break;
    }
    LeaveCriticalSection(&r->cs);
    free(p);
    rm_err_set=0;
    if(res!=OK){ for(size_t i=0;i<l.n;i++)free(l.e[i].name); l.n=0; }
    else *count=l.n;
    if(!l.n){ free(l.e); return 0; }
    return l.e;
}
void rm_list_free(void *list,uint64_t count){
    RmEnt *e=list; if(!e)return;
    for(uint64_t i=0;i<count;i++)free(e[i].name);
    free(e);
}
/* rm_get(h, remote file, local path) -> 1 when the whole file arrived */
int rm_get(void *h,const wchar_t *path,const wchar_t *local){
    Rm *r=h; char *p=remote_path(path); int res=NO;
    if(!p)return 0;
    EnterCriticalSection(&r->cs);
    for(int pass=0;pass<2;pass++){
        HANDLE f=CreateFileW(local,GENERIC_WRITE,0,NULL,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,NULL);
        if(f==INVALID_HANDLE_VALUE){ res=NO; break; }
        res=r->kind==K_FTPS?ftps_get(r,p,f):sf_get(r,p,f);
        CloseHandle(f);
        if(res!=LOST||pass||!connect_now(r))break;
    }
    LeaveCriticalSection(&r->cs);
    free(p);
    rm_err_set=0;
    if(res!=OK)DeleteFileW(local);                          /* never half a file */
    return res==OK;
}

/* ------------------------------------------------------------------------------------------ SSH_ASKPASS */
static wchar_t ap_text[600]; static int ap_done;
static LRESULT CALLBACK ap_proc(HWND h,UINT m,WPARAM w,LPARAM l){
    if(m==WM_COMMAND&&(LOWORD(w)==IDOK||LOWORD(w)==IDCANCEL)){
        if(LOWORD(w)==IDOK){ GetDlgItemTextW(h,100,ap_text,600); ap_done=1; }
        DestroyWindow(h); return 0;
    }
    if(m==WM_CLOSE){ DestroyWindow(h); return 0; }
    if(m==WM_DESTROY){ PostQuitMessage(0); return 0; }
    if(m==WM_CTLCOLORSTATIC){ SetBkMode((HDC)w,TRANSPARENT); return (LRESULT)GetSysColorBrush(COLOR_BTNFACE); }
    return DefWindowProcW(h,m,w,l);
}
static int ap_ask(const wchar_t *prompt){                      /* a secret typed by the user -> ap_text */
    HDC dc=GetDC(NULL); int dpi=GetDeviceCaps(dc,LOGPIXELSX); ReleaseDC(NULL,dc);
    #define S(v) MulDiv(v,dpi,96)
    NONCLIENTMETRICSW ncm; ncm.cbSize=sizeof ncm; SystemParametersInfoW(SPI_GETNONCLIENTMETRICS,sizeof ncm,&ncm,0);
    HFONT font=CreateFontIndirectW(&ncm.lfMessageFont);
    WNDCLASSW wc; memset(&wc,0,sizeof wc); wc.lpfnWndProc=ap_proc; wc.hInstance=GetModuleHandleW(NULL); wc.lpszClassName=L"BCAskpass";
    wc.hbrBackground=(HBRUSH)(COLOR_BTNFACE+1); wc.hCursor=LoadCursorW(NULL,(LPCWSTR)IDC_ARROW);
    RegisterClassW(&wc);
    RECT rc={0,0,S(440),S(150)}; AdjustWindowRectEx(&rc,WS_CAPTION|WS_SYSMENU,FALSE,WS_EX_DLGMODALFRAME|WS_EX_TOPMOST);
    int cw=rc.right-rc.left,ch=rc.bottom-rc.top;
    HWND h=CreateWindowExW(WS_EX_DLGMODALFRAME|WS_EX_TOPMOST,L"BCAskpass",L"BeCompare - SSH",WS_CAPTION|WS_SYSMENU,
                           (GetSystemMetrics(SM_CXSCREEN)-cw)/2,(GetSystemMetrics(SM_CYSCREEN)-ch)/2,cw,ch,NULL,NULL,wc.hInstance,NULL);
    if(!h)return 0;
    HWND c[4];
    c[0]=CreateWindowExW(0,L"STATIC",prompt,WS_CHILD|WS_VISIBLE|SS_NOPREFIX,S(14),S(12),S(412),S(54),h,NULL,wc.hInstance,NULL);
    c[1]=CreateWindowExW(WS_EX_CLIENTEDGE,L"EDIT",L"",WS_CHILD|WS_VISIBLE|WS_TABSTOP|ES_PASSWORD|ES_AUTOHSCROLL,S(14),S(72),S(412),S(24),h,(HMENU)100,wc.hInstance,NULL);
    c[2]=CreateWindowExW(0,L"BUTTON",L"확인",WS_CHILD|WS_VISIBLE|WS_TABSTOP|BS_DEFPUSHBUTTON,S(246),S(110),S(86),S(28),h,(HMENU)IDOK,wc.hInstance,NULL);
    c[3]=CreateWindowExW(0,L"BUTTON",L"취소",WS_CHILD|WS_VISIBLE|WS_TABSTOP,S(340),S(110),S(86),S(28),h,(HMENU)IDCANCEL,wc.hInstance,NULL);
    #undef S
    for(int i=0;i<4;i++)SendMessageW(c[i],WM_SETFONT,(WPARAM)font,TRUE);
    ShowWindow(h,SW_SHOW); SetForegroundWindow(h); SetFocus(c[1]);
    MSG msg;
    while(GetMessageW(&msg,NULL,0,0)>0)if(!IsDialogMessageW(h,&msg)){ TranslateMessage(&msg); DispatchMessageW(&msg); }
    DeleteObject(font);
    return ap_done;
}
static int has_word(const wchar_t *s,const wchar_t *word){
    size_t n=wcslen(word); for(;*s;s++)if(!_wcsnicmp(s,word,n))return 1;
    return 0;
}
/* rm_askpass(): when ssh started this program for a question, answer it on the standard output and exit;
   otherwise return at once. Called first thing in WinMain. */
void rm_askpass(void){
    wchar_t mode[16],kind[32]=L"",evname[80],prompt[600]=L"";
    if(GetEnvironmentVariableW(L"BC_ASKPASS",mode,16)-1>=15)return;
    int argc=0; wchar_t **argv=CommandLineToArgvW(GetCommandLineW(),&argc);
    if(argv&&argc>1){ wcsncpy(prompt,argv[1],599); prompt[599]=0; }
    GetEnvironmentVariableW(L"SSH_ASKPASS_PROMPT",kind,32);
    int batch=!wcscmp(mode,L"batch"),yesno=has_word(prompt,L"yes/no"),code=1;
    wchar_t *answer=0; static wchar_t pw[260];
    if(!_wcsicmp(kind,L"none")){ if(!batch)MessageBoxW(NULL,prompt,L"BeCompare - SSH",MB_OK|MB_ICONINFORMATION|MB_TOPMOST); code=0; }
    else if(!_wcsicmp(kind,L"confirm")||yesno){                   /* an unknown host key, for example */
        int yes=!batch&&MessageBoxW(NULL,prompt,L"BeCompare - SSH",MB_YESNO|MB_ICONWARNING|MB_DEFBUTTON2|MB_TOPMOST)==IDYES;
        if(yesno){ answer=yes?L"yes":L"no"; code=0; } else code=yes?0:1;
    } else {
        HANDLE once=0;
        if(has_word(prompt,L"password")&&!has_word(prompt,L"passphrase")&&GetEnvironmentVariableW(L"BC_ASKPASS_ONCE",evname,80)-1<79)
            once=OpenEventW(SYNCHRONIZE|EVENT_MODIFY_STATE,FALSE,evname);
        if(once&&WaitForSingleObject(once,0)==WAIT_TIMEOUT&&GetEnvironmentVariableW(L"BC_ASKPASS_PW",pw,260)-1<259){
            SetEvent(once); answer=pw; code=0;                    /* the password of the address, once */
        } else if(!batch&&ap_ask(prompt)){ answer=ap_text; code=0; }
    }
    if(answer){
        char out[1900]; int n=WideCharToMultiByte(CP_UTF8,0,answer,-1,out,sizeof out-2,NULL,NULL); DWORD w;
        if(n>0){ out[n-1]='\n'; WriteFile(GetStdHandle(STD_OUTPUT_HANDLE),out,(DWORD)n,&w,NULL); SecureZeroMemory(out,sizeof out); }
    }
    ExitProcess((UINT)code);
}
