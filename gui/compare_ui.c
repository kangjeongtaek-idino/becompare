/* Shared presentation for the native comparison views. Control IDs stay in step
   with text.asm, merge.asm and fmerge.asm; comparison and save logic stays there. */
#define UNICODE
#define _UNICODE
#include <windows.h>
#include <commctrl.h>
#include <stdint.h>
#include <wchar.h>

extern int scl(int);
extern int pb_layout(HWND,int,int);
extern HFONT g_font, g_fontb;
extern uint32_t th_bg, th_fg, th_panel, th_same, th_accent, th_card_border;
extern HBRUSH th_panelbrush;
extern void tip_add(HWND,const wchar_t*);

enum { UI_TEXT=1, UI_MERGE=2, UI_FOLDER=3, UI_FMERGE=4 };
enum { OPTIONS=290, REPLACE=291, HEAD_L=292, HEAD_R=293,
       HEAD_M=294, HEAD_BASE=295, SHOW_BASE=296, ACCEPT_L=297, ACCEPT_R=298 };

static int maxi(int a,int b){return a>b?a:b;}
static int mini(int a,int b){return a<b?a:b;}
static HWND ctl(HWND h,int id){return GetDlgItem(h,id);}
static void place(HWND h,int id,int x,int y,int w,int height){
    MoveWindow(ctl(h,id),x,y,maxi(0,w),maxi(0,height),TRUE);
}
static void show(HWND h,int id,int visible){ShowWindow(ctl(h,id),visible?SW_SHOW:SW_HIDE);}
static int checked(HWND h,int id){return SendMessageW(ctl(h,id),BM_GETCHECK,0,0)==BST_CHECKED;}
static void fill(HDC dc,RECT r,COLORREF colour){
    HBRUSH b=CreateSolidBrush(colour);FillRect(dc,&r,b);DeleteObject(b);
}
static COLORREF blend(COLORREF a,COLORREF b){
    return RGB((GetRValue(a)+GetRValue(b))/2,(GetGValue(a)+GetGValue(b))/2,(GetBValue(a)+GetBValue(b))/2);
}

/* Keep real BUTTON semantics (keyboard, UIA, check state and BM_CLICK). Only
   the painting is replaced, including focus, disabled, pressed and hover states. */
static LRESULT CALLBACK button_proc(HWND h,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR id,DWORD_PTR ref){
    (void)ref;
    if(msg==WM_PAINT){
        HIGHCONTRASTW hc={.cbSize=sizeof hc};
        SystemParametersInfoW(SPI_GETHIGHCONTRAST,sizeof hc,&hc,0);
        if(hc.dwFlags&HCF_HIGHCONTRASTON)return DefSubclassProc(h,msg,wp,lp);
        PAINTSTRUCT ps;HDC dc=BeginPaint(h,&ps);RECT r;GetClientRect(h,&r);
        UINT state=(UINT)SendMessageW(h,BM_GETSTATE,0,0);
        int active=checked(GetParent(h),GetDlgCtrlID(h));
        int hot=GetPropW(h,L"BC.Compare.Hot")!=NULL;
        COLORREF bg=th_panel;
        if(active||hot)bg=blend(th_panel,th_card_border);
        if(state&BST_PUSHED)bg=blend(bg,th_accent);
        fill(dc,r,bg);
        if(active){RECT line=r;line.top=maxi(0,r.bottom-scl(2));fill(dc,line,th_accent);}
        SetBkMode(dc,TRANSPARENT);
        SetTextColor(dc,IsWindowEnabled(h)?th_fg:th_same);
        HFONT font=(HFONT)SendMessageW(h,WM_GETFONT,0,0);
        HGDIOBJ old=SelectObject(dc,font?font:g_font);
        wchar_t text[256];GetWindowTextW(h,text,256);
        r.left+=scl(4);r.right-=scl(4);
        DrawTextW(dc,text,-1,&r,DT_CENTER|DT_VCENTER|DT_SINGLELINE|DT_END_ELLIPSIS);
        if((state&BST_FOCUS)&&!(SendMessageW(h,WM_QUERYUISTATE,0,0)&UISF_HIDEFOCUS)){
            InflateRect(&r,-2,-2);DrawFocusRect(dc,&r);
        }
        SelectObject(dc,old);EndPaint(h,&ps);return 0;
    }
    if(msg==WM_MOUSEMOVE&&!GetPropW(h,L"BC.Compare.Hot")){
        TRACKMOUSEEVENT t={sizeof t,TME_LEAVE,h,0};TrackMouseEvent(&t);
        SetPropW(h,L"BC.Compare.Hot",(HANDLE)1);InvalidateRect(h,NULL,FALSE);
    }
    if(msg==WM_MOUSELEAVE){RemovePropW(h,L"BC.Compare.Hot");InvalidateRect(h,NULL,FALSE);}
    if(msg==WM_NCDESTROY){RemovePropW(h,L"BC.Compare.Hot");RemoveWindowSubclass(h,button_proc,id);}
    LRESULT result=DefSubclassProc(h,msg,wp,lp);
    if(msg==WM_ENABLE||msg==WM_SETFOCUS||msg==WM_KILLFOCUS||msg==BM_SETCHECK||msg==BM_SETSTATE||msg==WM_UPDATEUISTATE)
        InvalidateRect(h,NULL,FALSE);
    return result;
}

