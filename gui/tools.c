/* The windows of the Tools menu have this in common: a modal window over the frame, in the font, scale
   and colours of the application. Escape and the close box close it; Enter presses its default button
   (control 1). The tools themselves are tool_port.c, tool_rand.c and tool_net.c. */
#define UNICODE
#define _UNICODE
#define _WIN32_WINNT 0x0600
#define WINUSERAPI                                   /* user32 by its plain names, as the assembly modules call it: the UI test replaces the clipboard calls when linking */
#include <windows.h>
#include <commctrl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include "tools.h"

/* the look of the application (util.asm) */
extern HFONT g_font,g_mono;
extern uint64_t g_dpi,g_dark;
extern uint32_t th_bg,th_fg,th_panel;
extern HBRUSH th_bgbrush,th_panelbrush;
extern void set_ctl_theme(HWND);
HRESULT WINAPI DwmSetWindowAttribute(HWND,DWORD,LPCVOID,DWORD);
HRESULT WINAPI SetWindowTheme(HWND,LPCWSTR,LPCWSTR);

static HWND current;                                 /* the tool window that is open, if any */
static int done;

int tl_sc(int v){ return g_dpi?(int)(v*(int64_t)g_dpi/96):v; }
void tl_close(HWND h){ if(h==current)done=1; }

static LRESULT CALLBACK tool_proc(HWND h,UINT msg,WPARAM w,LPARAM l){
    const ToolDlg *d=(const ToolDlg*)GetWindowLongPtrW(h,GWLP_USERDATA);
    if(msg>=WM_APP&&msg<0xC000&&d&&d->message&&d->message(h,msg,w,l))return 0;
    switch(msg){
    case WM_NCCREATE: SetWindowLongPtrW(h,GWLP_USERDATA,(LONG_PTR)((CREATESTRUCTW*)l)->lpCreateParams); break;
    case WM_SIZE: if(d&&d->layout){ d->layout(h,LOWORD(l),HIWORD(l)); InvalidateRect(h,NULL,TRUE); } return 0;
    case WM_ERASEBKGND:                              /* the panel colour of the theme, light or dark */
        if(th_panelbrush){ RECT r; GetClientRect(h,&r); FillRect((HDC)w,&r,th_panelbrush); return 1; }
        break;
    case WM_CTLCOLORSTATIC: case WM_CTLCOLORBTN:
        if(th_panelbrush){ SetTextColor((HDC)w,th_fg); SetBkColor((HDC)w,th_panel); return (LRESULT)th_panelbrush; }
        break;
    case WM_CTLCOLOREDIT: case WM_CTLCOLORLISTBOX:
        if(th_bgbrush){ SetTextColor((HDC)w,th_fg); SetBkColor((HDC)w,th_bg); return (LRESULT)th_bgbrush; }
        break;
    case WM_GETMINMAXINFO: if(d){ ((MINMAXINFO*)l)->ptMinTrackSize=(POINT){tl_sc(d->minw),tl_sc(d->minh)}; return 0; } break;
    case WM_COMMAND:
        if(LOWORD(w)==IDCANCEL){ if(!d||!d->closing||d->closing(h))tl_close(h); return 0; }
        if(d&&d->command){ d->command(h,LOWORD(w),HIWORD(w)); return 0; }
        break;
    case WM_CLOSE: if(!d||!d->closing||d->closing(h))tl_close(h); return 0;
    }
    return DefWindowProcW(h,msg,w,l);
}

HWND tl_child(HWND parent,const wchar_t *cls,const wchar_t *text,DWORD style,int id){
    HWND c=CreateWindowExW(0,cls,text,WS_CHILD|WS_VISIBLE|style,0,0,0,0,parent,(HMENU)(INT_PTR)id,GetModuleHandleW(NULL),NULL);
    if(!c)return NULL;
    SendMessageW(c,WM_SETFONT,(WPARAM)(g_font?g_font:(HFONT)GetStockObject(DEFAULT_GUI_FONT)),TRUE);
    if(!_wcsicmp(cls,L"BUTTON")&&(style&0x0F)>=BS_CHECKBOX&&(style&0x0F)<=BS_AUTORADIOBUTTON){
        /* a themed check box draws its label in black whatever the text colour: unthemed, it follows the theme of the application */
        if(g_dark)SetWindowTheme(c,L"",L"");
    }else if(!_wcsicmp(cls,L"COMBOBOX")){ if(g_dark)SetWindowTheme(c,L"DarkMode_CFD",NULL); }
    else if(!_wcsicmp(cls,L"SysListView32")||(g_dark&&_wcsicmp(cls,L"STATIC")))set_ctl_theme(c);   /* dark buttons, fields and scroll bars */
    if(!_wcsicmp(cls,L"SysListView32")&&th_panelbrush){
        SendMessageW(c,LVM_SETBKCOLOR,0,th_bg); SendMessageW(c,LVM_SETTEXTBKCOLOR,0,th_bg); SendMessageW(c,LVM_SETTEXTCOLOR,0,th_fg);
    }
    return c;
}
void tl_mono(HWND control){ if(g_mono)SendMessageW(control,WM_SETFONT,(WPARAM)g_mono,TRUE); }     /* columns of text line up */
void tl_move(HWND parent,int id,int x,int y,int w,int h){ MoveWindow(GetDlgItem(parent,id),x,y,w<0?0:w,h<0?0:h,TRUE); }
void tl_column(HWND list,int i,const wchar_t *title,int width){
    LVCOLUMNW c; memset(&c,0,sizeof c); c.mask=LVCF_TEXT|LVCF_WIDTH; c.pszText=(wchar_t*)title; c.cx=width;
    SendMessageW(list,LVM_INSERTCOLUMNW,i,(LPARAM)&c);
}
void tl_cell(HWND list,int row,int col,const wchar_t *text){
    LVITEMW it; memset(&it,0,sizeof it); it.mask=LVIF_TEXT; it.iItem=row; it.iSubItem=col; it.pszText=(wchar_t*)text;
    SendMessageW(list,col?LVM_SETITEMW:LVM_INSERTITEMW,0,(LPARAM)&it);
}

