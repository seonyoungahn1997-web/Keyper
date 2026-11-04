#define WIN32_LEAN_AND_MEAN
#include "tray_notify.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

typedef struct {DWORD action;NOTIFYICONDATAW icon;} Call;
static Call calls[512];static size_t count;
static ULONGLONG now=100;
static int fail_action=-1;
static BOOL WINAPI notify(DWORD action,PNOTIFYICONDATAW icon) {
    assert(count<512);calls[count].action=action;calls[count++].icon=*icon;
    return (int)action!=fail_action;
}
static ULONGLONG WINAPI ticks(void){return now;}
static LPARAM callback(UINT id,UINT event){return (LPARAM)MAKELONG(event,id);}
static KpAlert alert(uint64_t id,const char *device) {
    KpAlert a={0};a.log_id=id;a.utc=1800000000;a.score=.87;
    snprintf(a.device_id,sizeof(a.device_id),"%s",device);
    snprintf(a.device_name,sizeof(a.device_name),"Keyboard %s",device);return a;
}
int main(void) {
    KpTrayHooks hooks={notify,ticks};char error[512];uint64_t id;
    KpTray *t;KpAlert a=alert(101,"A"),b=alert(202,"B");UINT first,second,third;
    KpSnapshot snapshot={0};
    assert(!kp_tray_create(NULL,WM_APP+1,&hooks,error,sizeof(error)));
    t=kp_tray_create((HWND)(UINT_PTR)1,WM_APP+1,&hooks,error,sizeof(error));assert(t&&kp_tray_is_ready(t));
    assert(calls[0].action==NIM_ADD&&calls[0].icon.uID==1&&calls[0].icon.uCallbackMessage==WM_APP+1);
    assert(calls[1].action==NIM_SETVERSION&&calls[1].icon.uVersion==NOTIFYICON_VERSION_4);
    assert(kp_tray_notify(t,&a,0,error,sizeof(error)));first=calls[count-1].icon.uID;
    assert(calls[count-1].action==NIM_MODIFY);
    assert((calls[count-1].icon.uFlags&(NIF_INFO|NIF_REALTIME))==(NIF_INFO|NIF_REALTIME));
    assert((calls[count-1].icon.dwInfoFlags&NIIF_WARNING)!=0);
    assert(wcsstr(calls[count-1].icon.szInfo,L"0.870")&&wcsstr(calls[count-1].icon.szInfo,L"Keyboard A"));
    assert(kp_tray_notify(t,&b,1,error,sizeof(error)));second=calls[count-1].icon.uID;
    assert(first!=second&&wcsstr(calls[count-1].icon.szInfoTitle,L"DEMO"));
    /* Out-of-order clicks must open their own event, never the newest event. */
    assert(kp_tray_handle(t,0,callback(first,NIN_BALLOONUSERCLICK),&id)==KP_TRAY_OPEN_LOG&&id==101);
    assert(calls[count-1].action==NIM_DELETE&&calls[count-1].icon.uID==first);
    assert(kp_tray_handle(t,0,callback(first,NIN_BALLOONUSERCLICK),&id)==KP_TRAY_NONE);
    assert(kp_tray_handle(t,0,callback(second,NIN_BALLOONUSERCLICK),&id)==KP_TRAY_OPEN_LOG&&id==202);
    assert(kp_tray_handle(t,0,callback(1,NIN_SELECT),&id)==KP_TRAY_OPEN_APP);
    assert(kp_tray_notify(t,&a,0,error,sizeof(error)));third=calls[count-1].icon.uID;
    assert(kp_tray_handle(t,0,callback(third,NIN_BALLOONTIMEOUT),&id)==KP_TRAY_NONE);
    assert(calls[count-1].action==NIM_DELETE);
    assert(kp_tray_notify(t,&a,0,error,sizeof(error)));third=calls[count-1].icon.uID;
    now+=120000;kp_tray_tick(t);
    assert(calls[count-1].action==NIM_DELETE&&calls[count-1].icon.uID==third);
    snapshot.protection=KP_ACTIVE;snapshot.settings.notifications=1;snapshot.device_count=2;
    strcpy(snapshot.devices[0].id,"A");snapshot.devices[0].connected=1;snapshot.devices[0].state=KP_SUSPICIOUS;
    strcpy(snapshot.devices[1].id,"B");snapshot.devices[1].connected=1;snapshot.devices[1].state=KP_SUSPICIOUS;
    assert(kp_tray_notify(t,&a,0,error,sizeof(error)));first=calls[count-1].icon.uID;
    assert(kp_tray_notify(t,&b,0,error,sizeof(error)));second=calls[count-1].icon.uID;
    snapshot.devices[0].state=KP_EXCLUDED;kp_tray_sync(t,&snapshot);
    assert(calls[count-1].action==NIM_DELETE&&calls[count-1].icon.uID==first);
    assert(kp_tray_handle(t,0,callback(second,NIN_BALLOONUSERCLICK),&id)==KP_TRAY_OPEN_LOG&&id==202);
    assert(kp_tray_notify(t,&a,0,error,sizeof(error)));snapshot.settings.notifications=0;kp_tray_sync(t,&snapshot);
    assert(calls[count-1].action==NIM_DELETE);
    assert(kp_tray_notify(t,&a,0,error,sizeof(error)));snapshot.settings.notifications=1;snapshot.protection=KP_PAUSED;kp_tray_sync(t,&snapshot);
    assert(calls[count-1].action==NIM_DELETE);
    /* Failure cleans up only its icon; another alert remains clickable. */
    assert(kp_tray_notify(t,&b,0,error,sizeof(error)));second=calls[count-1].icon.uID;
    fail_action=NIM_MODIFY;assert(!kp_tray_notify(t,&a,0,error,sizeof(error))&&error[0]);
    assert(calls[count-1].action==NIM_DELETE);fail_action=-1;
    assert(kp_tray_handle(t,0,callback(second,NIN_BALLOONUSERCLICK),&id)==KP_TRAY_OPEN_LOG&&id==202);
    assert(kp_tray_notify(t,&a,0,error,sizeof(error)));first=calls[count-1].icon.uID;
    assert(kp_tray_recreate(t,error,sizeof(error))&&kp_tray_is_ready(t));
    assert(kp_tray_handle(t,0,callback(first,NIN_BALLOONUSERCLICK),&id)==KP_TRAY_NONE);
    fail_action=NIM_ADD;assert(!kp_tray_recreate(t,error,sizeof(error))&&!kp_tray_is_ready(t));
    fail_action=-1;assert(kp_tray_recreate(t,error,sizeof(error))&&kp_tray_is_ready(t));
    assert(kp_tray_notify(t,&a,0,error,sizeof(error)));kp_tray_destroy(t);
    assert(calls[count-1].action==NIM_DELETE&&calls[count-1].icon.uID==1);
    fail_action=NIM_ADD;assert(!kp_tray_create((HWND)(UINT_PTR)1,WM_APP+1,&hooks,error,sizeof(error)));
    fail_action=NIM_SETVERSION;assert(!kp_tray_create((HWND)(UINT_PTR)1,WM_APP+1,&hooks,error,sizeof(error)));
    assert(calls[count-1].action==NIM_DELETE);
    puts("tray: registration, system warning, matching log clicks, cancellation, failure and cleanup passed");
    return 0;
}
