#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <math.h>
#include "keyper.h"
#include "keyper_ai.h"
#include "keyper_store.h"

#define QUEUE_CAP 2048
#define RETRY_CAP 64
#define ALERT_CAP 32
typedef enum { W_INPUT, W_CONNECT, W_DISCONNECT, W_PAUSE, W_RESUME,
    W_READY, W_SETTINGS, W_ALLOW, W_REMOVE_ALLOW, W_DELETE } WorkKind;
typedef struct {
    WorkKind kind;
    KpInputEvent event;
    uint64_t epoch, device_epoch;
    int flag;
    char text[KP_ID];
    KpSettings *settings;
} Work;
typedef struct {
    KpDeviceView view;
    KpInputEvent events[KP_MAX_WINDOW];
    size_t count;
    uint64_t epoch, session, sequence, timestamp, buffer_epoch, buffer_device_epoch;
    int has_previous, blocked, overflow, pending_reset;
    int suspicious_active;
    KpLog normal, suspicious;
    ULONGLONG normal_tick, alert_tick;
} Device;
struct KpApp {
    CRITICAL_SECTION lock;
    HANDLE wake, thread;
    int quitting, busy, user_paused;
    uint64_t epoch, control_epoch;
    Work *queue;
    size_t head, count;
    Device *devices;
    KpSnapshot snapshot;
    KpAi *ai;
    KpAiContract contract;
    KpStore *store;
    KpLog retry[RETRY_CAP];
    size_t retry_count;
    KpAlert alerts[ALERT_CAP];
    size_t alert_count;
    ULONGLONG prune_tick, retry_tick;
    wchar_t autorun_command[2048];
};

static void copy_text(char *dst, size_t cap, const char *src) {
    if (cap) snprintf(dst, cap, "%s", src ? src : "");
}
static int valid_string(const char *s, size_t cap, int nonempty) {
    return s && memchr(s, 0, cap) && (!nonempty || *s);
}
static int64_t utc_now(void) { return (int64_t)time(NULL); }
static Device *find_device(KpApp *a, const char *id) {
    size_t i;
    for (i=0; i<a->snapshot.device_count; ++i)
        if (!strcmp(a->devices[i].view.id,id)) return &a->devices[i];
    return NULL;
}
static int is_allowed(KpApp *a, const char *stable) {
    size_t i;
    if (!stable[0]) return 0;
    for (i=0;i<a->snapshot.settings.allowed_count;++i)
        if (!strcmp(a->snapshot.settings.allowed[i].stable_id,stable)) return 1;
    return 0;
}
static int enqueue(KpApp *a, const Work *w) {
    if (a->quitting || a->count==QUEUE_CAP) return 0;
    a->queue[(a->head+a->count)%QUEUE_CAP]=*w;
    ++a->count;
    SetEvent(a->wake);
    return 1;
}
static void command_status(KpApp *a, const char *message) {
    ++a->snapshot.command_serial;
    copy_text(a->snapshot.command_status,sizeof(a->snapshot.command_status),message);
}
static void storage_error(KpApp *a, const char *message) {
    copy_text(a->snapshot.error,sizeof(a->snapshot.error),message);
}

/* The worker is the only writer to SQLite. It releases the state lock during
   disk IO so stop/exclude and UI snapshots never wait for a disk operation. */