static LRESULT CALLBACK heading_proc(HWND h,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR id,DWORD_PTR ref){
    if(msg==WM_PAINT){
        PAINTSTRUCT ps;HDC dc=BeginPaint(h,&ps);RECT r;GetClientRect(h,&r);fill(dc,r,th_panel);
        RECT line=r;line.top=maxi(0,r.bottom-scl(1));fill(dc,line,ref?th_accent:th_card_border);
        r.left+=scl(10);r.right-=scl(8);SetBkMode(dc,TRANSPARENT);SetTextColor(dc,ref?th_accent:th_fg);
        HGDIOBJ old=SelectObject(dc,g_fontb);wchar_t text[256];GetWindowTextW(h,text,256);
        DrawTextW(dc,text,-1,&r,DT_SINGLELINE|DT_VCENTER|DT_END_ELLIPSIS|DT_NOPREFIX);
        SelectObject(dc,old);EndPaint(h,&ps);return 0;
    }
    if(msg==WM_NCDESTROY)RemoveWindowSubclass(h,heading_proc,id);
    return DefSubclassProc(h,msg,wp,lp);
}

static HWND add(HWND h,int id,const wchar_t *text,int toggle){
    HWND c=CreateWindowExW(0,toggle>=0?L"BUTTON":L"STATIC",text,
        WS_CHILD|WS_VISIBLE|(toggle>=0?WS_TABSTOP:0)|(toggle>0?BS_AUTOCHECKBOX|BS_PUSHLIKE:0),
        0,0,0,0,h,(HMENU)(INT_PTR)id,GetModuleHandleW(NULL),NULL);
    SendMessageW(c,WM_SETFONT,(WPARAM)g_font,0);
    if(toggle>=0)tip_add(c,text);
    else SetWindowSubclass(c,heading_proc,1,id==HEAD_M);
    return c;
}

static LRESULT CALLBACK view_proc(HWND h,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR id,DWORD_PTR kind){
    if(msg==WM_COMMAND&&HIWORD(wp)==BN_CLICKED){
        int c=LOWORD(wp);
        if(c==OPTIONS||c==REPLACE||c==SHOW_BASE){
            SendMessageW(h,WM_SIZE,0,0);InvalidateRect(h,NULL,TRUE);return 0;
        }
        if(kind==UI_MERGE&&(c==ACCEPT_L||c==ACCEPT_R)){
            SendMessageW(h,WM_COMMAND,c==ACCEPT_L?643:644,0);return 0;
        }
    }
    LRESULT result=DefSubclassProc(h,msg,wp,lp);
    if(msg==WM_APP+20){RedrawWindow(h,NULL,NULL,RDW_INVALIDATE|RDW_ALLCHILDREN);}
    if(msg==WM_NCDESTROY)RemoveWindowSubclass(h,view_proc,id);
    return result;
}

