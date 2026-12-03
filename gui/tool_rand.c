/* Tools > random values: integers in a range (optionally all different), decimals in a range, strings of
   chosen kinds of characters, UUIDs (version 4) and random bytes written in hexadecimal or in Base64:
   a token (Base64URL, the letters that need no escaping in an address or a header) or a secret key (Base64).

   The numbers come from the random generator of the system (BCryptGenRandom), and a value in a range is
   drawn without bias: a draw that would favour the low values is thrown away and drawn again. */
#define UNICODE
#define _UNICODE
#define _WIN32_WINNT 0x0600
#include <windows.h>
#include <bcrypt.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include "tools.h"

enum {TR_INT,TR_REAL,TR_STRING,TR_UUID,TR_HEX,TR_TOKEN,TR_KEY};   /* from TR_HEX on: random bytes, written in some way */
enum {TR_UPPER=1,TR_LOWER=2,TR_DIGIT=4,TR_SYMBOL=8};
enum {TR_MAXCOUNT=10000,TR_MAXLEN=4096,TR_MAXTEXT=8<<20};
typedef struct {
    int kind;
    const wchar_t *min,*max;                         /* TR_INT, TR_REAL: the range, both ends included */
    int decimals;                                    /* TR_REAL: digits after the point, 0 .. 15 */
    int length;                                      /* TR_STRING: characters; TR_HEX, TR_TOKEN, TR_KEY: bytes */
    int classes;                                     /* TR_STRING: TR_UPPER | ... */
    int count,unique;                                /* how many; TR_INT: no value twice */
    const wchar_t *sep;                              /* between two values */
} TrSpec;

static int rnd(void *out,size_t n){
    static unsigned char pool[1024]; static size_t left;
    unsigned char *o=out;
    while(n){
        if(!left){
            if(BCryptGenRandom(NULL,pool,sizeof pool,BCRYPT_USE_SYSTEM_PREFERRED_RNG)<0)return 0;
            left=sizeof pool;
        }
        size_t take=n<left?n:left;
        memcpy(o,pool+sizeof pool-left,take); SecureZeroMemory(pool+sizeof pool-left,take);
        left-=take; o+=take; n-=take;
    }
    return 1;
}
/* a value in 0 .. range-1, each as likely as any other (range 0: any 64-bit value) */
static int below(uint64_t range,uint64_t *v){
    uint64_t r;
    if(!range)return rnd(v,8);
    uint64_t over=(UINT64_MAX%range+1)%range;        /* how many of the highest values make the rest uneven */
    do{ if(!rnd(&r,8))return 0; }while(r>UINT64_MAX-over);
    *v=r%range;
    return 1;
}
static const wchar_t *skip(const wchar_t *s){ while(*s==L' '||*s==L'\t')s++; return s; }
static int integer(const wchar_t *s,int64_t *v){
    wchar_t *end; s=skip(s);
    if(!*s)return 0;
    errno=0; *v=_wcstoi64(s,&end,10);
    return end!=s&&!*skip(end)&&errno!=ERANGE;
}
static int real(const wchar_t *s,double *v){
    wchar_t *end; s=skip(s);
    if(!*s)return 0;
    *v=wcstod(s,&end);
    return end!=s&&!*skip(end)&&isfinite(*v)&&fabs(*v)<=1e15;
}