static int write_log(KpApp *a, KpLog *log) {
    char error[KP_TEXT]="Storage is unavailable";
    int ok;
    LeaveCriticalSection(&a->lock);
    ok=a->store && kp_store_put_log(a->store,log,error,sizeof(error));
    EnterCriticalSection(&a->lock);
    if (!ok) storage_error(a,error);
    return ok;
}
static int same_log(const KpLog *x, const KpLog *y) {
    if(x->id && y->id) return x->id==y->id;
    return x->kind<=KP_LOG_SUSPICIOUS && y->kind==x->kind &&
        x->window_id==y->window_id && !strcmp(x->device_id,y->device_id);
}
static void persist(KpApp *a, KpLog *log) {
    size_t i;
    if (write_log(a,log)) {
        for(i=0;i<a->retry_count;) {
            if(same_log(&a->retry[i],log)) { --a->retry_count;
                memmove(a->retry+i,a->retry+i+1,(a->retry_count-i)*sizeof(*a->retry)); }
            else ++i;
        }
        return;
    }
    for (i=0;i<a->retry_count;++i)
        if (same_log(&a->retry[i],log)) { a->retry[i]=*log; return; }
    if (a->retry_count<RETRY_CAP) a->retry[a->retry_count++]=*log;
    else ++a->snapshot.lost_logs;
}
static void system_log(KpApp *a, KpLogKind kind, const Device *d, const char *message) {
    KpLog log={0};
    log.kind=kind; log.first_utc=log.last_utc=utc_now(); log.window_count=1;
    log.sensitivity=a->snapshot.settings.sensitivity;
    if(d) { copy_text(log.device_id,sizeof(log.device_id),d->view.id);
        copy_text(log.device_name,sizeof(log.device_name),d->view.name); }
    copy_text(log.summary,sizeof(log.summary),message);
    persist(a,&log);
}
static void reset_input(Device *d) {
    SecureZeroMemory(d->events,sizeof(d->events));
    d->count=0; d->has_previous=0;
}
static void flush_normal(KpApp *a, Device *d) {
    if (d->normal.window_count) { persist(a,&d->normal); memset(&d->normal,0,sizeof(d->normal)); }
}
static void end_suspicious(KpApp *a, Device *d) {
    if (d->suspicious_active && d->suspicious.window_count) {
        d->suspicious.active=0;
        persist(a,&d->suspicious);
    }
    d->suspicious_active=0;
    memset(&d->suspicious,0,sizeof(d->suspicious));
}
static void clear_device(KpApp *a, Device *d) {
    reset_input(d); flush_normal(a,d); end_suspicious(a,d);
    d->buffer_epoch=a->epoch; d->buffer_device_epoch=d->epoch;
}
static KpDeviceState base_state(KpApp *a, Device *d) {
    if (is_allowed(a,d->view.stable_id)) return KP_EXCLUDED;
    if (a->user_paused) return KP_STOPPED;
    if (!a->ai || !a->snapshot.input_ready) return KP_ERROR;
    return KP_WAITING;
}
static void refresh_protection(KpApp *a) {
    a->snapshot.protection=a->user_paused?KP_PAUSED:
        (a->ai && a->snapshot.input_ready?KP_ACTIVE:KP_PROTECTION_ERROR);
}
static void make_analysis_log(KpApp *a, Device *d, KpLog *log,
        const KpInputEvent *events, double score, KpSensitivity sensitivity,
        double threshold, uint64_t window_id, KpLogKind kind) {
    memset(log,0,sizeof(*log));
    log->kind=kind; log->window_id=window_id;
    log->start_us=events[0].timestamp_us;
    log->end_us=events[a->contract.window_size-1].timestamp_us;
    log->first_utc=log->last_utc=utc_now(); log->window_count=1;
    log->peak_score=score; log->sensitivity=sensitivity; log->threshold=threshold;
    copy_text(log->device_id,sizeof(log->device_id),d->view.id);
    copy_text(log->device_name,sizeof(log->device_name),d->view.name);
    copy_text(log->model_version,sizeof(log->model_version),a->contract.model_version);
    copy_text(log->preprocess_version,sizeof(log->preprocess_version),a->contract.preprocess_version);
    copy_text(log->summary,sizeof(log->summary),kind==KP_LOG_NORMAL?"Normal analysis summary":"Suspicious input pattern");
}
static void input_error(KpApp *a, Device *d, const char *message) {
    clear_device(a,d); d->view.state=KP_ERROR;
    copy_text(d->view.error,sizeof(d->view.error),message);
    system_log(a,KP_LOG_ERROR,d,message);
}
static void analyze(KpApp *a, Device *d) {
    KpInputEvent events[KP_MAX_WINDOW];
    uint64_t epoch=a->epoch, de=d->epoch;
    KpSensitivity sensitivity=a->snapshot.settings.sensitivity;
    double threshold=a->contract.thresholds[sensitivity], score=0;
    char error[KP_TEXT]="";
    int ok, suspicious;
    ULONGLONG now;
    memcpy(events,d->events,a->contract.window_size*sizeof(*events));
    LeaveCriticalSection(&a->lock);
    ok=kp_ai_predict(a->ai,events,a->contract.window_size,&score,error,sizeof(error));
    EnterCriticalSection(&a->lock);
    if (epoch!=a->epoch || de!=d->epoch || d->blocked || !d->view.connected ||
        a->snapshot.protection!=KP_ACTIVE || is_allowed(a,d->view.stable_id)) {
        SecureZeroMemory(events,sizeof(events)); return;
    }
    if(!ok || !isfinite(score) || score<0 || score>1) {
        input_error(a,d,ok?"Invalid AI score":error);
        SecureZeroMemory(events,sizeof(events)); return;
    }
    d->view.error[0]=0;
    d->view.has_score=1; d->view.score=score;
    d->view.last_analysis_utc=utc_now();
    a->snapshot.last_analysis_utc=d->view.last_analysis_utc;
    ++a->snapshot.completed_windows;
    suspicious=score>=threshold;
    d->view.state=suspicious?KP_SUSPICIOUS:KP_NORMAL;
    now=GetTickCount64();
    if(suspicious) {
        int fresh=!d->suspicious_active;
        flush_normal(a,d);
        if(epoch!=a->epoch || de!=d->epoch || d->blocked || a->snapshot.protection!=KP_ACTIVE) {
            SecureZeroMemory(events,sizeof(events)); return;
        }
        if(fresh) {
            ++a->snapshot.suspicious_events;
            d->suspicious_active=1;
        }
        if(d->suspicious.window_count && (d->suspicious.sensitivity!=sensitivity ||
                d->suspicious.threshold!=threshold)) {
            d->suspicious.active=0;
            persist(a,&d->suspicious);
            memset(&d->suspicious,0,sizeof(d->suspicious));
        }
        if(!d->suspicious.window_count)
            make_analysis_log(a,d,&d->suspicious,events,score,sensitivity,threshold,
                a->snapshot.completed_windows,KP_LOG_SUSPICIOUS);
        else { ++d->suspicious.window_count; d->suspicious.last_utc=utc_now();
            d->suspicious.end_us=events[a->contract.window_size-1].timestamp_us;
            if(score>d->suspicious.peak_score) d->suspicious.peak_score=score; }
        d->suspicious.active=1;
        persist(a,&d->suspicious);
        if(fresh && a->snapshot.settings.notifications &&
           (!d->alert_tick || now-d->alert_tick>=30000) &&
           epoch==a->epoch && de==d->epoch && !d->blocked &&
           a->snapshot.protection==KP_ACTIVE) {
            d->alert_tick=now?now:1;
            if(a->alert_count<ALERT_CAP) {
                KpAlert *al=&a->alerts[a->alert_count++];
                al->log_id=d->suspicious.id; al->utc=utc_now(); al->score=score;
                copy_text(al->device_id,sizeof(al->device_id),d->view.id);
                copy_text(al->device_name,sizeof(al->device_name),d->view.name);
            }
        }
    } else {
        end_suspicious(a,d);
        if(d->normal.window_count && (d->normal.sensitivity!=sensitivity || d->normal.threshold!=threshold))
            flush_normal(a,d);
        if(!d->normal.window_count) {
            make_analysis_log(a,d,&d->normal,events,score,sensitivity,threshold,
                a->snapshot.completed_windows,KP_LOG_NORMAL);
            d->normal_tick=now;
        } else { ++d->normal.window_count; d->normal.last_utc=utc_now();
            d->normal.end_us=events[a->contract.window_size-1].timestamp_us;
            if(score>d->normal.peak_score) d->normal.peak_score=score; }
        if(now-d->normal_tick>=30000) flush_normal(a,d);
    }
    SecureZeroMemory(events,sizeof(events));
}
static void process_input(KpApp *a, const Work *w) {
    const KpInputEvent *e=&w->event;
    Device *d=find_device(a,e->device_id);
    size_t remain;
    if (!d || w->epoch!=a->epoch || w->device_epoch!=d->epoch ||
        !d->view.connected || d->blocked || a->snapshot.protection!=KP_ACTIVE ||
        is_allowed(a,d->view.stable_id)) return;
    if(d->buffer_epoch!=a->epoch || d->buffer_device_epoch!=d->epoch) clear_device(a,d);
    if(e->schema_version!=1 || !e->session_id || !e->sequence_no || e->key_action>1) {
        input_error(a,d,"Invalid input schema, session, sequence or action"); return;
    }
    if(d->has_previous && d->session!=e->session_id) clear_device(a,d);
    if(d->has_previous && (d->sequence==UINT64_MAX || e->sequence_no!=d->sequence+1 || e->timestamp_us<d->timestamp)) {
        input_error(a,d,"Input sequence gap, duplicate or reversed timestamp; window discarded"); return;
    }
    if(d->has_previous && e->timestamp_us-d->timestamp>a->contract.max_gap_us) {
        clear_device(a,d); d->view.state=KP_WAITING;
    }
    d->session=e->session_id; d->sequence=e->sequence_no; d->timestamp=e->timestamp_us;
    d->has_previous=1;
    d->events[d->count++]=*e;
    if(d->count<a->contract.window_size) { d->view.state=KP_WAITING; return; }
    analyze(a,d);
    /* A concurrent stop/exclusion can invalidate inference without touching
       this worker-owned window. Commands below clear it before new input. */
    if(d->count>=a->contract.window_size) {
        remain=d->count-a->contract.stride;
        memmove(d->events,d->events+a->contract.stride,remain*sizeof(*d->events));
        SecureZeroMemory(d->events+remain,(d->count-remain)*sizeof(*d->events));
        d->count=remain;
    }
}