void compare_ui_init(HWND h,int kind){
    if(kind==UI_TEXT||kind==UI_MERGE||kind==UI_FMERGE)add(h,OPTIONS,L"비교 옵션",1);
    if(kind==UI_TEXT){
        add(h,REPLACE,L"바꾸기",1);
        add(h,HEAD_L,L"왼쪽 파일",-1);add(h,HEAD_R,L"오른쪽 파일",-1);
    }
    if(kind==UI_MERGE){
        add(h,SHOW_BASE,L"기준 파일 보기",1);
        add(h,HEAD_L,L"왼쪽 · 읽기 전용",-1);add(h,HEAD_R,L"오른쪽 · 읽기 전용",-1);
        add(h,HEAD_M,L"병합 결과 · 편집 가능",-1);add(h,HEAD_BASE,L"기준 파일 · 읽기 전용",-1);
        add(h,ACCEPT_L,L"현재 충돌에 왼쪽 내용 적용",0);SetWindowTextW(ctl(h,ACCEPT_L),L"→");
        add(h,ACCEPT_R,L"현재 충돌에 오른쪽 내용 적용",0);SetWindowTextW(ctl(h,ACCEPT_R),L"←");
        SetWindowTextW(ctl(h,646),L"결과 저장");SendMessageW(ctl(h,646),WM_SETFONT,(WPARAM)g_font,0);
    }
    if(kind==UI_FMERGE){
        SetWindowTextW(ctl(h,710),L"병합 실행");SendMessageW(ctl(h,710),WM_SETFONT,(WPARAM)g_font,0);
        SetWindowTextW(ctl(h,715),L"충돌 병합");SendMessageW(ctl(h,715),WM_SETFONT,(WPARAM)g_font,0);
    }
    SetWindowSubclass(h,view_proc,1,kind);
    for(HWND c=GetWindow(h,GW_CHILD);c;c=GetWindow(c,GW_HWNDNEXT)){
        wchar_t cls[32];GetClassNameW(c,cls,32);
        if(_wcsicmp(cls,L"BUTTON"))continue;
        DWORD style=(DWORD)GetWindowLongPtrW(c,GWL_STYLE);
        if((style&BS_TYPEMASK)<=BS_DEFPUSHBUTTON||(style&BS_PUSHLIKE))SetWindowSubclass(c,button_proc,1,0);
    }
}

typedef struct { HWND h;int width,x,y,gap,row; } Toolbar;
static Toolbar toolbar(HWND h,int y){RECT r;GetClientRect(h,&r);Toolbar b={h,r.right,scl(6),y,scl(6),scl(28)};return b;}
static void next(Toolbar *b){b->x=b->gap;b->y+=b->row+b->gap;}
static void item(Toolbar *b,int id,int width){
    int w=mini(scl(width),maxi(0,b->width-2*b->gap));
    if(b->x>b->gap&&b->x+w>b->width-b->gap)next(b);
    place(b->h,id,b->x,b->y,w,b->row);b->x+=w+b->gap;
}
static void optional(Toolbar *b,int id,int width,int open){show(b->h,id,open);if(open)item(b,id,width);}
static void group(Toolbar *b){b->x+=b->gap;}
static void options(Toolbar *b,const int (*items)[2],int n,int open){
    for(int i=0;i<n;i++)optional(b,items[i][0],items[i][1],open);
}

/* Return the content's y coordinate to the assembly gutter/pane layout. */
int compare_text_toolbar(HWND h){
    Toolbar b=toolbar(h,0);
    b.y=pb_layout(h,b.width,b.gap);
    item(&b,105,96);group(&b);item(&b,241,32);item(&b,242,32);
    group(&b);item(&b,243,42);item(&b,244,42);group(&b);item(&b,254,32);item(&b,255,32);
    group(&b);item(&b,245,86);item(&b,246,86);group(&b);item(&b,OPTIONS,90);
    int open=checked(h,OPTIONS);
    if(open)next(&b);
    const int actions[][2]={{247,90},{248,90},{249,90},{252,90},{253,100},{256,80}};
    options(&b,actions,6,open);
    if(open)next(&b);
    const int prefs[][2]={{211,110},{212,90},{213,120},{224,100},{214,90},{231,56},{215,100},{216,140},
        {217,170},{222,90},{225,190},{218,110},{219,110},{226,110},{227,120},{220,145},{228,145},{221,100},{223,90},{233,160},{232,220}};
    options(&b,prefs,(int)(sizeof prefs/sizeof prefs[0]),open);
    next(&b);item(&b,312,40);item(&b,303,180);item(&b,305,70);item(&b,304,70);item(&b,REPLACE,70);
    open=checked(h,REPLACE);
    if(open)next(&b);
    const int repl[][2]={{313,56},{306,180},{307,70},{308,100},{309,110}};
    options(&b,repl,5,open);
    next(&b);place(h,250,b.gap,b.y,b.width-2*b.gap,b.row);next(&b);
    int half=b.width/2;
    place(h,HEAD_L,0,b.y,half,b.row);place(h,HEAD_R,half,b.y,b.width-half,b.row);
    return b.y+b.row;
}

void compare_text_heading(HWND h,int unified){
    HWND l=ctl(h,HEAD_L);if(!l)return; /* embedded preview */
    SetWindowTextW(l,unified?L"통합 비교 · 왼쪽 / 오른쪽":L"왼쪽 파일");
    show(h,HEAD_R,!unified);
    if(unified){RECT r,client;GetWindowRect(l,&r);GetClientRect(h,&client);
        POINT p={r.left,r.top};ScreenToClient(h,&p);place(h,HEAD_L,0,p.y,client.right,r.bottom-r.top);}
}