static const wchar_t *const sets[4]={L"ABCDEFGHIJKLMNOPQRSTUVWXYZ",L"abcdefghijklmnopqrstuvwxyz",L"0123456789",L"!@#$%^&*()-_=+[]{};:,.?"};
/* a string of that length: of the chosen kinds of characters and, when it is long enough, at least one of each */
static int string(const TrSpec *s,wchar_t *out){
    wchar_t all[100]; int n=0,kinds=0; uint64_t v;
    all[0]=0;
    for(int k=0;k<4;k++)if(s->classes&(1<<k)){ wcscat(all,sets[k]); kinds++; }
    n=(int)wcslen(all);
    for(int i=0;i<s->length;i++){ if(!below(n,&v))return 0; out[i]=all[v]; }
    if(s->length>=kinds){
        int at=0;
        for(int k=0;k<4;k++)if(s->classes&(1<<k)){ if(!below(wcslen(sets[k]),&v))return 0; out[at++]=sets[k][v]; }
        for(int i=s->length-1;i>0;i--){                    /* shuffled: the ones put first are anywhere */
            if(!below((uint64_t)i+1,&v))return 0;
            wchar_t t=out[i]; out[i]=out[v]; out[v]=t;
        }
    }
    out[s->length]=0;
    return 1;
}
/* bytes in Base64 (padded with =), or in Base64URL: - and _ for + and /, and no padding */
static void base64(const unsigned char *in,int n,int url,wchar_t *out){
    const wchar_t *digits=url?L"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_":L"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    for(int i=0;i<n;i+=3){
        unsigned v=in[i]<<16|(i+1<n?in[i+1]:0)<<8|(i+2<n?in[i+2]:0);
        *out++=digits[v>>18]; *out++=digits[(v>>12)&63];
        if(i+1<n)*out++=digits[(v>>6)&63]; else if(!url)*out++=L'=';
        if(i+2<n)*out++=digits[v&63]; else if(!url)*out++=L'=';
    }
    *out=0;
}
/* count different values of 0 .. range-1 (range 0: any 64-bit value), in the order they were drawn */
static int distinct(uint64_t range,int count,uint64_t *out){
    uint64_t v;
    if(range&&range<=65536){                               /* few values: the start of a shuffle of all of them */
        uint32_t *all=malloc(range*sizeof *all); if(!all)return 0;
        for(uint32_t i=0;i<range;i++)all[i]=i;
        for(int i=0;i<count;i++){
            if(!below(range-i,&v)){ free(all); return 0; }
            uint32_t t=all[i]; all[i]=all[i+v]; all[i+v]=t;
            out[i]=all[i];
        }
        free(all); return 1;
    }
    enum {SLOTS=32768};                                    /* many values: draw again when it was drawn before */
    uint64_t *seen=malloc(SLOTS*sizeof *seen); unsigned char *used=calloc(SLOTS,1); int ok=seen&&used;
    for(int i=0;ok&&i<count;){
        if(!below(range,&v)){ ok=0; break; }
        unsigned at=(unsigned)((v*0x9E3779B97F4A7C15ull)>>49);
        while(used[at]&&seen[at]!=v)at=(at+1)%SLOTS;
        if(used[at])continue;
        used[at]=1; seen[at]=v; out[i++]=v;
    }
    free(seen); free(used);
    return ok;
}
/* tr_generate(spec, err) -> the values, separated; free() it. NULL: *err says why, for the user. */
wchar_t *tr_generate(const TrSpec *s,const wchar_t **err){
    static const wchar_t *const no_random=L"시스템에서 난수를 얻지 못했습니다.";
    TlBuf b={0}; wchar_t one[TR_MAXLEN*2+8]; int64_t lo=0,hi=0; double flo=0,fhi=0; uint64_t range=0,*picks=NULL;
    *err=NULL;
    if(s->count<1||s->count>TR_MAXCOUNT){ *err=L"개수는 1에서 10000 사이입니다."; return NULL; }
    if(s->kind==TR_INT){
        if(!integer(s->min,&lo)||!integer(s->max,&hi)){ *err=L"최소와 최대에 정수를 넣으세요. (-9223372036854775808 ~ 9223372036854775807)"; return NULL; }
        if(lo>hi){ *err=L"최소가 최대보다 큽니다."; return NULL; }
        range=(uint64_t)hi-(uint64_t)lo+1;                 /* 0: every 64-bit value */
        if(s->unique){
            if(range&&range<(uint64_t)s->count){ *err=L"범위 안의 정수가 개수보다 적어 중복 없이 뽑을 수 없습니다."; return NULL; }
            if(!(picks=malloc(s->count*sizeof *picks))){ *err=L"메모리가 부족합니다."; return NULL; }
            if(!distinct(range,s->count,picks)){ free(picks); *err=no_random; return NULL; }
        }
    }else if(s->kind==TR_REAL){
        if(!real(s->min,&flo)||!real(s->max,&fhi)){ *err=L"최소와 최대에 숫자를 넣으세요. (크기 1e15 이하)"; return NULL; }
        if(flo>fhi){ *err=L"최소가 최대보다 큽니다."; return NULL; }
        if(s->decimals<0||s->decimals>15){ *err=L"소수 자릿수는 0에서 15 사이입니다."; return NULL; }
    }else if(s->kind==TR_STRING){
        if(s->length<1||s->length>TR_MAXLEN){ *err=L"길이는 1에서 4096 사이입니다."; return NULL; }
        if(!(s->classes&15)){ *err=L"문자 종류를 하나 이상 고르세요."; return NULL; }
    }else if(s->kind==TR_HEX||s->kind==TR_TOKEN||s->kind==TR_KEY){
        if(s->length<1||s->length>TR_MAXLEN){ *err=L"바이트 수는 1에서 4096 사이입니다."; return NULL; }
    }else if(s->kind!=TR_UUID){ *err=L"알 수 없는 종류입니다."; return NULL; }

    for(int i=0;i<s->count&&!*err;i++){
        uint64_t v; unsigned char raw[TR_MAXLEN];
        one[0]=0;
        switch(s->kind){
        case TR_INT:
            if(picks)v=picks[i]; else if(!below(range,&v)){ *err=no_random; break; }
            swprintf(one,40,L"%lld",(long long)(int64_t)((uint64_t)lo+v));
            break;
        case TR_REAL:
            if(!rnd(&v,8)){ *err=no_random; break; }
            swprintf(one,60,L"%.*f",s->decimals,flo+(fhi-flo)*((double)(v>>11)/9007199254740992.0));
            break;
        case TR_STRING:
            if(!string(s,one))*err=no_random;
            break;
        case TR_UUID:
            if(!rnd(raw,16)){ *err=no_random; break; }
            raw[6]=(raw[6]&0x0F)|0x40; raw[8]=(raw[8]&0x3F)|0x80;      /* version 4, the usual variant */
            swprintf(one,40,L"%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",raw[0],raw[1],raw[2],raw[3],raw[4],raw[5],
                     raw[6],raw[7],raw[8],raw[9],raw[10],raw[11],raw[12],raw[13],raw[14],raw[15]);
            break;
        case TR_HEX:
            for(int k=0;k<s->length;k++){
                unsigned char c;
                if(!rnd(&c,1)){ *err=no_random; break; }
                one[2*k]=L"0123456789abcdef"[c>>4]; one[2*k+1]=L"0123456789abcdef"[c&15]; one[2*k+2]=0;
            }
            break;
        case TR_TOKEN: case TR_KEY:
            if(!rnd(raw,s->length)){ *err=no_random; break; }
            base64(raw,s->length,s->kind==TR_TOKEN,one);
            SecureZeroMemory(raw,sizeof raw);
            break;
        }
        if(*err)break;
        if(i)tl_cat(&b,s->sep);
        tl_cat(&b,one);
        if(b.failed)*err=L"메모리가 부족합니다.";
        else if(b.n>TR_MAXTEXT)*err=L"결과가 너무 큽니다. 개수나 길이를 줄이세요.";
    }
    SecureZeroMemory(one,sizeof one);
    free(picks);
    if(*err){ free(b.p); return NULL; }
    return b.p;
}

