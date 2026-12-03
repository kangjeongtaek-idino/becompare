/* What the windows of the Tools menu share (tools.c): a modal window in the look of the application,
   its controls, a growing text and the clipboard. */
#ifndef BC_TOOLS_H
#define BC_TOOLS_H
#include <windows.h>
#include <stdint.h>

typedef struct ToolDlg {
    const wchar_t *cls,*title;                       /* window class (one for each tool) and caption */
    int w,h,minw,minh;                               /* size and smallest size, at 96 dpi */
    void (*build)(HWND);                             /* makes the controls */
    void (*layout)(HWND,int w,int h);                /* places them in a client area of that size */
    void (*command)(HWND,int id,int code);           /* WM_COMMAND, other than Close (IDCANCEL) */
    int (*closing)(HWND);                            /* optional: asked before it closes; 0 keeps it open */
    int (*message)(HWND,UINT,WPARAM,LPARAM);         /* optional: WM_APP and above (from a worker thread); 1: handled */
} ToolDlg;

/* tl_modal(frame, d): shows the window over the disabled frame and returns once it is closed */
void tl_modal(HWND frame,const ToolDlg *d);
void tl_close(HWND h);
int tl_sc(int v);                                    /* a size at 96 dpi -> at the scale of the display */
HWND tl_child(HWND parent,const wchar_t *cls,const wchar_t *text,DWORD style,int id);
void tl_move(HWND parent,int id,int x,int y,int w,int h);
void tl_mono(HWND control);                         /* the fixed-width font of the application */
void tl_column(HWND list,int i,const wchar_t *title,int width);
void tl_cell(HWND list,int row,int col,const wchar_t *text);
int tl_copy(HWND owner,const wchar_t *text);         /* text -> clipboard; 1: done */
wchar_t *tl_text(HWND control);                      /* the text of a control; free() it */

typedef struct { wchar_t *p; size_t n,cap; int failed; } TlBuf;     /* a text that grows; p is 0-terminated */
void tl_cat(TlBuf *b,const wchar_t *s);
void tl_catf(TlBuf *b,const wchar_t *format,...);

int msgbox(HWND,const wchar_t*,uint64_t);            /* util.asm */
#endif
