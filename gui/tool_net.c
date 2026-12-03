/* Tools > network information: the name of the computer and, for each network adapter, its state,
   addresses, gateways and DNS servers, as a text that can be copied.

   Everything comes from this computer (GetAdaptersAddresses): nothing is sent anywhere, so the address
   the internet sees (behind a router) is not part of it. */
#define UNICODE
#define _UNICODE
#define _WIN32_WINNT 0x0600
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include "tools.h"

/* the address as text: an IPv6 address of the link carries its zone ("%12") */
static void address(const SOCKET_ADDRESS *a,wchar_t *out){            /* out: wchar[80] */
    out[0]=0;
    if(!a->lpSockaddr)return;
    if(a->lpSockaddr->sa_family==AF_INET)InetNtopW(AF_INET,&((struct sockaddr_in*)a->lpSockaddr)->sin_addr,out,64);
    else if(a->lpSockaddr->sa_family==AF_INET6){
        struct sockaddr_in6 *s=(struct sockaddr_in6*)a->lpSockaddr;
        InetNtopW(AF_INET6,&s->sin6_addr,out,64);
        if(s->sin6_scope_id){ wchar_t z[16]; swprintf(z,16,L"%%%lu",(unsigned long)s->sin6_scope_id); wcscat(out,z); }
    }
}
static const wchar_t *type_name(DWORD type,wchar_t *other){
    switch(type){
    case IF_TYPE_ETHERNET_CSMACD: return L"이더넷";
    case IF_TYPE_IEEE80211: return L"Wi-Fi";
    case IF_TYPE_SOFTWARE_LOOPBACK: return L"루프백";
    case IF_TYPE_TUNNEL: return L"터널";
    case IF_TYPE_PPP: return L"PPP";
    }
    swprintf(other,24,L"기타(%lu)",(unsigned long)type);
    return other;
}
static void speed(TlBuf *b,ULONG64 bps){
    if(!bps||bps==~(ULONG64)0)return;
    if(bps>=1000000000ull)tl_catf(b,L"    속도: %.4g Gbps\r\n",bps/1e9);
    else if(bps>=1000000ull)tl_catf(b,L"    속도: %.4g Mbps\r\n",bps/1e6);
    else tl_catf(b,L"    속도: %.4g Kbps\r\n",bps/1e3);
}
/* tn_text(all) -> the information as text (lines end in CR LF); free() it. all: also the adapters that
   are not connected and the loopback adapter. */
wchar_t *tn_text(int all){
    TlBuf b={0}; wchar_t name[600]; DWORD n=600; ULONG size=16384; IP_ADAPTER_ADDRESSES *list=NULL; DWORD e=ERROR_BUFFER_OVERFLOW; int shown=0;
    if(GetComputerNameW(name,&n))tl_catf(&b,L"컴퓨터 이름: %ls\r\n",name);
    n=600;
    if(GetComputerNameExW(ComputerNameDnsFullyQualified,name,&n)&&name[0])tl_catf(&b,L"DNS 이름: %ls\r\n",name);
    for(int i=0;i<6&&e==ERROR_BUFFER_OVERFLOW;i++){
        free(list);
        if(!(list=malloc(size)))break;
        e=GetAdaptersAddresses(AF_UNSPEC,GAA_FLAG_INCLUDE_PREFIX|GAA_FLAG_INCLUDE_GATEWAYS|GAA_FLAG_SKIP_ANYCAST|GAA_FLAG_SKIP_MULTICAST,NULL,list,&size);
    }
    if(!list||e!=NO_ERROR){
        free(list);
        tl_catf(&b,L"\r\n어댑터 정보를 읽지 못했습니다. (오류 %lu)\r\n",(unsigned long)e);
        return b.p;
    }
    for(IP_ADAPTER_ADDRESSES *a=list;a;a=a->Next){
        wchar_t t[80],other[24]; int first;
        if(!all&&(a->OperStatus!=IfOperStatusUp||a->IfType==IF_TYPE_SOFTWARE_LOOPBACK))continue;
        shown++;
        tl_catf(&b,L"\r\n[%ls]\r\n",a->FriendlyName?a->FriendlyName:L"");
        if(a->Description&&a->Description[0])tl_catf(&b,L"    장치: %ls\r\n",a->Description);
        tl_catf(&b,L"    종류: %ls\r\n",type_name(a->IfType,other));
        tl_catf(&b,L"    상태: %ls\r\n",a->OperStatus==IfOperStatusUp?L"연결됨":a->OperStatus==IfOperStatusDown?L"연결 끊김":L"사용할 수 없음");
        if(a->PhysicalAddressLength){
            tl_cat(&b,L"    MAC: ");
            for(DWORD i=0;i<a->PhysicalAddressLength&&i<MAX_ADAPTER_ADDRESS_LENGTH;i++)tl_catf(&b,i?L"-%02X":L"%02X",a->PhysicalAddress[i]);
            tl_cat(&b,L"\r\n");
        }
        if(a->OperStatus==IfOperStatusUp)speed(&b,a->TransmitLinkSpeed);
        if(a->Mtu&&a->Mtu!=0xFFFFFFFF)tl_catf(&b,L"    MTU: %lu\r\n",(unsigned long)a->Mtu);
        if(a->IfType!=IF_TYPE_SOFTWARE_LOOPBACK){
            address(&a->Dhcpv4Server,t);
            if(a->Dhcpv4Enabled&&t[0])tl_catf(&b,L"    DHCP: 사용 (서버 %ls)\r\n",t);
            else tl_catf(&b,L"    DHCP: %ls\r\n",a->Dhcpv4Enabled?L"사용":L"사용 안 함");
        }
        for(IP_ADAPTER_UNICAST_ADDRESS *u=a->FirstUnicastAddress;u;u=u->Next){
            address(&u->Address,t);
            if(!t[0])continue;
            if(u->Address.lpSockaddr->sa_family==AF_INET){
                unsigned len=u->OnLinkPrefixLength>32?32:u->OnLinkPrefixLength; uint32_t mask=len?0xFFFFFFFFu<<(32-len):0;
                tl_catf(&b,L"    IPv4: %ls/%u (서브넷 마스크 %u.%u.%u.%u)\r\n",t,len,mask>>24,(mask>>16)&255,(mask>>8)&255,mask&255);
            }else tl_catf(&b,L"    IPv6: %ls/%u\r\n",t,(unsigned)u->OnLinkPrefixLength);
        }
        first=1;
        for(IP_ADAPTER_GATEWAY_ADDRESS *g=a->FirstGatewayAddress;g;g=g->Next){
            address(&g->Address,t);
            if(!t[0])continue;
            tl_catf(&b,first?L"    게이트웨이: %ls":L", %ls",t); first=0;
        }
        if(!first)tl_cat(&b,L"\r\n");
        first=1;
        for(IP_ADAPTER_DNS_SERVER_ADDRESS *d=a->FirstDnsServerAddress;d;d=d->Next){
            address(&d->Address,t);
            if(!t[0])continue;
            tl_catf(&b,first?L"    DNS 서버: %ls":L", %ls",t); first=0;
        }
        if(!first)tl_cat(&b,L"\r\n");
        if(a->DnsSuffix&&a->DnsSuffix[0])tl_catf(&b,L"    DNS 접미사: %ls\r\n",a->DnsSuffix);
    }
    free(list);
    if(!shown)tl_cat(&b,all?L"\r\n네트워크 어댑터가 없습니다.\r\n":L"\r\n연결된 네트워크 어댑터가 없습니다.\r\n");
    return b.p;
}