static const wchar_t RUN_KEY[]=L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
static int read_autorun(KpApp *a) {
    HKEY key; wchar_t value[2048]; DWORD bytes=sizeof(value),type=0;
    LONG result=RegOpenKeyExW(HKEY_CURRENT_USER,RUN_KEY,0,KEY_QUERY_VALUE,&key);
    if(result!=ERROR_SUCCESS) return 0;
    result=RegQueryValueExW(key,L"Keyper",NULL,&type,(BYTE*)value,&bytes);
    RegCloseKey(key);
    if(result!=ERROR_SUCCESS || type!=REG_SZ || bytes<sizeof(wchar_t) || bytes>sizeof(value)) return 0;
    value[2047]=0;
    return !wcscmp(value,a->autorun_command);
}
static int set_autorun(KpApp *a,int enabled,char *error,size_t cap) {
    HKEY key; LONG result;
    if(enabled && wcslen(a->autorun_command)>259) {
        copy_text(error,cap,"Auto-start command exceeds Windows Run limit (259 characters)"); return 0;
    }
    result=RegCreateKeyExW(HKEY_CURRENT_USER,RUN_KEY,0,NULL,0,KEY_SET_VALUE,NULL,&key,NULL);
    if(result==ERROR_SUCCESS) {
        result=enabled?RegSetValueExW(key,L"Keyper",0,REG_SZ,(const BYTE*)a->autorun_command,
          (DWORD)((wcslen(a->autorun_command)+1)*sizeof(wchar_t))):RegDeleteValueW(key,L"Keyper");
        if(!enabled && result==ERROR_FILE_NOT_FOUND) result=ERROR_SUCCESS;
        RegCloseKey(key);
    }
    if(result!=ERROR_SUCCESS || read_autorun(a)!=enabled) {
        snprintf(error,cap,"Windows auto-start change failed (%ld)",(long)result); return 0;
    }
    return 1;
}
static int save_settings(KpApp *a,const KpSettings *s) {
    char error[KP_TEXT]="Storage unavailable; settings unchanged";
    int ok, old_autostart=a->snapshot.settings.autostart, rollback_ok=1;
    if(!a->store) { storage_error(a,error); command_status(a,error); return 0; }
    LeaveCriticalSection(&a->lock);
    ok=old_autostart==s->autostart || set_autorun(a,s->autostart,error,sizeof(error));
    if(ok) {
        ok=kp_store_save_settings(a->store,s,error,sizeof(error));
        if(!ok && old_autostart!=s->autostart) {
            char rollback[KP_TEXT];
            rollback_ok=set_autorun(a,old_autostart,rollback,sizeof(rollback));
        }
    }
    EnterCriticalSection(&a->lock);
    if(!ok) {
        a->snapshot.settings.autostart=read_autorun(a);
        if(!rollback_ok) copy_text(error,sizeof(error),"Settings save and auto-start rollback failed; actual Windows state shown");
        storage_error(a,error); command_status(a,error); return 0;
    }
    a->snapshot.settings=*s;
    command_status(a,"Settings saved");
    return 1;
}
static void prune(KpApp *a) {
    char error[KP_TEXT]="Storage unavailable";
    int64_t cutoff=utc_now()-(int64_t)a->snapshot.settings.retention_hours*3600;
    int ok; size_t i;
    for(i=0;i<a->retry_count;) {
        if(a->retry[i].last_utc<cutoff) { --a->retry_count;
            memmove(a->retry+i,a->retry+i+1,(a->retry_count-i)*sizeof(*a->retry)); }
        else ++i;
    }
    for(i=0;i<a->snapshot.device_count;++i) {
        Device *d=&a->devices[i];
        if(d->normal.window_count && d->normal.last_utc<cutoff) memset(&d->normal,0,sizeof(d->normal));
        if(d->suspicious.window_count && d->suspicious.last_utc<cutoff) memset(&d->suspicious,0,sizeof(d->suspicious));
    }
    LeaveCriticalSection(&a->lock);
    ok=a->store && kp_store_prune(a->store,cutoff,error,sizeof(error));
    EnterCriticalSection(&a->lock);
    if(!ok) storage_error(a,error);
    a->prune_tick=GetTickCount64();
}
static void allow_change(KpApp *a, const Work *w) {
    KpSettings s=a->snapshot.settings;
    Device *d=find_device(a,w->text);
    const char *stable=w->kind==W_REMOVE_ALLOW?w->text:w->event.device_id;
    size_t i,j; int add=w->kind==W_ALLOW && w->flag;
    if(w->kind==W_ALLOW && (!d || strcmp(d->view.stable_id,stable))) {
        if(d)d->blocked=0;
        command_status(a,"Device identity changed; allowed-list request cancelled"); return;
    }
    if(!stable[0]) { if(d)d->blocked=0; command_status(a,"Device has no reliable persistent identity"); return; }
    for(i=0;i<s.allowed_count;++i) if(!strcmp(s.allowed[i].stable_id,stable)) break;
    if(add && i==s.allowed_count) {
        if(s.allowed_count==KP_MAX_ALLOWED) { if(d)d->blocked=0; command_status(a,"Allowed device limit reached"); return; }
        copy_text(s.allowed[i].stable_id,sizeof(s.allowed[i].stable_id),stable);
        copy_text(s.allowed[i].name,sizeof(s.allowed[i].name),d->view.name);
        s.allowed[i].added_utc=utc_now(); ++s.allowed_count;
    } else if(!add && i<s.allowed_count) {
        memmove(s.allowed+i,s.allowed+i+1,(s.allowed_count-i-1)*sizeof(*s.allowed));
        --s.allowed_count;
    } else { if(d)d->blocked=0; command_status(a,"Allowed list unchanged"); return; }
    if(!save_settings(a,&s)) { if(d)d->blocked=0; return; }
    for(j=0;j<a->snapshot.device_count;++j) {
        Device *x=&a->devices[j];
        if(!strcmp(x->view.stable_id,stable)) {
            ++x->epoch; clear_device(a,x); x->blocked=0; x->view.state=base_state(a,x);
        }
    }
    system_log(a,KP_LOG_SYSTEM,d,add?"Device excluded from analysis":"Device removed from allowed list");
}
static void process_work(KpApp *a, Work *w) {
    Device *d; size_t i; char error[KP_TEXT]="Storage unavailable"; int ok;
    switch(w->kind) {
    case W_INPUT: process_input(a,w); break;
    case W_CONNECT:
        d=find_device(a,w->text); if(d) system_log(a,KP_LOG_SYSTEM,d,"Device connected"); break;
    case W_DISCONNECT:
        d=find_device(a,w->text); if(d) { clear_device(a,d); d->view.state=KP_WAITING;
            system_log(a,KP_LOG_SYSTEM,d,"Device disconnected"); } break;
    case W_PAUSE:
    case W_READY:
        for(i=0;i<a->snapshot.device_count;++i) { d=&a->devices[i]; clear_device(a,d); d->view.state=base_state(a,d); }
        system_log(a,w->kind==W_READY&&!a->snapshot.input_ready?KP_LOG_ERROR:KP_LOG_SYSTEM,NULL,
          w->kind==W_PAUSE?"Protection paused":(a->snapshot.input_ready?"Input receiver ready":"Input receiver disconnected"));
        command_status(a,w->kind==W_PAUSE?"Protection paused":"Input receiver state changed"); break;
    case W_RESUME:
        if(w->epoch!=a->control_epoch) break;
        if(!a->ai || !a->snapshot.input_ready) { refresh_protection(a); command_status(a,"Cannot resume: AI or input receiver unavailable"); break; }
        a->user_paused=0; ++a->epoch; refresh_protection(a);
        for(i=0;i<a->snapshot.device_count;++i) { d=&a->devices[i]; clear_device(a,d); d->view.state=base_state(a,d); }
        system_log(a,KP_LOG_SYSTEM,NULL,"Protection resumed"); command_status(a,"Protection resumed"); break;
    case W_SETTINGS: {
        KpSettings s=*w->settings;
        s.allowed_count=a->snapshot.settings.allowed_count;
        memcpy(s.allowed,a->snapshot.settings.allowed,sizeof(s.allowed));
        if(save_settings(a,&s)) { if(!s.notifications)a->alert_count=0;
            system_log(a,KP_LOG_SYSTEM,NULL,"Settings changed"); prune(a); }
        break; }
    case W_ALLOW: case W_REMOVE_ALLOW: allow_change(a,w); break;
    case W_DELETE:
        /* Reset summaries and retry queue before deletion; never resurrect
           records from before the user's deletion boundary. Keep statistics
           and suspicious-state/cooldown so deletion alone cannot re-alert. */
        a->retry_count=0; a->alert_count=0;
        for(i=0;i<a->snapshot.device_count;++i) { d=&a->devices[i]; reset_input(d);
            d->buffer_epoch=a->epoch; d->buffer_device_epoch=d->epoch;
            memset(&d->normal,0,sizeof(d->normal)); memset(&d->suspicious,0,sizeof(d->suspicious)); }
        LeaveCriticalSection(&a->lock);
        ok=a->store && kp_store_delete_logs(a->store,error,sizeof(error));
        EnterCriticalSection(&a->lock);
        command_status(a,ok?"All activity logs deleted":error);
        if(!ok) storage_error(a,error);
        break;
    }
}
static void maintenance(KpApp *a) {
    ULONGLONG now=GetTickCount64(); size_t i;
    for(i=0;i<a->snapshot.device_count;++i) {
        Device *d=&a->devices[i];
        if(d->pending_reset) { d->pending_reset=0; clear_device(a,d); d->view.state=base_state(a,d); }
        if(d->overflow) { d->overflow=0; input_error(a,d,"Input queue overflow; incomplete window discarded"); }
        if(d->normal.window_count && now-d->normal_tick>=30000) flush_normal(a,d);
    }
    if(a->retry_count && now-a->retry_tick>=5000) {
        a->retry_tick=now;
        if(write_log(a,&a->retry[0])) {
            KpLog *r=&a->retry[0];
            for(i=0;i<a->snapshot.device_count;++i) {
                Device *d=&a->devices[i];
                if(d->suspicious.window_count && same_log(&d->suspicious,r)) d->suspicious.id=r->id;
                if(d->normal.window_count && same_log(&d->normal,r)) d->normal.id=r->id;
            }
            --a->retry_count; memmove(a->retry,a->retry+1,a->retry_count*sizeof(*a->retry));
        }
    }
    if(now-a->prune_tick>=3600000) prune(a);
}
static DWORD WINAPI worker(LPVOID arg) {
    KpApp *a=arg;
    EnterCriticalSection(&a->lock);
    system_log(a,KP_LOG_SYSTEM,NULL,a->snapshot.ai_mode==KP_AI_DEMO?"Program started in DEMO mode (not a trained AI)":"Program started");
    prune(a);
    a->busy=0;
    for(;;) {
        if(a->count) {
            Work w=a->queue[a->head];
            SecureZeroMemory(&a->queue[a->head],sizeof(Work));
            a->head=(a->head+1)%QUEUE_CAP; --a->count; a->busy=1;
            process_work(a,&w); free(w.settings); SecureZeroMemory(&w,sizeof(w));
            maintenance(a);
            a->busy=0;
        } else if(a->quitting) break;
        else {
            a->busy=1; maintenance(a); a->busy=0;
            LeaveCriticalSection(&a->lock); WaitForSingleObject(a->wake,200); EnterCriticalSection(&a->lock);
        }
    }
    { size_t i; for(i=0;i<a->snapshot.device_count;++i) clear_device(a,&a->devices[i]); }
    system_log(a,KP_LOG_SYSTEM,NULL,"Program stopped");
    while(a->retry_count) {
        if(!write_log(a,&a->retry[0])) { a->snapshot.lost_logs+=a->retry_count; break; }
        --a->retry_count; memmove(a->retry,a->retry+1,a->retry_count*sizeof(*a->retry));
    }
    LeaveCriticalSection(&a->lock); return 0;
}

