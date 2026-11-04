/* C adaptation of the supplied tray_notify.cpp: NIM_ADD -> NIM_MODIFY
   with NIF_INFO -> NIN_BALLOONUSERCLICK -> NIM_DELETE on cleanup.
   The application's existing main window receives the tray callbacks. */
#define WIN32_LEAN_AND_MEAN
#ifndef UNICODE
#define UNICODE
#endif
#include "tray_notify.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define TRAY_SLOTS 32
#define MAIN_ICON_ID 1
#define NOTIFICATION_LIFETIME_MS 120000
typedef struct {
    NOTIFYICONDATAW icon;
    KpAlert alert;
    ULONGLONG created;
    int used;
} TraySlot;
struct KpTray {
    HWND window;
    UINT callback, next_id;
    NOTIFYICONDATAW main_icon;
    int main_added;
    KpTrayHooks api;
    TraySlot slots[TRAY_SLOTS];
};
static int failed(char *error,size_t cap,const char *message) {
    if(error&&cap) snprintf(error,cap,"%s",message);
    return 0;
}
static void init_icon(KpTray *t,NOTIFYICONDATAW *n,UINT id) {
    memset(n,0,sizeof(*n));n->cbSize=sizeof(*n);n->hWnd=t->window;n->uID=id;
    n->uFlags=NIF_ICON|NIF_TIP|NIF_MESSAGE|NIF_SHOWTIP;n->uCallbackMessage=t->callback;
    n->hIcon=LoadIconW(NULL,IDI_WARNING);
    swprintf(n->szTip,128,L"Keyper - HID 입력 패턴 분석");
}
static int add_icon(KpTray *t,NOTIFYICONDATAW *n) {
    if(!t->api.notify(NIM_ADD,n))return 0;
    n->uVersion=NOTIFYICON_VERSION_4;
    if(t->api.notify(NIM_SETVERSION,n))return 1;
    t->api.notify(NIM_DELETE,n);return 0;
}
static void remove_slot(KpTray *t,TraySlot *s) {
    if(!s->used)return;
    t->api.notify(NIM_DELETE,&s->icon);
    memset(s,0,sizeof(*s));
}
static UINT next_icon_id(KpTray *t) {
    UINT id;int used;
    do {
        size_t i;
        if(t->next_id>65535)t->next_id=2;
        id=t->next_id++;used=0;
        for(i=0;i<TRAY_SLOTS;++i)if(t->slots[i].used&&t->slots[i].icon.uID==id)used=1;
    }while(used);
    return id;
}
KpTray *kp_tray_create(HWND window,UINT callback,const KpTrayHooks *hooks,char *error,size_t cap) {
    KpTray *t;
    if(error&&cap)error[0]=0;
    if(!window||callback<WM_APP){failed(error,cap,"Invalid tray callback window");return NULL;}
    t=calloc(1,sizeof(*t));if(!t){failed(error,cap,"Cannot allocate tray notification state");return NULL;}
    t->window=window;t->callback=callback;t->next_id=2;
    t->api.notify=hooks&&hooks->notify?hooks->notify:Shell_NotifyIconW;
    t->api.ticks=hooks&&hooks->ticks?hooks->ticks:GetTickCount64;
    init_icon(t,&t->main_icon,MAIN_ICON_ID);
    if(!add_icon(t,&t->main_icon)){failed(error,cap,"Windows tray icon registration failed");free(t);return NULL;}
    t->main_added=1;return t;
}
int kp_tray_notify(KpTray *t,const KpAlert *alert,int demo,char *error,size_t cap) {
    TraySlot *slot=NULL;size_t i;wchar_t name[KP_NAME],stamp[64];
    __time64_t seconds;struct tm local;
    if(error&&cap)error[0]=0;
    if(!t||!alert||!t->main_added)return failed(error,cap,"Windows tray notification is unavailable");
    if(!memchr(alert->device_id,0,sizeof(alert->device_id))||!memchr(alert->device_name,0,sizeof(alert->device_name)))
        return failed(error,cap,"Invalid tray device identity");
    if(!MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,alert->device_name,-1,name,KP_NAME))
        return failed(error,cap,"Invalid UTF-8 tray device name");
    kp_tray_tick(t);
    for(i=0;i<TRAY_SLOTS;++i)if(!t->slots[i].used){slot=&t->slots[i];break;}
    if(!slot)return failed(error,cap,"Tray notification capacity reached; see activity logs");
    init_icon(t,&slot->icon,next_icon_id(t));
    if(!add_icon(t,&slot->icon))return failed(error,cap,"Windows tray notification registration failed");
    slot->used=1;slot->alert=*alert;slot->created=t->api.ticks();
    seconds=(__time64_t)alert->utc;
    if(_localtime64_s(&local,&seconds)||!wcsftime(stamp,64,L"%Y-%m-%d %H:%M:%S",&local))wcscpy(stamp,L"시각 확인 불가");
    slot->icon.uFlags=NIF_INFO|NIF_REALTIME;
    swprintf(slot->icon.szInfoTitle,64,L"Keyper · %ls",demo?L"DEMO 모의 경고":L"비정상 입력 감지");
    swprintf(slot->icon.szInfo,256,L"장치: %.80ls\n발생: %ls\n위험 점수: %.3f\n%ls",name,stamp,alert->score,
        demo?L"모의 판정입니다. 알림을 누르면 로그를 엽니다.":L"의심스러운 HID 입력 패턴입니다. 알림을 눌러 로그를 확인하세요.");
    slot->icon.dwInfoFlags=NIIF_WARNING|NIIF_RESPECT_QUIET_TIME;
    if(!t->api.notify(NIM_MODIFY,&slot->icon)) {
        remove_slot(t,slot);return failed(error,cap,"Windows tray notification request failed; activity log retained");
    }
    return 1;
}
int kp_tray_handle(KpTray *t,WPARAM wp,LPARAM lp,uint64_t *log_id) {
    UINT id=HIWORD((DWORD_PTR)lp),event=LOWORD((DWORD_PTR)lp);size_t i;
    (void)wp;
    if(log_id)*log_id=0;
    if(!t)return KP_TRAY_NONE;
    if(id==MAIN_ICON_ID) {
        return event==NIN_SELECT||event==NIN_KEYSELECT||event==WM_LBUTTONDBLCLK?KP_TRAY_OPEN_APP:KP_TRAY_NONE;
    }
    for(i=0;i<TRAY_SLOTS;++i) {
        TraySlot *s=&t->slots[i];
        if(!s->used||s->icon.uID!=id)continue;
        if(event==NIN_BALLOONUSERCLICK) {
            if(log_id)*log_id=s->alert.log_id;
            remove_slot(t,s);return KP_TRAY_OPEN_LOG;
        }
        if(event==NIN_BALLOONHIDE||event==NIN_BALLOONTIMEOUT)remove_slot(t,s);
        return KP_TRAY_NONE;
    }
    return KP_TRAY_NONE;
}
void kp_tray_sync(KpTray *t,const KpSnapshot *s) {
    size_t i,j;
    if(!t||!s)return;
    for(i=0;i<TRAY_SLOTS;++i)if(t->slots[i].used) {
        int allowed=0;
        if(s->protection==KP_ACTIVE&&s->settings.notifications) {
            for(j=0;j<s->device_count;++j) {
                const KpDeviceView *d=&s->devices[j];
                if(!strcmp(d->id,t->slots[i].alert.device_id)&&d->connected&&d->state!=KP_EXCLUDED&&d->state!=KP_ERROR) {allowed=1;break;}
            }
        }
        if(!allowed)remove_slot(t,&t->slots[i]);
    }
}
void kp_tray_tick(KpTray *t) {
    size_t i;ULONGLONG now;
    if(!t)return;
    now=t->api.ticks();
    for(i=0;i<TRAY_SLOTS;++i)if(t->slots[i].used&&now-t->slots[i].created>=NOTIFICATION_LIFETIME_MS)remove_slot(t,&t->slots[i]);
}
int kp_tray_is_ready(const KpTray *t) {return t&&t->main_added;}
int kp_tray_recreate(KpTray *t,char *error,size_t cap) {
    size_t i;
    if(!t)return failed(error,cap,"Tray state unavailable");
    /* Explorer has restarted: old icon handles and notifications are gone. */
    for(i=0;i<TRAY_SLOTS;++i)memset(&t->slots[i],0,sizeof(t->slots[i]));
    init_icon(t,&t->main_icon,MAIN_ICON_ID);t->main_added=add_icon(t,&t->main_icon);
    if(!t->main_added)return failed(error,cap,"Cannot restore tray icon after Explorer restart");
    if(error&&cap)error[0]=0;
    return 1;
}
void kp_tray_destroy(KpTray *t) {
    size_t i;if(!t)return;
    for(i=0;i<TRAY_SLOTS;++i)remove_slot(t,&t->slots[i]);
    if(t->main_added)t->api.notify(NIM_DELETE,&t->main_icon);
    free(t);
}
