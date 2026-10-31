/* Link with src/keyper.c and src/keyper_store.c, NOT keyper_ai.c.
   A gated fake model lets control operations arrive during real inference. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "keyper.h"
#include "keyper_ai.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

struct KpAi { KpAiContract contract; };
static HANDLE entered,release_model;
static volatile LONG gate_next;
static double model_score=.9;
static int prediction_failure;
static int failures;
static char error[512];
#define CHECK(x) do { if(!(x)) { fprintf(stderr,"FAIL line %d: %s (%s)\n",__LINE__,#x,error); ++failures; } } while(0)
KpAi *kp_ai_open(KpAiMode mode,const wchar_t *model,const wchar_t *contract,char *e,size_t cap) {
    (void)mode;(void)model;(void)contract;(void)e;(void)cap;
    KpAi *a=(KpAi *)calloc(1,sizeof(*a)); if(!a)return NULL;
    a->contract.window_size=2; a->contract.stride=2; a->contract.max_gap_us=1000000;
    a->contract.thresholds[0]=.8;a->contract.thresholds[1]=.6;a->contract.thresholds[2]=.4;
    strcpy(a->contract.model_version,"test-model");strcpy(a->contract.preprocess_version,"test-features");return a;
}
void kp_ai_close(KpAi *a) { free(a); }
const KpAiContract *kp_ai_contract(const KpAi *a) { return &a->contract; }
int kp_ai_predict(KpAi *a,const KpInputEvent *events,size_t n,double *score,char *e,size_t cap) {
    (void)a;(void)events;(void)n;(void)e;(void)cap;
    if(InterlockedExchange(&gate_next,0)) { SetEvent(entered); if(WaitForSingleObject(release_model,10000)!=WAIT_OBJECT_0) return 0; }
    if(prediction_failure) { if(e&&cap)snprintf(e,cap,"Injected inference failure");return 0; }
    *score=model_score; return 1;
}
static KpInputEvent event(uint64_t sequence,uint64_t session) {
    KpInputEvent e={0};e.schema_version=1;e.session_id=session;e.sequence_no=sequence;e.timestamp_us=sequence*1000;
    e.key_code=42;e.key_action=(uint8_t)(sequence%2);strcpy(e.device_id,"test-device");return e;
}
static int submit(KpApp *a,uint64_t sequence,uint64_t session) { KpInputEvent e=event(sequence,session);return kp_app_submit(a,&e); }
static void block_next(KpApp *a,uint64_t sequence) {
    ResetEvent(entered);ResetEvent(release_model);InterlockedExchange(&gate_next,1);
    CHECK(submit(a,sequence,1)); CHECK(submit(a,sequence+1,1));
    CHECK(WaitForSingleObject(entered,3000)==WAIT_OBJECT_0);
}
static void unblock(KpApp *a) { SetEvent(release_model);CHECK(kp_app_wait_idle(a,8000)); }
static KpApp *start(wchar_t *path) {
    wchar_t folder[MAX_PATH];CHECK(GetTempPathW(MAX_PATH,folder)>0);CHECK(GetTempFileNameW(folder,L"kpr",0,path)>0);CHECK(DeleteFileW(path));
    KpOptions options={path,KP_AI_DEMO,NULL,NULL};KpApp *a=kp_app_create(&options,error,sizeof(error));CHECK(a);if(!a)return NULL;
    CHECK(kp_app_connect(a,"test-device","stable-A","Fake keyboard"));kp_app_set_input_ready(a,1);CHECK(kp_app_wait_idle(a,3000));return a;
}
static void finish(KpApp *a,const wchar_t *path) { kp_app_destroy(a);CHECK(DeleteFileW(path)); }
static void external_sql(const wchar_t *path,const char *command) {
    HMODULE dll=LoadLibraryExW(L"winsqlite3.dll",NULL,LOAD_LIBRARY_SEARCH_SYSTEM32);
    int (__cdecl *open_db)(const char *,void **,int,const char *);
    int (__cdecl *exec_db)(void *,const char *,void *,void *,char **);
    int (__cdecl *close_db)(void *);
    FARPROC p;void *db=NULL;char utf8[2048];CHECK(dll);
    p=GetProcAddress(dll,"sqlite3_open_v2");memcpy(&open_db,&p,sizeof(p));
    p=GetProcAddress(dll,"sqlite3_exec");memcpy(&exec_db,&p,sizeof(p));
    p=GetProcAddress(dll,"sqlite3_close");memcpy(&close_db,&p,sizeof(p));
    CHECK(WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,path,-1,utf8,sizeof(utf8),NULL,NULL)>0);
    CHECK(open_db(utf8,&db,2,NULL)==0);CHECK(exec_db(db,command,NULL,NULL,NULL)==0);CHECK(close_db(db)==0);FreeLibrary(dll);
}
int main(void) {
    wchar_t path[MAX_PATH]; KpSnapshot snapshot; KpAlert alert;KpLogFilter f={0};KpLogPage page;KpApp *a;
    entered=CreateEventW(NULL,TRUE,FALSE,NULL);release_model=CreateEventW(NULL,TRUE,FALSE,NULL);CHECK(entered&&release_model);

    a=start(path);block_next(a,1);
    CHECK(kp_app_pause(a));CHECK(kp_app_resume(a));CHECK(kp_app_pause(a));unblock(a);
    kp_app_snapshot(a,&snapshot);CHECK(snapshot.protection==KP_PAUSED);CHECK(snapshot.completed_windows==0);CHECK(!kp_app_pop_alert(a,&alert));finish(a,path);

    a=start(path);block_next(a,1);CHECK(kp_app_allow(a,"test-device",1));unblock(a);
    kp_app_snapshot(a,&snapshot);CHECK(snapshot.completed_windows==0);CHECK(snapshot.settings.allowed_count==1);CHECK(snapshot.devices[0].state==KP_EXCLUDED);
    CHECK(!kp_app_pop_alert(a,&alert));finish(a,path);

    a=start(path);CHECK(submit(a,1,1));CHECK(submit(a,2,1));CHECK(kp_app_wait_idle(a,3000));CHECK(kp_app_pop_alert(a,&alert));
    block_next(a,3);CHECK(kp_app_delete_logs(a));unblock(a);
    f.kind=KP_LOG_ALL;CHECK(kp_app_query_logs(a,&f,&page,error,sizeof(error)));CHECK(page.total==0);
    CHECK(submit(a,5,1));CHECK(submit(a,6,1));CHECK(kp_app_wait_idle(a,3000));kp_app_snapshot(a,&snapshot);
    CHECK(snapshot.completed_windows==2);CHECK(snapshot.suspicious_events==1);CHECK(!kp_app_pop_alert(a,&alert));
    CHECK(kp_app_query_logs(a,&f,&page,error,sizeof(error)));CHECK(page.total==1);CHECK(page.rows[0].window_count==1);finish(a,path);

    a=start(path);block_next(a,1);
    for(uint64_t i=3;i<2055;i++) (void)submit(a,i,1);
    unblock(a);kp_app_snapshot(a,&snapshot);CHECK(snapshot.dropped_events>0);CHECK(snapshot.completed_windows==0);
    CHECK(submit(a,2055,1));CHECK(submit(a,2056,1));CHECK(kp_app_wait_idle(a,3000));kp_app_snapshot(a,&snapshot);CHECK(snapshot.completed_windows==1);finish(a,path);

    a=start(path);CHECK(submit(a,1,1));CHECK(kp_app_wait_idle(a,3000));CHECK(submit(a,1,2));CHECK(kp_app_wait_idle(a,3000));
    kp_app_snapshot(a,&snapshot);CHECK(snapshot.completed_windows==0);CHECK(submit(a,2,2));CHECK(kp_app_wait_idle(a,3000));
    kp_app_snapshot(a,&snapshot);CHECK(snapshot.completed_windows==1);finish(a,path);

    /* A request to exclude stable-A must never authorize excluding stable-B
       that happens to reuse the same collector device identifier later. */
    a=start(path);block_next(a,1);CHECK(kp_app_allow(a,"test-device",1));CHECK(kp_app_disconnect(a,"test-device"));
    CHECK(kp_app_connect(a,"test-device","stable-B","Replacement keyboard"));unblock(a);kp_app_snapshot(a,&snapshot);
    for(size_t i=0;i<snapshot.settings.allowed_count;i++)CHECK(strcmp(snapshot.settings.allowed[i].stable_id,"stable-B")!=0);
    CHECK(snapshot.completed_windows==0);finish(a,path);

    /* Failed aggregate snapshots coalesce; a later successful write supersedes
       retries instead of creating duplicates or overwriting newer counts. */
    a=start(path);external_sql(path,"CREATE TRIGGER fail_logs BEFORE INSERT ON logs WHEN NEW.kind=1 BEGIN SELECT RAISE(ABORT,'injected'); END;");
    CHECK(submit(a,1,1));CHECK(submit(a,2,1));CHECK(kp_app_wait_idle(a,3000));
    CHECK(submit(a,3,1));CHECK(submit(a,4,1));CHECK(kp_app_wait_idle(a,3000));
    external_sql(path,"DROP TRIGGER fail_logs;");
    CHECK(submit(a,5,1));CHECK(submit(a,6,1));CHECK(kp_app_wait_idle(a,3000));
    f.kind=KP_LOG_SUSPICIOUS;CHECK(kp_app_query_logs(a,&f,&page,error,sizeof(error)));CHECK(page.total==1&&page.rows[0].window_count==3);
    Sleep(5200);CHECK(kp_app_wait_idle(a,3000));CHECK(kp_app_query_logs(a,&f,&page,error,sizeof(error)));CHECK(page.total==1&&page.rows[0].window_count==3);finish(a,path);

    /* A successful background retry propagates its new row ID back to the
       active aggregate so the next inference updates that same row. */
    a=start(path);external_sql(path,"CREATE TRIGGER fail_logs BEFORE INSERT ON logs WHEN NEW.kind=1 BEGIN SELECT RAISE(ABORT,'injected'); END;");
    CHECK(submit(a,1,1));CHECK(submit(a,2,1));CHECK(kp_app_wait_idle(a,3000));external_sql(path,"DROP TRIGGER fail_logs;");
    Sleep(5200);CHECK(kp_app_wait_idle(a,3000));CHECK(kp_app_query_logs(a,&f,&page,error,sizeof(error)));CHECK(page.total==1&&page.rows[0].window_count==1);
    CHECK(submit(a,3,1));CHECK(submit(a,4,1));CHECK(kp_app_wait_idle(a,3000));CHECK(kp_app_query_logs(a,&f,&page,error,sizeof(error)));CHECK(page.total==1&&page.rows[0].window_count==2);finish(a,path);

    /* Each sensitivity uses >=, including exact floating-point boundaries. */
    a=start(path);
    uint64_t seq=1;double thresholds[]={.8,.6,.4};
    for(int sensitivity=KP_LOW;sensitivity<=KP_HIGH;sensitivity++) {
        kp_app_snapshot(a,&snapshot);KpSettings settings=snapshot.settings;settings.sensitivity=(KpSensitivity)sensitivity;
        CHECK(kp_app_set_settings(a,&settings));CHECK(kp_app_wait_idle(a,3000));
        model_score=thresholds[sensitivity]-.000001;
        CHECK(submit(a,seq++,1));CHECK(submit(a,seq++,1));CHECK(kp_app_wait_idle(a,3000));kp_app_snapshot(a,&snapshot);CHECK(snapshot.devices[0].state==KP_NORMAL);
        model_score=thresholds[sensitivity];
        CHECK(submit(a,seq++,1));CHECK(submit(a,seq++,1));CHECK(kp_app_wait_idle(a,3000));kp_app_snapshot(a,&snapshot);CHECK(snapshot.devices[0].state==KP_SUSPICIOUS);
        model_score=thresholds[sensitivity]+.000001;
        CHECK(submit(a,seq++,1));CHECK(submit(a,seq++,1));CHECK(kp_app_wait_idle(a,3000));kp_app_snapshot(a,&snapshot);CHECK(snapshot.devices[0].state==KP_SUSPICIOUS);
    }
    CHECK(snapshot.completed_windows==9);CHECK(snapshot.suspicious_events==3);finish(a,path);model_score=.9;

    /* Non-finite, out-of-range and failed model responses remain errors;
       there is no normal fallback and subsequent valid windows recover. */
    a=start(path);seq=1;double invalid[]={NAN,INFINITY,-.01,1.01};
    for(size_t i=0;i<sizeof(invalid)/sizeof(invalid[0]);i++) {
        model_score=invalid[i];CHECK(submit(a,seq++,1));CHECK(submit(a,seq++,1));CHECK(kp_app_wait_idle(a,3000));kp_app_snapshot(a,&snapshot);
        CHECK(snapshot.completed_windows==0);CHECK(snapshot.suspicious_events==0);CHECK(snapshot.devices[0].state==KP_ERROR);CHECK(!kp_app_pop_alert(a,&alert));
    }
    prediction_failure=1;model_score=.9;CHECK(submit(a,seq++,1));CHECK(submit(a,seq++,1));CHECK(kp_app_wait_idle(a,3000));kp_app_snapshot(a,&snapshot);
    CHECK(snapshot.completed_windows==0);CHECK(snapshot.devices[0].state==KP_ERROR);CHECK(strstr(snapshot.devices[0].error,"Injected inference failure")!=NULL);
    prediction_failure=0;CHECK(submit(a,seq++,1));CHECK(submit(a,seq++,1));CHECK(kp_app_wait_idle(a,3000));kp_app_snapshot(a,&snapshot);
    CHECK(snapshot.completed_windows==1);CHECK(snapshot.devices[0].state==KP_SUSPICIOUS);finish(a,path);

    CloseHandle(entered);CloseHandle(release_model);
    if(failures) fprintf(stderr,"core races: %d failed checks\n",failures);
    else puts("core races: controls, deletion, overflow, sessions, retries, thresholds and model failures passed");
    return failures?1:0;
}