/* Left / result / right; the optional ancestor is a separate reference below. */
void compare_merge_layout(HWND h,int three){
    Toolbar b=toolbar(h,0);b.y=pb_layout(h,b.width,b.gap);
    int half=(b.width-3*b.gap)/2, label=mini(scl(96),maxi(0,half/3)), browse=mini(scl(30),maxi(0,half-label));
    place(h,651,b.gap,b.y,label,b.row);place(h,107,b.gap+label,b.y,half-label-browse,b.row);
    place(h,108,b.gap+half-browse,b.y,browse,b.row);
    int x=2*b.gap+half;
    place(h,652,x,b.y,label,b.row);place(h,109,x+label,b.y,half-label-browse,b.row);
    place(h,110,x+half-browse,b.y,browse,b.row);
    next(&b);item(&b,105,96);group(&b);item(&b,641,32);item(&b,642,32);
    group(&b);item(&b,643,42);item(&b,644,42);item(&b,645,32);
    group(&b);item(&b,656,32);item(&b,657,32);group(&b);item(&b,646,90);
    group(&b);item(&b,SHOW_BASE,112);item(&b,OPTIONS,90);
    EnableWindow(ctl(h,SHOW_BASE),three);
    int open=checked(h,OPTIONS);
    if(open)next(&b);
    const int advanced[][2]={{647,110},{648,120},{658,120},{653,80},{654,80},{655,90},{661,110},{662,90},{663,120},{664,145},{665,145}};
    options(&b,advanced,11,open);
    next(&b);place(h,650,b.gap,b.y,b.width-2*b.gap,b.row);next(&b);
    RECT r;GetClientRect(h,&r);
    int base=three&&checked(h,SHOW_BASE), available=maxi(0,r.bottom-b.y), bottom=base?available/4:0;
    int heading=mini(b.row,maxi(0,available-bottom)), height=maxi(0,available-bottom-heading);
    int gap=mini(scl(32),b.width/8), pane=maxi(0,(b.width-2*gap)/3), mid=pane+gap, right=2*mid;
    place(h,HEAD_L,0,b.y,pane,heading);place(h,HEAD_M,mid,b.y,pane,heading);place(h,HEAD_R,right,b.y,b.width-right,heading);
    int top=b.y+heading;
    place(h,601,0,top,pane,height);place(h,610,mid,top,pane,height);place(h,603,right,top,b.width-right,height);
    place(h,ACCEPT_L,pane,top,gap,mini(b.row,height));place(h,ACCEPT_R,mid+pane,top,gap,mini(b.row,height));
    show(h,602,base);show(h,HEAD_BASE,base);
    int bh=mini(b.row,bottom);
    place(h,HEAD_BASE,0,top+height,b.width,bh);place(h,602,0,top+height+bh,b.width,maxi(0,bottom-bh));
}

void compare_fmerge_layout(HWND h){
    Toolbar b=toolbar(h,0);b.y=pb_layout(h,b.width,b.gap);
    int half=(b.width-3*b.gap)/2,label=mini(scl(110),maxi(0,half/3)),browse=mini(scl(30),maxi(0,half-label));
    place(h,651,b.gap,b.y,label,b.row);place(h,107,b.gap+label,b.y,half-label-browse,b.row);place(h,108,b.gap+half-browse,b.y,browse,b.row);
    int x=2*b.gap+half;
    place(h,652,x,b.y,label,b.row);place(h,109,x+label,b.y,half-label-browse,b.row);place(h,110,x+half-browse,b.y,browse,b.row);
    next(&b);item(&b,105,96);item(&b,106,32);group(&b);item(&b,711,42);item(&b,712,42);item(&b,713,32);item(&b,714,32);
    group(&b);item(&b,717,32);item(&b,718,32);group(&b);item(&b,715,90);item(&b,710,90);item(&b,716,90);group(&b);item(&b,OPTIONS,90);
    next(&b);item(&b,701,130);item(&b,705,40);item(&b,706,180);
    int open=checked(h,OPTIONS);
    if(open)next(&b);
    optional(&b,703,40,open);optional(&b,704,200,open);
    next(&b);place(h,702,b.gap,b.y,b.width-2*b.gap,b.row);next(&b);
    RECT r;GetClientRect(h,&r);place(h,700,0,b.y,b.width,maxi(0,r.bottom-b.y));
}