void tl_modal(HWND frame,const ToolDlg *d){
    if(current)return;
    HINSTANCE instance=GetModuleHandleW(NULL);
    WNDCLASSW cls; memset(&cls,0,sizeof cls);
    cls.lpfnWndProc=tool_proc; cls.hInstance=instance; cls.hCursor=LoadCursorW(NULL,IDC_ARROW);
    cls.hbrBackground=(HBRUSH)(COLOR_BTNFACE+1); cls.lpszClassName=d->cls;
    if(!RegisterClassW(&cls)&&GetLastError()!=ERROR_CLASS_ALREADY_EXISTS)return;
    RECT area; if(!frame||!GetWindowRect(frame,&area))SystemParametersInfoW(SPI_GETWORKAREA,0,&area,0);
    int width=tl_sc(d->w),height=tl_sc(d->h);
    HWND h=CreateWindowExW(WS_EX_CONTROLPARENT|WS_EX_DLGMODALFRAME,d->cls,d->title,WS_POPUP|WS_CAPTION|WS_SYSMENU|WS_THICKFRAME|WS_CLIPCHILDREN,
        area.left+(area.right-area.left-width)/2,area.top+(area.bottom-area.top-height)/2,width,height,frame,NULL,instance,(void*)d);
    if(!h)return;
    { BOOL dark=g_dark!=0; DwmSetWindowAttribute(h,20,&dark,sizeof dark); }     /* title bar, as the frame */
    current=h; done=0;
    d->build(h);
    { RECT r; GetClientRect(h,&r); if(d->layout)d->layout(h,r.right,r.bottom); }
    if(frame)EnableWindow(frame,FALSE);
    ShowWindow(h,SW_SHOW);
    { HWND first=GetNextDlgTabItem(h,NULL,FALSE); if(first)SetFocus(first); }
    MSG m; int quit=0;
    while(!done){
        int got=GetMessageW(&m,NULL,0,0);
        if(got<=0){ quit=1; break; }
        if(!IsDialogMessageW(h,&m)){ TranslateMessage(&m); DispatchMessageW(&m); }
    }
    if(frame)EnableWindow(frame,TRUE);                /* before the window goes: the frame, not another application, comes to the front */
    DestroyWindow(h);
    current=NULL;
    if(quit)PostQuitMessage((int)m.wParam);
}

int tl_copy(HWND owner,const wchar_t *text){
    size_t bytes=(wcslen(text)+1)*sizeof(wchar_t); int opened=0;
    for(int i=0;i<10&&!(opened=OpenClipboard(owner));i++)Sleep(20);      /* another program may hold it for a moment */
    if(!opened)return 0;
    HGLOBAL mem=GlobalAlloc(GMEM_MOVEABLE,bytes); int ok=0;
    if(mem){
        void *p=GlobalLock(mem);
        if(p){ memcpy(p,text,bytes); GlobalUnlock(mem); EmptyClipboard(); ok=SetClipboardData(CF_UNICODETEXT,mem)!=NULL; }
        if(!ok)GlobalFree(mem);                      /* the clipboard owns it only once it took it */
    }
    CloseClipboard();
    return ok;
}
wchar_t *tl_text(HWND control){
    int n=GetWindowTextLengthW(control);
    wchar_t *t=malloc(((size_t)n+2)*sizeof(wchar_t)); if(!t)return NULL;
    t[0]=0; GetWindowTextW(control,t,n+1);
    return t;
}

void tl_cat(TlBuf *b,const wchar_t *s){
    size_t n=wcslen(s);
    if(b->failed)return;
    if(b->n+n+1>b->cap){
        size_t cap=b->cap?b->cap*2:1024; while(cap<b->n+n+1)cap*=2;
        wchar_t *p=realloc(b->p,cap*sizeof(wchar_t));
        if(!p){ b->failed=1; return; }
        b->p=p; b->cap=cap;
    }
    memcpy(b->p+b->n,s,(n+1)*sizeof(wchar_t)); b->n+=n;
}
void tl_catf(TlBuf *b,const wchar_t *format,...){
    wchar_t t[1024]; va_list a; va_start(a,format);
    int n=_vsnwprintf(t,1023,format,a); va_end(a);
    t[n<0||n>1023?1023:n]=0;
    tl_cat(b,t);
}