/* ---------------------------------------------------------------- the window */
enum {R_GO=1,R_KIND=100,R_MIN,R_MAX,R_DEC,R_LEN,R_UPPER,R_LOWER,R_DIGIT,R_SYMBOL,R_COUNT,R_UNIQUE,R_SEP,R_OUT,R_COPY,
      R_LKIND=120,R_LCOUNT,R_LSEP,R_LMIN,R_LMAX,R_LDEC,R_LLEN};
static const wchar_t *const seps[]={L"\r\n",L",",L", ",L" ",L"\t"};

static int number(HWND h,int id){
    wchar_t t[24]; int64_t v;
    GetDlgItemTextW(h,id,t,24);
    return integer(t,&v)&&v>=INT_MIN&&v<=INT_MAX?(int)v:-1;
}
static int kind_of(HWND h){ return (int)SendDlgItemMessageW(h,R_KIND,CB_GETCURSEL,0,0); }
/* the fields that the chosen kind uses are the ones that can be filled in */
static void enable(HWND h){
    int k=kind_of(h),range=k==TR_INT||k==TR_REAL,len=k==TR_STRING||k>=TR_HEX;
    static const int ids[]={R_MIN,R_MAX,R_LMIN,R_LMAX,R_DEC,R_LDEC,R_UNIQUE,R_LEN,R_LLEN,R_UPPER,R_LOWER,R_DIGIT,R_SYMBOL};
    for(int i=0;i<(int)(sizeof ids/sizeof *ids);i++){
        int id=ids[i],on=id==R_DEC||id==R_LDEC?k==TR_REAL:id==R_UNIQUE?k==TR_INT:id==R_LEN||id==R_LLEN?len:id>=R_UPPER&&id<=R_SYMBOL?k==TR_STRING:range;
        EnableWindow(GetDlgItem(h,id),on);
    }
    SetDlgItemTextW(h,R_LLEN,k>=TR_HEX?L"바이트 수":L"길이");
}
static void generate(HWND h){
    wchar_t lo[64],hi[64]; TrSpec s; const wchar_t *err; int sep=(int)SendDlgItemMessageW(h,R_SEP,CB_GETCURSEL,0,0);
    memset(&s,0,sizeof s);
    GetDlgItemTextW(h,R_MIN,lo,64); GetDlgItemTextW(h,R_MAX,hi,64);
    s.kind=kind_of(h); s.min=lo; s.max=hi;
    s.decimals=number(h,R_DEC); s.length=number(h,R_LEN); s.count=number(h,R_COUNT);
    for(int k=0;k<4;k++)if(IsDlgButtonChecked(h,R_UPPER+k)==BST_CHECKED)s.classes|=1<<k;
    s.unique=IsDlgButtonChecked(h,R_UNIQUE)==BST_CHECKED;
    s.sep=seps[sep<0||sep>=(int)(sizeof seps/sizeof *seps)?0:sep];
    wchar_t *text=tr_generate(&s,&err);
    if(!text){ msgbox(h,err?err:L"생성하지 못했습니다.",MB_OK|MB_ICONWARNING); return; }
    SetDlgItemTextW(h,R_OUT,text);
    SecureZeroMemory(text,wcslen(text)*sizeof(wchar_t)); free(text);
}
static void combo(HWND c,const wchar_t *const *items,int n){
    for(int i=0;i<n;i++)SendMessageW(c,CB_ADDSTRING,0,(LPARAM)items[i]);
    SendMessageW(c,CB_SETCURSEL,0,0);
}
static void build(HWND h){
    static const wchar_t *const kinds[]={L"정수",L"실수",L"문자열",L"UUID",L"16진수",L"토큰 (Base64URL)",L"시크릿 키 (Base64)"};
    static const wchar_t *const sep_names[]={L"줄바꿈",L"쉼표",L"쉼표와 공백",L"공백",L"탭"};
    tl_child(h,L"STATIC",L"종류",SS_CENTERIMAGE,R_LKIND);
    combo(tl_child(h,L"COMBOBOX",L"",WS_TABSTOP|WS_VSCROLL|CBS_DROPDOWNLIST,R_KIND),kinds,7);
    tl_child(h,L"STATIC",L"개수",SS_CENTERIMAGE,R_LCOUNT);
    SendMessageW(tl_child(h,L"EDIT",L"10",WS_TABSTOP|WS_BORDER|ES_NUMBER|ES_AUTOHSCROLL,R_COUNT),EM_SETLIMITTEXT,5,0);
    tl_child(h,L"STATIC",L"구분",SS_CENTERIMAGE,R_LSEP);
    combo(tl_child(h,L"COMBOBOX",L"",WS_TABSTOP|WS_VSCROLL|CBS_DROPDOWNLIST,R_SEP),sep_names,5);
    tl_child(h,L"STATIC",L"최소",SS_CENTERIMAGE,R_LMIN);
    SendMessageW(tl_child(h,L"EDIT",L"1",WS_TABSTOP|WS_BORDER|ES_AUTOHSCROLL,R_MIN),EM_SETLIMITTEXT,40,0);
    tl_child(h,L"STATIC",L"최대",SS_CENTERIMAGE,R_LMAX);
    SendMessageW(tl_child(h,L"EDIT",L"100",WS_TABSTOP|WS_BORDER|ES_AUTOHSCROLL,R_MAX),EM_SETLIMITTEXT,40,0);
    tl_child(h,L"STATIC",L"소수 자릿수",SS_CENTERIMAGE,R_LDEC);
    SendMessageW(tl_child(h,L"EDIT",L"2",WS_TABSTOP|WS_BORDER|ES_NUMBER|ES_AUTOHSCROLL,R_DEC),EM_SETLIMITTEXT,2,0);
    tl_child(h,L"BUTTON",L"중복 없음",WS_TABSTOP|BS_AUTOCHECKBOX,R_UNIQUE);
    tl_child(h,L"STATIC",L"길이",SS_CENTERIMAGE,R_LLEN);
    SendMessageW(tl_child(h,L"EDIT",L"16",WS_TABSTOP|WS_BORDER|ES_NUMBER|ES_AUTOHSCROLL,R_LEN),EM_SETLIMITTEXT,4,0);
    tl_child(h,L"BUTTON",L"대문자",WS_TABSTOP|BS_AUTOCHECKBOX,R_UPPER);
    tl_child(h,L"BUTTON",L"소문자",WS_TABSTOP|BS_AUTOCHECKBOX,R_LOWER);
    tl_child(h,L"BUTTON",L"숫자",WS_TABSTOP|BS_AUTOCHECKBOX,R_DIGIT);
    tl_child(h,L"BUTTON",L"기호",WS_TABSTOP|BS_AUTOCHECKBOX,R_SYMBOL);
    CheckDlgButton(h,R_UPPER,BST_CHECKED); CheckDlgButton(h,R_LOWER,BST_CHECKED); CheckDlgButton(h,R_DIGIT,BST_CHECKED);
    HWND out=tl_child(h,L"EDIT",L"",WS_TABSTOP|WS_BORDER|WS_VSCROLL|ES_MULTILINE|ES_AUTOVSCROLL|ES_READONLY|ES_NOHIDESEL,R_OUT);
    SendMessageW(out,EM_SETLIMITTEXT,0,0);
    tl_child(h,L"BUTTON",L"생성",WS_TABSTOP|BS_DEFPUSHBUTTON,R_GO);
    tl_child(h,L"BUTTON",L"복사",WS_TABSTOP|BS_PUSHBUTTON,R_COPY);
    tl_child(h,L"BUTTON",L"닫기",WS_TABSTOP|BS_PUSHBUTTON,IDCANCEL);
    enable(h);
}
static void layout(HWND h,int w,int ht){
    int m=tl_sc(14),row=tl_sc(26),step=row+tl_sc(8),bh=tl_sc(30),bw=tl_sc(92),gap=tl_sc(8),by=ht-m-bh,x,y=m;
    x=m;          tl_move(h,R_LKIND,x,y,tl_sc(36),row);
    x+=tl_sc(40); tl_move(h,R_KIND,x,y,tl_sc(160),tl_sc(240));
    x+=tl_sc(176);tl_move(h,R_LCOUNT,x,y,tl_sc(36),row);
    x+=tl_sc(40); tl_move(h,R_COUNT,x,y,tl_sc(64),row);
    x+=tl_sc(80); tl_move(h,R_LSEP,x,y,tl_sc(36),row);
    x+=tl_sc(40); tl_move(h,R_SEP,x,y,tl_sc(120),tl_sc(240));
    y+=step;
    x=m;          tl_move(h,R_LMIN,x,y,tl_sc(36),row);
    x+=tl_sc(40); tl_move(h,R_MIN,x,y,tl_sc(150),row);
    x+=tl_sc(166);tl_move(h,R_LMAX,x,y,tl_sc(36),row);
    x+=tl_sc(40); tl_move(h,R_MAX,x,y,tl_sc(150),row);
    x+=tl_sc(166);tl_move(h,R_LDEC,x,y,tl_sc(76),row);
    x+=tl_sc(80); tl_move(h,R_DEC,x,y,tl_sc(40),row);
    x+=tl_sc(56); tl_move(h,R_UNIQUE,x,y,tl_sc(90),row);
    y+=step;
    x=m;          tl_move(h,R_LLEN,x,y,tl_sc(60),row);
    x+=tl_sc(64); tl_move(h,R_LEN,x,y,tl_sc(64),row);
    x+=tl_sc(80);
    for(int k=0;k<4;k++){ tl_move(h,R_UPPER+k,x,y,tl_sc(72),row); x+=tl_sc(78); }
    y+=step;
    tl_move(h,R_OUT,m,y,w-2*m,by-y-tl_sc(12));
    tl_move(h,R_GO,m,by,bw,bh);
    tl_move(h,R_COPY,w-m-2*bw-gap,by,bw,bh);
    tl_move(h,IDCANCEL,w-m-bw,by,bw,bh);
}
static void command(HWND h,int id,int code){
    if(id==R_GO)generate(h);
    else if(id==R_KIND&&code==CBN_SELCHANGE){
        enable(h);
        if(kind_of(h)==TR_TOKEN||kind_of(h)==TR_KEY)SetDlgItemTextW(h,R_LEN,L"32");     /* 256 bits: what a token or a key usually is */
    }
    else if(id==R_COPY&&code==BN_CLICKED){
        wchar_t *t=tl_text(GetDlgItem(h,R_OUT));
        if(t&&*t&&!tl_copy(h,t))msgbox(h,L"클립보드에 복사하지 못했습니다.",MB_OK|MB_ICONWARNING);
        if(t)SecureZeroMemory(t,wcslen(t)*sizeof(wchar_t));
        free(t);
    }
}
/* tool_rand_show(frame): Tools > random values */
void tool_rand_show(HWND frame){
    static const ToolDlg d={L"BCToolRand",L"난수 생성",720,460,700,300,build,layout,command,NULL,NULL};
    tl_modal(frame,&d);
}