KpApp *kp_app_create(const KpOptions *o,char *error,size_t cap) {
    KpApp *a; char local[KP_TEXT]=""; wchar_t exe[1024];
    if(!o || !o->database_path || o->mode<KP_AI_UNAVAILABLE || o->mode>KP_AI_ONNX) {
        copy_text(error,cap,"Invalid application options"); return NULL; }
    a=calloc(1,sizeof(*a)); if(!a) return NULL;
    a->queue=calloc(QUEUE_CAP,sizeof(*a->queue));
    a->devices=calloc(KP_MAX_DEVICES,sizeof(*a->devices));
    if(!a->queue || !a->devices) { free(a->queue); free(a->devices); free(a); return NULL; }
    InitializeCriticalSection(&a->lock);
    a->wake=CreateEventW(NULL,FALSE,FALSE,NULL);
    a->snapshot.ai_mode=o->mode; a->epoch=1; a->snapshot.protection=KP_PREPARING;
    kp_settings_defaults(&a->snapshot.settings);
    a->store=kp_store_open(o->database_path,local,sizeof(local));
    if(!a->store || !kp_store_load_settings(a->store,&a->snapshot.settings,local,sizeof(local)))
        storage_error(a,local);
    GetModuleFileNameW(NULL,exe,1024); exe[1023]=0;
    if(o->mode==KP_AI_ONNX && o->model_path && o->contract_path)
        swprintf(a->autorun_command,2048,L"\"%ls\" --onnx \"%ls\" \"%ls\"",exe,o->model_path,o->contract_path);
    else swprintf(a->autorun_command,2048,L"\"%ls\"%ls",exe,o->mode==KP_AI_DEMO?L" --demo --no-raw":L"");
    a->autorun_command[2047]=0;
    a->snapshot.settings.autostart=read_autorun(a);
    a->ai=kp_ai_open(o->mode,o->model_path,o->contract_path,local,sizeof(local));
    if(a->ai) { a->contract=*kp_ai_contract(a->ai);
        copy_text(a->snapshot.model_status,sizeof(a->snapshot.model_status),
            o->mode==KP_AI_DEMO?"DEMO: simulated timing score; no trained AI protection":"ONNX model ready (local CPU)"); }
    else copy_text(a->snapshot.model_status,sizeof(a->snapshot.model_status),local);
    refresh_protection(a);
    a->busy=1;
    a->thread=a->wake?CreateThread(NULL,0,worker,a,0,NULL):NULL;
    if(!a->thread) { copy_text(error,cap,"Cannot create analysis worker");
        if(a->wake)CloseHandle(a->wake);
        kp_ai_close(a->ai); kp_store_close(a->store);
        DeleteCriticalSection(&a->lock); free(a->queue);free(a->devices);free(a); return NULL; }
    if(error && cap) error[0]=0;
    return a;
}
void kp_app_destroy(KpApp *a) {
    if(!a)return;
    EnterCriticalSection(&a->lock); a->quitting=1; a->user_paused=1; ++a->epoch; a->alert_count=0;
    refresh_protection(a); SetEvent(a->wake); LeaveCriticalSection(&a->lock);
    WaitForSingleObject(a->thread,INFINITE); CloseHandle(a->thread); CloseHandle(a->wake);
    kp_ai_close(a->ai); kp_store_close(a->store); DeleteCriticalSection(&a->lock);
    SecureZeroMemory(a->devices,KP_MAX_DEVICES*sizeof(*a->devices));
    free(a->devices);free(a->queue);free(a);
}
void kp_app_snapshot(KpApp *a,KpSnapshot *s) {
    size_t i; if(!a||!s)return;
    EnterCriticalSection(&a->lock); *s=a->snapshot;
    for(i=0;i<s->device_count;++i) s->devices[i]=a->devices[i].view;
    LeaveCriticalSection(&a->lock);
}
int kp_app_connect(KpApp *a,const char *id,const char *stable,const char *name) {
    Device *d; Work w={0}; int ok;
    if(!a||!valid_string(id,KP_ID,1)||!valid_string(stable,KP_ID,0)||!valid_string(name,KP_NAME,1)) return 0;
    EnterCriticalSection(&a->lock);
    d=find_device(a,id);
    if(d && d->view.connected) { LeaveCriticalSection(&a->lock); return !strcmp(d->view.stable_id,stable); }
    if(!d && a->snapshot.device_count==KP_MAX_DEVICES) {
        storage_error(a,"Device limit reached (32); receiver must report disconnected");
        LeaveCriticalSection(&a->lock);return 0; }
    w.kind=W_CONNECT; copy_text(w.text,sizeof(w.text),id); ok=enqueue(a,&w);
    if(ok) {
        if(!d)d=&a->devices[a->snapshot.device_count++];
        ++d->epoch; reset_input(d);
        copy_text(d->view.id,sizeof(d->view.id),id); copy_text(d->view.stable_id,sizeof(d->view.stable_id),stable);
        copy_text(d->view.name,sizeof(d->view.name),name); d->view.connected=1;
        d->blocked=0;
        d->view.state=base_state(a,d); d->view.has_score=0; d->view.error[0]=0;
    }
    LeaveCriticalSection(&a->lock);return ok;
}
int kp_app_disconnect(KpApp *a,const char *id) {
    Device *d; Work w={0}; int ok=0;
    if(!a||!valid_string(id,KP_ID,1))return 0;
    EnterCriticalSection(&a->lock);d=find_device(a,id);
    if(d) { w.kind=W_DISCONNECT;copy_text(w.text,sizeof(w.text),id);ok=enqueue(a,&w);
        d->view.connected=0; ++d->epoch; if(!ok)d->pending_reset=1; }
    LeaveCriticalSection(&a->lock);return ok;
}
void kp_app_set_input_ready(KpApp *a,int ready) {
    Work w={0}; if(!a)return;
    EnterCriticalSection(&a->lock);
    if(a->snapshot.input_ready!=!!ready) {
        a->snapshot.input_ready=!!ready; ++a->epoch; refresh_protection(a);
        if(!ready)a->alert_count=0;
        w.kind=W_READY; if(!enqueue(a,&w)) {
            size_t i; for(i=0;i<a->snapshot.device_count;++i)a->devices[i].pending_reset=1;
            storage_error(a,"Input receiver changed while command queue full");
        }
    }
    LeaveCriticalSection(&a->lock);
}
void kp_app_input_fault(KpApp *a,const char *reason) {
    if(!a)return;
    kp_app_set_input_ready(a,0);
    EnterCriticalSection(&a->lock); storage_error(a,reason); LeaveCriticalSection(&a->lock);
}
int kp_app_submit(KpApp *a,const KpInputEvent *e) {
    Work w={0};Device *d;int ok;
    if(!a||!e||!valid_string(e->device_id,sizeof(e->device_id),1))return 0;
    EnterCriticalSection(&a->lock);++a->snapshot.received_events;d=find_device(a,e->device_id);
    if(!d||!d->view.connected) { storage_error(a,"Input from unknown or disconnected device rejected"); LeaveCriticalSection(&a->lock);return 0; }
    if(a->snapshot.protection!=KP_ACTIVE || d->blocked || is_allowed(a,d->view.stable_id)) {
        LeaveCriticalSection(&a->lock);return 1; }
    w.kind=W_INPUT;w.event=*e;w.epoch=a->epoch;w.device_epoch=d->epoch;
    ok=a->count<QUEUE_CAP-64 && enqueue(a,&w);
    if(!ok) { ++a->snapshot.dropped_events; d->overflow=1;++d->epoch;
        storage_error(a,"Input queue full; affected analysis invalidated"); }
    LeaveCriticalSection(&a->lock);return ok;
}
int kp_app_pause(KpApp *a) {
    Work w={0};int ok;size_t i;if(!a)return 0;
    EnterCriticalSection(&a->lock);w.kind=W_PAUSE;ok=enqueue(a,&w);
    if(ok) { ++a->control_epoch;a->user_paused=1;++a->epoch;a->alert_count=0;refresh_protection(a);
        for(i=0;i<a->snapshot.device_count;++i)a->devices[i].view.state=base_state(a,&a->devices[i]); }
    LeaveCriticalSection(&a->lock);return ok;
}
int kp_app_resume(KpApp *a) {
    Work w={0};int ok;if(!a)return 0;w.kind=W_RESUME;
    EnterCriticalSection(&a->lock);w.epoch=a->control_epoch+1;ok=enqueue(a,&w);
    if(ok)++a->control_epoch;
    LeaveCriticalSection(&a->lock);return ok;
}
int kp_app_set_settings(KpApp *a,const KpSettings *s) {
    Work w={0};int ok;
    if(!a||!s || s->sensitivity<KP_LOW || s->sensitivity>KP_HIGH ||
       (s->notifications!=0 && s->notifications!=1)||(s->autostart!=0 && s->autostart!=1)||
       !kp_retention_supported(s->retention_hours))return 0;
    w.kind=W_SETTINGS;w.settings=malloc(sizeof(*s));if(!w.settings)return 0;*w.settings=*s;
    EnterCriticalSection(&a->lock);ok=enqueue(a,&w);LeaveCriticalSection(&a->lock);
    if(!ok)free(w.settings);
    return ok;
}
int kp_app_allow(KpApp *a,const char *id,int allowed) {
    Work w={0};Device *d;int ok=0;
    if(!a||!valid_string(id,KP_ID,1))return 0;
    EnterCriticalSection(&a->lock);d=find_device(a,id);
    if(d && d->view.stable_id[0]) {
        w.kind=W_ALLOW;w.flag=!!allowed;copy_text(w.text,sizeof(w.text),id);
        copy_text(w.event.device_id,sizeof(w.event.device_id),d->view.stable_id);ok=enqueue(a,&w);
        if(ok && allowed) { d->blocked=1;++d->epoch; }
    }
    LeaveCriticalSection(&a->lock);return ok;
}
int kp_app_remove_allowed(KpApp *a,const char *id) {
    Work w={0};int ok;if(!a||!valid_string(id,KP_ID,1))return 0;
    w.kind=W_REMOVE_ALLOW;copy_text(w.text,sizeof(w.text),id);
    EnterCriticalSection(&a->lock);ok=enqueue(a,&w);LeaveCriticalSection(&a->lock);return ok;
}
int kp_app_delete_logs(KpApp *a) {
    Work w={0};int ok;if(!a)return 0;w.kind=W_DELETE;
    EnterCriticalSection(&a->lock);ok=enqueue(a,&w);if(ok){++a->epoch;a->alert_count=0;}
    LeaveCriticalSection(&a->lock);return ok;
}
int kp_app_query_logs(KpApp *a,const KpLogFilter *f,KpLogPage *p,char *e,size_t c) {
    if(!a||!a->store) {copy_text(e,c,"Log database unavailable");return 0;}
    return kp_store_query(a->store,f,p,e,c);
}
int kp_app_get_log(KpApp *a,uint64_t id,KpLog *l,char *e,size_t c) {
    if(!a||!a->store) {copy_text(e,c,"Log database unavailable");return 0;}
    return kp_store_get_log(a->store,id,l,e,c);
}
int kp_app_count_expired(KpApp *a,int hours,uint64_t *count,char *e,size_t c) {
    if(!a||!a->store||!kp_retention_supported(hours)) {copy_text(e,c,"Log database unavailable or invalid retention hours");return 0;}
    return kp_store_count_before(a->store,utc_now()-(int64_t)hours*3600,count,e,c);
}
int kp_app_pop_alert(KpApp *a,KpAlert *alert) {
    int ok=0; if(!a||!alert)return 0;
    EnterCriticalSection(&a->lock);
    while(a->alert_count) {
        Device *d;*alert=a->alerts[0];--a->alert_count;
        memmove(a->alerts,a->alerts+1,a->alert_count*sizeof(*a->alerts));
        d=find_device(a,alert->device_id);
        if(a->snapshot.protection==KP_ACTIVE && a->snapshot.settings.notifications && d &&
           d->view.connected && !d->blocked && !is_allowed(a,d->view.stable_id)) {ok=1;break;}
    }
    LeaveCriticalSection(&a->lock);return ok;
}
int kp_app_wait_idle(KpApp *a,unsigned timeout) {
    ULONGLONG start=GetTickCount64(); if(!a)return 0;
    do { int idle; EnterCriticalSection(&a->lock);idle=!a->count&&!a->busy;
        LeaveCriticalSection(&a->lock);if(idle)return 1;Sleep(1);
    } while(GetTickCount64()-start<timeout);return 0;
}
