#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "keyper.h"
#include "keyper_store.h"

static KpSnapshot snap;
static KpInputEvent events[2];
static void wait_app(KpApp *app) { assert(kp_app_wait_idle(app,10000)); kp_app_snapshot(app,&snap); }
static void send_n(KpApp *app, int device, unsigned n, uint64_t delta) {
    unsigned i;for(i=0;i<n;++i) {
        KpInputEvent *e=&events[device];++e->sequence_no;e->timestamp_us+=delta;
        e->key_action=(uint8_t)(e->sequence_no%2);assert(kp_app_submit(app,e));
    }
}
static void init_events(void) {
    int i;memset(events,0,sizeof(events));
    for(i=0;i<2;++i) {
        events[i].schema_version=1;events[i].session_id=1;events[i].key_code=30;
        snprintf(events[i].device_id,sizeof(events[i].device_id),"keyboard-%d",i);
    }
}
int main(void) {
    KpOptions o={L"build/test-core.db",KP_AI_DEMO,NULL,NULL};
    KpApp *a;char error[512];KpAlert alert;KpLogPage page;
    KpLogFilter filter={0};uint64_t before, anomaly;unsigned i;
    DeleteFileW(o.database_path);init_events();
    a=kp_app_create(&o,error,sizeof(error));assert(a);wait_app(a);
    assert(snap.protection==KP_PROTECTION_ERROR);
    assert(kp_app_connect(a,"keyboard-0","path:keyboard-0","Fast test keyboard"));
    assert(kp_app_connect(a,"keyboard-1","path:keyboard-1","Slow test keyboard"));
    kp_app_set_input_ready(a,1);wait_app(a);assert(snap.protection==KP_ACTIVE);
    for(i=0;i<32;++i) {send_n(a,0,1,2000);send_n(a,1,1,300000);}
    wait_app(a);assert(snap.completed_windows==2 && snap.suspicious_events==1);
    assert(snap.devices[0].state==KP_SUSPICIOUS && snap.devices[1].state==KP_NORMAL);
    assert(kp_app_pop_alert(a,&alert) && !strcmp(alert.device_id,"keyboard-0"));
    assert(!kp_app_pop_alert(a,&alert));
    send_n(a,0,16,2000);wait_app(a);assert(snap.completed_windows==3 && snap.suspicious_events==1);
    assert(!kp_app_pop_alert(a,&alert));
    filter.kind=KP_LOG_SUSPICIOUS;filter.limit=50;
    assert(kp_app_query_logs(a,&filter,&page,error,sizeof(error)));
    assert(page.total==1 && page.rows[0].window_count==2);

    /* Equality/threshold handling is additionally covered by fake-AI races. */
    snap.settings.notifications=0;assert(kp_app_set_settings(a,&snap.settings));wait_app(a);
    assert(!snap.settings.notifications);
    assert(kp_app_allow(a,"keyboard-0",1));wait_app(a);
    before=snap.completed_windows;send_n(a,0,32,2000);wait_app(a);
    assert(snap.completed_windows==before && snap.devices[0].state==KP_EXCLUDED);
    send_n(a,1,16,300000);wait_app(a);assert(snap.completed_windows==before+1);
    assert(kp_app_remove_allowed(a,"path:keyboard-0"));wait_app(a);
    send_n(a,0,32,2000);wait_app(a);assert(snap.completed_windows==before+2);
    assert(!kp_app_pop_alert(a,&alert));

    assert(kp_app_pause(a));wait_app(a);before=snap.completed_windows;
    send_n(a,0,64,2000);wait_app(a);assert(snap.completed_windows==before && snap.protection==KP_PAUSED);
    assert(kp_app_resume(a));wait_app(a);send_n(a,0,31,2000);wait_app(a);
    assert(snap.completed_windows==before && snap.devices[0].state==KP_WAITING);
    send_n(a,0,1,2000);wait_app(a);assert(snap.completed_windows==before+1);

    /* Sequence loss only invalidates its device. */
    ++events[0].sequence_no;send_n(a,0,1,2000);wait_app(a);
    assert(snap.devices[0].state==KP_ERROR);
    send_n(a,1,32,300000);wait_app(a);assert(snap.devices[1].state==KP_NORMAL);
    send_n(a,0,32,2000);wait_app(a);assert(snap.devices[0].state==KP_SUSPICIOUS);
    before=snap.completed_windows;anomaly=snap.suspicious_events;
    assert(kp_app_delete_logs(a));wait_app(a);
    filter.kind=KP_LOG_ALL;
    assert(kp_app_query_logs(a,&filter,&page,error,sizeof(error)) && page.total==0);
    assert(snap.completed_windows==before && snap.suspicious_events==anomaly);
    send_n(a,0,32,2000);wait_app(a);
    assert(snap.completed_windows==before+1 && snap.suspicious_events==anomaly);
    assert(!kp_app_pop_alert(a,&alert));
    assert(kp_app_query_logs(a,&filter,&page,error,sizeof(error)) && page.total==1);
    assert(page.rows[0].kind==KP_LOG_SUSPICIOUS && page.rows[0].window_count==1);

    assert(kp_app_allow(a,"keyboard-0",1));wait_app(a);kp_app_destroy(a);
    a=kp_app_create(&o,error,sizeof(error));assert(a);
    assert(kp_app_connect(a,"keyboard-0","path:keyboard-0","Fast test keyboard"));
    kp_app_set_input_ready(a,1);wait_app(a);
    assert(snap.completed_windows==0 && snap.suspicious_events==0 && !snap.settings.notifications);
    assert(snap.settings.allowed_count==1 && snap.devices[0].state==KP_EXCLUDED);
    kp_app_destroy(a);DeleteFileW(o.database_path);

    o.mode=KP_AI_UNAVAILABLE;o.database_path=L"build/test-no-model.db";
    DeleteFileW(o.database_path);a=kp_app_create(&o,error,sizeof(error));assert(a);
    kp_app_set_input_ready(a,1);wait_app(a);assert(snap.protection==KP_PROTECTION_ERROR);
    assert(kp_app_connect(a,"keyboard-0","path:keyboard-0","Test keyboard"));
    send_n(a,0,64,2000);wait_app(a);assert(!snap.completed_windows && snap.devices[0].state==KP_ERROR);
    kp_app_destroy(a);DeleteFileW(o.database_path);
    /* Public settings/count API and automatic pruning all use hours. */
    { const int hours[]={5,24,72};KpStore *store;KpLog old,recent,found;KpSettings settings;
      for(size_t j=0;j<3;++j) {
        int64_t now=(int64_t)time(NULL),cutoff=now-(int64_t)hours[j]*3600;
        o.database_path=L"build/test-retention.db";DeleteFileW(o.database_path);
        a=kp_app_create(&o,error,sizeof(error));assert(a);wait_app(a);assert(snap.settings.retention_hours==24);
        store=kp_store_open(o.database_path,error,sizeof(error));assert(store);
        memset(&old,0,sizeof(old));old.kind=KP_LOG_NORMAL;old.first_utc=old.last_utc=cutoff-120;
        strcpy(old.summary,"Expired input summary");assert(kp_store_put_log(store,&old,error,sizeof(error)));
        recent=old;recent.id=0;recent.first_utc=recent.last_utc=cutoff+120;
        assert(kp_store_put_log(store,&recent,error,sizeof(error)));
        assert(kp_app_count_expired(a,hours[j],&before,error,sizeof(error))&&before==1);
        assert(!kp_app_count_expired(a,7,&before,error,sizeof(error)));
        settings=snap.settings;settings.retention_hours=7;assert(!kp_app_set_settings(a,&settings));
        settings.retention_hours=hours[j];assert(kp_app_set_settings(a,&settings));wait_app(a);
        assert(snap.settings.retention_hours==hours[j]);
        assert(!kp_store_get_log(store,old.id,&found,error,sizeof(error)));
        assert(kp_store_get_log(store,recent.id,&found,error,sizeof(error)));
        kp_store_close(store);kp_app_destroy(a);DeleteFileW(o.database_path);
      }
    }
    puts("Core integration tests passed (devices, pause, exclusion, logs, deletion, missing model, hourly retention).");
    return 0;
}
