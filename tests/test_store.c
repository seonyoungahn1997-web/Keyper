#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "keyper_store.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <math.h>

static char error[1024];
#define CHECK(call) do { if(!(call)) { fprintf(stderr,"FAIL line %d: %s (%s)\n",__LINE__,#call,error); assert(0); } } while(0)

/* Independent connection used to simulate a failed write and externally
   damaged settings. This is test code only, never a production repair path. */
static void external_sql(const wchar_t *path,const char *command) {
    HMODULE dll=LoadLibraryExW(L"winsqlite3.dll",NULL,LOAD_LIBRARY_SEARCH_SYSTEM32);
    int (__cdecl *open_db)(const char *,void **,int,const char *);
    int (__cdecl *exec_db)(void *,const char *,void *,void *,char **);
    int (__cdecl *close_db)(void *);
    FARPROC proc; void *db=NULL; char utf8[2048];
    assert(dll);
    proc=GetProcAddress(dll,"sqlite3_open_v2"); memcpy(&open_db,&proc,sizeof(proc));
    proc=GetProcAddress(dll,"sqlite3_exec"); memcpy(&exec_db,&proc,sizeof(proc));
    proc=GetProcAddress(dll,"sqlite3_close"); memcpy(&close_db,&proc,sizeof(proc));
    assert(open_db&&exec_db&&close_db);
    assert(WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,path,-1,utf8,sizeof(utf8),NULL,NULL)>0);
    assert(open_db(utf8,&db,2,NULL)==0);
    assert(exec_db(db,command,NULL,NULL,NULL)==0);
    assert(close_db(db)==0); FreeLibrary(dll);
}
static KpLog record(KpLogKind kind,const char *device,int64_t first,int64_t last) {
    KpLog r={0}; r.kind=kind; r.first_utc=first; r.last_utc=last;
    snprintf(r.device_id,sizeof(r.device_id),"id:%s",device);
    snprintf(r.device_name,sizeof(r.device_name),"%s",device);
    snprintf(r.summary,sizeof(r.summary),"Aggregated activity");
    r.sensitivity=KP_MEDIUM; r.peak_score=.4; r.threshold=.6; r.window_count=1;
    return r;
}
typedef struct { KpStore *store; int failed; } Writer;
static DWORD WINAPI write_many(void *arg) {
    Writer *w=(Writer *)arg; char e[256];
    for(int i=0;i<50;i++) { KpLog r=record(KP_LOG_NORMAL,"thread",600+i,600+i);
        if(!kp_store_put_log(w->store,&r,e,sizeof(e))) w->failed=1;
    }
    return 0;
}
int main(void) {
    wchar_t folder[MAX_PATH],seed[MAX_PATH],path[MAX_PATH];
    KpStore *s; KpSettings settings,loaded,before; KpLog a,b,c,d,result;
    KpLogFilter f={0}; KpLogPage page; uint64_t old_id,count;
    assert(GetTempPathW(MAX_PATH,folder)>0);
    assert(GetTempFileNameW(folder,L"kps",0,seed)>0);
    assert(DeleteFileW(seed));
    swprintf(path,MAX_PATH,L"%ls_저장검증.db",seed);
    s=kp_store_open(path,error,sizeof(error)); CHECK(s);
    CHECK(kp_store_load_settings(s,&settings,error,sizeof(error)));
    assert(settings.notifications==1&&settings.autostart==0&&settings.sensitivity==KP_MEDIUM&&settings.retention_hours==24&&settings.allowed_count==0);
    settings.notifications=0; settings.autostart=1; settings.retention_hours=5; settings.sensitivity=KP_HIGH;
    settings.allowed_count=2;
    strcpy(settings.allowed[0].stable_id,"exact:device-A"); strcpy(settings.allowed[0].name,"키보드 A"); settings.allowed[0].added_utc=10;
    strcpy(settings.allowed[1].stable_id,"exact:device-a"); strcpy(settings.allowed[1].name,"Keyboard a"); settings.allowed[1].added_utc=20;
    CHECK(kp_store_save_settings(s,&settings,error,sizeof(error)));
    a=record(KP_LOG_NORMAL,"Alpha",100,100); CHECK(kp_store_put_log(s,&a,error,sizeof(error)));
    b=record(KP_LOG_SUSPICIOUS,"Alpha",50,200); CHECK(kp_store_put_log(s,&b,error,sizeof(error)));
    c=record(KP_LOG_SYSTEM,"Beta",150,150); CHECK(kp_store_put_log(s,&c,error,sizeof(error)));
    d=record(KP_LOG_ERROR,"Alpha",200,300); CHECK(kp_store_put_log(s,&d,error,sizeof(error)));
    old_id=d.id;
    b.last_utc=220; b.window_count=7; b.peak_score=.93; CHECK(kp_store_put_log(s,&b,error,sizeof(error)));
    kp_store_close(s);
    s=kp_store_open(path,error,sizeof(error)); CHECK(s);
    CHECK(kp_store_load_settings(s,&loaded,error,sizeof(error))); assert(memcmp(&loaded,&settings,sizeof(settings))==0);
    CHECK(kp_store_get_log(s,b.id,&result,error,sizeof(error))); assert(result.window_count==7&&result.peak_score==.93&&result.last_utc==220);
    f.kind=KP_LOG_ALL; f.limit=999; CHECK(kp_store_query(s,&f,&page,error,sizeof(error)));
    assert(page.total==4&&page.count==4&&page.rows[0].id==d.id&&page.rows[1].id==b.id);
    f.kind=KP_LOG_SUSPICIOUS; strcpy(f.device_search,"alpha"); f.from_utc=100; f.to_utc=250;
    CHECK(kp_store_query(s,&f,&page,error,sizeof(error)));
    assert(page.total==1&&page.count==1&&page.rows[0].id==b.id&&page.counts[KP_LOG_NORMAL]==1&&page.counts[KP_LOG_SUSPICIOUS]==1&&page.counts[KP_LOG_SYSTEM]==0&&page.counts[KP_LOG_ERROR]==0);
    strcpy(f.device_search,"%"); CHECK(kp_store_query(s,&f,&page,error,sizeof(error))); assert(page.total==0); /* literal, not wildcard */
    memset(&f,0,sizeof(f)); f.kind=KP_LOG_ALL; f.limit=2; f.offset=1;
    CHECK(kp_store_query(s,&f,&page,error,sizeof(error))); assert(page.count==2&&page.rows[0].id==b.id&&page.rows[1].id==c.id);
    CHECK(kp_store_count_before(s,150,&count,error,sizeof(error))); assert(count==1);
    CHECK(kp_store_prune(s,150,error,sizeof(error)));
    CHECK(!kp_store_get_log(s,a.id,&result,error,sizeof(error)));
    CHECK(kp_store_get_log(s,c.id,&result,error,sizeof(error))); /* equality retained */
    CHECK(kp_store_get_log(s,b.id,&result,error,sizeof(error))); /* first old, last recent retained */

    before=settings; settings.allowed_count=65; CHECK(!kp_store_save_settings(s,&settings,error,sizeof(error))); settings=before;
    settings.retention_hours=8; CHECK(!kp_store_save_settings(s,&settings,error,sizeof(error))); settings=before;
    strcpy(settings.allowed[1].stable_id,settings.allowed[0].stable_id); CHECK(!kp_store_save_settings(s,&settings,error,sizeof(error))); settings=before;
    memset(settings.allowed[0].name,'x',sizeof(settings.allowed[0].name)); CHECK(!kp_store_save_settings(s,&settings,error,sizeof(error))); settings=before;
    CHECK(kp_store_load_settings(s,&loaded,error,sizeof(error))); assert(memcmp(&loaded,&before,sizeof(loaded))==0);

    /* Failure after updating the settings row and deleting the old allow list
       must roll back BOTH changes, not leave a partial settings snapshot. */
    external_sql(path,"CREATE TRIGGER fail_allowed BEFORE INSERT ON allowed_devices WHEN NEW.stable_id='fail' BEGIN SELECT RAISE(ABORT,'injected failure'); END;");
    settings.notifications=1; strcpy(settings.allowed[1].stable_id,"fail");
    CHECK(!kp_store_save_settings(s,&settings,error,sizeof(error)));
    CHECK(kp_store_load_settings(s,&loaded,error,sizeof(error))); assert(memcmp(&loaded,&before,sizeof(loaded))==0);
    external_sql(path,"DROP TRIGGER fail_allowed;"); settings=before;

    a=record(KP_LOG_NORMAL,"invalid",400,400); a.peak_score=NAN; CHECK(!kp_store_put_log(s,&a,error,sizeof(error)));
    a.peak_score=.4; a.kind=KP_LOG_ALL; CHECK(!kp_store_put_log(s,&a,error,sizeof(error)));
    a.kind=KP_LOG_NORMAL; memset(a.summary,'x',sizeof(a.summary)); CHECK(!kp_store_put_log(s,&a,error,sizeof(error)));
    CHECK(kp_store_delete_logs(s,error,sizeof(error)));
    CHECK(kp_store_load_settings(s,&loaded,error,sizeof(error))); assert(memcmp(&loaded,&before,sizeof(loaded))==0);
    memset(&f,0,sizeof(f)); f.kind=KP_LOG_ALL; CHECK(kp_store_query(s,&f,&page,error,sizeof(error))); assert(page.total==0);
    a=record(KP_LOG_NORMAL,"new",400,400); CHECK(kp_store_put_log(s,&a,error,sizeof(error))); assert(a.id>old_id);
    CHECK(!kp_store_get_log(s,b.id,&result,error,sizeof(error)));
    b.last_utc=401; CHECK(kp_store_put_log(s,&b,error,sizeof(error))); /* explicit upsert is allowed */
    CHECK(kp_store_get_log(s,b.id,&result,error,sizeof(error))); assert(result.last_utc==401);

    Writer writers[3]={{s,0},{s,0},{s,0}}; HANDLE threads[3];
    for(int i=0;i<3;i++) { threads[i]=CreateThread(NULL,0,write_many,&writers[i],0,NULL); assert(threads[i]); }
    assert(WaitForMultipleObjects(3,threads,TRUE,10000)==WAIT_OBJECT_0);
    for(int i=0;i<3;i++) { assert(!writers[i].failed); CloseHandle(threads[i]); }
    f.limit=1000; CHECK(kp_store_query(s,&f,&page,error,sizeof(error))); assert(page.count==KP_PAGE_SIZE&&page.total==152);

    /* Corrupt settings never result in implicit reset/overwrite. */
    external_sql(path,"UPDATE settings SET version=99;"); loaded=before;
    CHECK(!kp_store_load_settings(s,&loaded,error,sizeof(error))); assert(memcmp(&loaded,&before,sizeof(loaded))==0);
    CHECK(!kp_store_save_settings(s,&settings,error,sizeof(error)));
    external_sql(path,"UPDATE settings SET version=2;");
    CHECK(kp_store_load_settings(s,&loaded,error,sizeof(error))); assert(memcmp(&loaded,&before,sizeof(loaded))==0);
    external_sql(path,"UPDATE allowed_devices SET added_utc=-1 WHERE position=0;");
    CHECK(!kp_store_load_settings(s,&loaded,error,sizeof(error)));
    CHECK(!kp_store_save_settings(s,&settings,error,sizeof(error)));
    external_sql(path,"UPDATE allowed_devices SET added_utc=10 WHERE position=0;");
    kp_store_close(s);
    external_sql(path,"PRAGMA user_version=99;");
    CHECK(kp_store_open(path,error,sizeof(error))==NULL);
    external_sql(path,"PRAGMA user_version=2;");
    s=kp_store_open(path,error,sizeof(error)); CHECK(s); CHECK(kp_store_get_log(s,b.id,&result,error,sizeof(error))); kp_store_close(s);
    assert(DeleteFileW(path));

    /* Not-a-database file must survive open failure byte-for-byte. */
    HANDLE file=CreateFileW(path,GENERIC_WRITE,0,NULL,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,NULL); DWORD bytes; char data[32]={0};
    assert(file!=INVALID_HANDLE_VALUE); assert(WriteFile(file,"preserve damaged file",21,&bytes,NULL)); CloseHandle(file);
    CHECK(kp_store_open(path,error,sizeof(error))==NULL);
    file=CreateFileW(path,GENERIC_READ,FILE_SHARE_READ,NULL,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,NULL);
    assert(file!=INVALID_HANDLE_VALUE); assert(ReadFile(file,data,sizeof(data),&bytes,NULL)); CloseHandle(file);
    assert(bytes==21&&memcmp(data,"preserve damaged file",21)==0); assert(DeleteFileW(path));

    /* Exact 5h/1d/3d UTC boundaries: keep equality, use last occurrence. */
    { const int hours[]={5,24,72};const int64_t clock=2000000000;
      for(size_t i=0;i<3;i++) {
        int64_t cutoff=clock-(int64_t)hours[i]*3600;
        s=kp_store_open(path,error,sizeof(error));CHECK(s);
        CHECK(kp_store_load_settings(s,&settings,error,sizeof(error)));
        assert(settings.retention_hours==24);
        settings.retention_hours=hours[i];CHECK(kp_store_save_settings(s,&settings,error,sizeof(error)));
        a=record(KP_LOG_NORMAL,"old",cutoff-100,cutoff-1);CHECK(kp_store_put_log(s,&a,error,sizeof(error)));
        b=record(KP_LOG_SUSPICIOUS,"equal",cutoff-100,cutoff);CHECK(kp_store_put_log(s,&b,error,sizeof(error)));
        c=record(KP_LOG_SYSTEM,"new",cutoff+1,cutoff+1);CHECK(kp_store_put_log(s,&c,error,sizeof(error)));
        CHECK(kp_store_count_before(s,cutoff,&count,error,sizeof(error)));assert(count==1);
        CHECK(kp_store_prune(s,cutoff,error,sizeof(error)));
        CHECK(!kp_store_get_log(s,a.id,&result,error,sizeof(error)));
        CHECK(kp_store_get_log(s,b.id,&result,error,sizeof(error)));
        CHECK(kp_store_get_log(s,c.id,&result,error,sizeof(error)));
        kp_store_close(s);s=kp_store_open(path,error,sizeof(error));CHECK(s);
        CHECK(kp_store_load_settings(s,&loaded,error,sizeof(error)));assert(loaded.retention_hours==hours[i]);
        kp_store_close(s);assert(DeleteFileW(path));
      }
    }
    /* Upgrade old databases without shortening retention or losing settings,
       identities, records or record IDs before a user-confirmed change. */
    { const int old_days[]={7,30,90};char sql[1024];
      for(size_t i=0;i<3;i++) {
        s=kp_store_open(path,error,sizeof(error));CHECK(s);
        a=record(KP_LOG_SUSPICIOUS,"legacy",100,200);CHECK(kp_store_put_log(s,&a,error,sizeof(error)));
        kp_store_close(s);
        snprintf(sql,sizeof(sql),"DROP TABLE settings;CREATE TABLE settings(id INTEGER PRIMARY KEY,version INTEGER,notifications INTEGER,autostart INTEGER,sensitivity INTEGER,retention_days INTEGER);"
            "INSERT INTO settings VALUES(1,1,0,0,2,%d);INSERT INTO allowed_devices VALUES(0,'old-exact-id','Legacy keyboard',123);PRAGMA user_version=1;",old_days[i]);
        external_sql(path,sql);
        s=kp_store_open(path,error,sizeof(error));CHECK(s);
        CHECK(kp_store_load_settings(s,&settings,error,sizeof(error)));
        assert(settings.retention_hours==old_days[i]*24&&settings.notifications==0&&settings.sensitivity==KP_HIGH);
        assert(settings.allowed_count==1&&!strcmp(settings.allowed[0].stable_id,"old-exact-id"));
        CHECK(kp_store_get_log(s,a.id,&result,error,sizeof(error)));assert(result.id==a.id&&result.last_utc==200);
        settings.notifications=1;CHECK(kp_store_save_settings(s,&settings,error,sizeof(error)));
        settings.retention_hours=24;CHECK(kp_store_save_settings(s,&settings,error,sizeof(error)));
        settings.retention_hours=720;CHECK(!kp_store_save_settings(s,&settings,error,sizeof(error)));
        kp_store_close(s);s=kp_store_open(path,error,sizeof(error));CHECK(s);
        CHECK(kp_store_load_settings(s,&loaded,error,sizeof(error)));assert(loaded.retention_hours==24&&loaded.allowed_count==1);
        kp_store_close(s);assert(DeleteFileW(path));
      }
    }
    /* A corrupt legacy snapshot must not be partly migrated or overwritten. */
    s=kp_store_open(path,error,sizeof(error));CHECK(s);kp_store_close(s);
    external_sql(path,"DROP TABLE settings;CREATE TABLE settings(id INTEGER PRIMARY KEY,version INTEGER,notifications INTEGER,autostart INTEGER,sensitivity INTEGER,retention_days INTEGER);INSERT INTO settings VALUES(1,1,1,0,1,8);PRAGMA user_version=1;");
    CHECK(!kp_store_open(path,error,sizeof(error)));
    external_sql(path,"UPDATE settings SET retention_days=30;"); /* original column still exists after rollback */
    s=kp_store_open(path,error,sizeof(error));CHECK(s);
    CHECK(kp_store_load_settings(s,&loaded,error,sizeof(error)));assert(loaded.retention_hours==720);
    kp_store_close(s);assert(DeleteFileW(path));
    puts("store: persistence, filters, retention, atomic rollback, validation, deletion and threads passed");
    return 0;
}