/* ---------------------------------------------------------------- the window */
enum {N_REFRESH=1,N_ALL=100,N_TEXT=101,N_COPY=102};

static void fill(HWND h){
    wchar_t *t=tn_text(IsDlgButtonChecked(h,N_ALL)==BST_CHECKED);
    SetDlgItemTextW(h,N_TEXT,t?t:L"정보를 읽지 못했습니다.");
    free(t);
}
static void build(HWND h){
    tl_child(h,L"BUTTON",L"연결되지 않은 어댑터와 루프백도 표시",WS_TABSTOP|BS_AUTOCHECKBOX,N_ALL);
    HWND text=tl_child(h,L"EDIT",L"",WS_TABSTOP|WS_BORDER|WS_VSCROLL|ES_MULTILINE|ES_AUTOVSCROLL|ES_READONLY|ES_NOHIDESEL,N_TEXT);
    SendMessageW(text,EM_SETLIMITTEXT,0,0);
    tl_child(h,L"BUTTON",L"새로 고침",WS_TABSTOP|BS_DEFPUSHBUTTON,N_REFRESH);
    tl_child(h,L"BUTTON",L"복사",WS_TABSTOP|BS_PUSHBUTTON,N_COPY);
    tl_child(h,L"BUTTON",L"닫기",WS_TABSTOP|BS_PUSHBUTTON,IDCANCEL);
    fill(h);
}
static void layout(HWND h,int w,int ht){
    int m=tl_sc(14),row=tl_sc(26),bh=tl_sc(30),bw=tl_sc(92),gap=tl_sc(8),by=ht-m-bh,top=m+row+tl_sc(8);
    tl_move(h,N_ALL,m,m,w-2*m,row);
    tl_move(h,N_TEXT,m,top,w-2*m,by-top-tl_sc(12));
    tl_move(h,N_REFRESH,m,by,bw,bh);
    tl_move(h,N_COPY,w-m-2*bw-gap,by,bw,bh);
    tl_move(h,IDCANCEL,w-m-bw,by,bw,bh);
}
static void command(HWND h,int id,int code){
    if(id==N_REFRESH||(id==N_ALL&&code==BN_CLICKED))fill(h);
    else if(id==N_COPY&&code==BN_CLICKED){
        wchar_t *t=tl_text(GetDlgItem(h,N_TEXT));
        if(t&&*t&&!tl_copy(h,t))msgbox(h,L"클립보드에 복사하지 못했습니다.",MB_OK|MB_ICONWARNING);
        free(t);
    }
}
/* tool_net_show(frame): Tools > network information */
void tool_net_show(HWND frame){
    static const ToolDlg d={L"BCToolNet",L"네트워크 정보",640,520,420,280,build,layout,command,NULL,NULL};
    tl_modal(frame,&d);
}
