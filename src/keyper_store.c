#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "keyper_store.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>
#include <math.h>

/* The Windows system SQLite ABI is loaded from System32 only. No SQL engine,
   header or binary is copied into the project. All SQL parameters are bound. */
typedef struct sqlite3 sqlite3;
typedef struct sqlite3_stmt sqlite3_stmt;
typedef long long sqlite3_int64;
enum { SQL_OK=0, SQL_INTEGER=1, SQL_FLOAT=2, SQL_TEXT=3,
       SQL_ROW=100, SQL_DONE=101, SQL_READWRITE=2, SQL_CREATE=4,
       SQL_FULLMUTEX=0x10000 };
typedef struct {
    int (__cdecl *open_v2)(const char *, sqlite3 **, int, const char *);
    int (__cdecl *close)(sqlite3 *);
    const char *(__cdecl *errmsg)(sqlite3 *);
    int (__cdecl *exec)(sqlite3 *, const char *, void *, void *, char **);
    int (__cdecl *prepare_v2)(sqlite3 *, const char *, int, sqlite3_stmt **, const char **);
    int (__cdecl *step)(sqlite3_stmt *);
    int (__cdecl *finalize)(sqlite3_stmt *);
    int (__cdecl *bind_int64)(sqlite3_stmt *, int, sqlite3_int64);
    int (__cdecl *bind_double)(sqlite3_stmt *, int, double);
    int (__cdecl *bind_text)(sqlite3_stmt *, int, const char *, int, void (__cdecl *)(void *));
    int (__cdecl *bind_null)(sqlite3_stmt *, int);
    sqlite3_int64 (__cdecl *column_int64)(sqlite3_stmt *, int);
    double (__cdecl *column_double)(sqlite3_stmt *, int);
    const unsigned char *(__cdecl *column_text)(sqlite3_stmt *, int);
    int (__cdecl *column_bytes)(sqlite3_stmt *, int);
    int (__cdecl *column_type)(sqlite3_stmt *, int);
    sqlite3_int64 (__cdecl *last_insert_rowid)(sqlite3 *);
    int (__cdecl *busy_timeout)(sqlite3 *, int);
} SqlApi;
struct KpStore { HMODULE dll; SqlApi sql; sqlite3 *db; CRITICAL_SECTION lock; int schema_version; };

static void err(char *out, size_t cap, const char *fmt, ...) {
    if (out && cap) { va_list args; va_start(args,fmt); vsnprintf(out,cap,fmt,args); va_end(args); out[cap-1]=0; }
}
static void clear_error(char *out,size_t cap) { if(out&&cap) out[0]=0; }
static int db_error(KpStore *s,char *out,size_t cap,const char *action) {
    err(out,cap,"%s: %s",action,s->db?s->sql.errmsg(s->db):"SQLite unavailable"); return 0;
}
static int execute(KpStore *s,const char *sql,char *out,size_t cap) {
    return s->sql.exec(s->db,sql,NULL,NULL,NULL)==SQL_OK ? 1 : db_error(s,out,cap,"Database operation failed");
}
static int prepare(KpStore *s,const char *sql,sqlite3_stmt **q,char *out,size_t cap) {
    return s->sql.prepare_v2(s->db,sql,-1,q,NULL)==SQL_OK ? 1 : db_error(s,out,cap,"Database statement failed");
}
static int done(KpStore *s,sqlite3_stmt *q,char *out,size_t cap) {
    return s->sql.step(q)==SQL_DONE ? 1 : db_error(s,out,cap,"Database write failed");
}
static int text_valid(const char *s,size_t cap) {
    return memchr(s,0,cap)!=NULL && MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s,-1,NULL,0)>0;
}
static int integer_column(KpStore *s,sqlite3_stmt *q,int n,int64_t *v) {
    if(s->sql.column_type(q,n)!=SQL_INTEGER) return 0;
    *v=(int64_t)s->sql.column_int64(q,n); return 1;
}
static int string_column(KpStore *s,sqlite3_stmt *q,int n,char *dest,size_t cap) {
    int len;
    const unsigned char *p;
    if(s->sql.column_type(q,n)!=SQL_TEXT) return 0;
    p=s->sql.column_text(q,n); len=s->sql.column_bytes(q,n);
    if(!p || len<0 || (size_t)len>=cap || memchr(p,0,(size_t)len)) return 0;
    memcpy(dest,p,(size_t)len); dest[len]=0;
    return text_valid(dest,cap);
}
static int bind_text(KpStore *s,sqlite3_stmt *q,int n,const char *v) {
    /* SQLITE_STATIC is safe: all callers keep the source alive through finalize. */
    return s->sql.bind_text(q,n,v,-1,NULL)==SQL_OK;
}
static int bind_int(KpStore *s,sqlite3_stmt *q,int n,int64_t v) {
    return s->sql.bind_int64(q,n,(sqlite3_int64)v)==SQL_OK;
}
void kp_settings_defaults(KpSettings *s) {
    if(!s) return;
    memset(s,0,sizeof(*s)); s->notifications=1; s->sensitivity=KP_MEDIUM; s->retention_hours=KP_RETENTION_DEFAULT_HOURS;
}
static int retained_legacy_hours(int hours) { return hours==168 || hours==720 || hours==2160; }
static int valid_settings(const KpSettings *s,char *out,size_t cap) {
    size_t i,j;
    if(!s || (s->notifications!=0&&s->notifications!=1) || (s->autostart!=0&&s->autostart!=1) ||
       s->sensitivity<KP_LOW || s->sensitivity>KP_HIGH ||
       (!kp_retention_supported(s->retention_hours)&&!retained_legacy_hours(s->retention_hours)) || s->allowed_count>KP_MAX_ALLOWED) {
        err(out,cap,"Invalid settings values"); return 0;
    }
    for(i=0;i<s->allowed_count;i++) {
        if(!text_valid(s->allowed[i].stable_id,KP_ID)||!s->allowed[i].stable_id[0]||
           !text_valid(s->allowed[i].name,KP_NAME)||s->allowed[i].added_utc<0) {
            err(out,cap,"Invalid allowed device identity or timestamp"); return 0;
        }
        for(j=0;j<i;j++) if(strcmp(s->allowed[i].stable_id,s->allowed[j].stable_id)==0) {
            err(out,cap,"Duplicate allowed device identity"); return 0;
        }
    }
    return 1;
}

/* Called under lock and inside a read/write transaction. Output is assigned
   only after every persisted row has passed validation. */
static int load_settings_locked(KpStore *s,KpSettings *dest,char *out,size_t cap) {
    sqlite3_stmt *q=NULL;
    KpSettings tmp;
    int64_t v[6]; int rc,ok=0;
    kp_settings_defaults(&tmp);
    if(!prepare(s,s->schema_version==1 ?
        "SELECT id,version,notifications,autostart,sensitivity,retention_days FROM settings" :
        "SELECT id,version,notifications,autostart,sensitivity,retention_hours FROM settings",&q,out,cap)) goto end;
    if(s->sql.step(q)!=SQL_ROW) goto corrupt;
    for(int i=0;i<6;i++) if(!integer_column(s,q,i,&v[i])) goto corrupt;
    if(v[0]!=1 || v[1]!=s->schema_version || v[2]<0||v[2]>1 || v[3]<0||v[3]>1 || v[4]<KP_LOW||v[4]>KP_HIGH) goto corrupt;
    if(s->schema_version==1) {
        if(v[5]!=7&&v[5]!=30&&v[5]!=90) goto corrupt;
        v[5]*=24;
    } else if(v[5]!=5&&v[5]!=24&&v[5]!=72&&v[5]!=168&&v[5]!=720&&v[5]!=2160) goto corrupt;
    tmp.notifications=(int)v[2]; tmp.autostart=(int)v[3]; tmp.sensitivity=(KpSensitivity)v[4]; tmp.retention_hours=(int)v[5];
    if(s->sql.step(q)!=SQL_DONE) goto corrupt;
    s->sql.finalize(q); q=NULL;
    if(!prepare(s,"SELECT position,stable_id,name,added_utc FROM allowed_devices ORDER BY position",&q,out,cap)) goto end;
    while((rc=s->sql.step(q))==SQL_ROW) {
        KpAllowed *a;
        if(tmp.allowed_count>=KP_MAX_ALLOWED || !integer_column(s,q,0,&v[0]) || v[0]!=(int64_t)tmp.allowed_count) goto corrupt;
        a=&tmp.allowed[tmp.allowed_count++];
        if(!string_column(s,q,1,a->stable_id,sizeof(a->stable_id)) || !string_column(s,q,2,a->name,sizeof(a->name)) ||
           !integer_column(s,q,3,&a->added_utc)) goto corrupt;
    }
    if(rc!=SQL_DONE) { db_error(s,out,cap,"Reading allowed devices failed"); goto end; }
    if(!valid_settings(&tmp,out,cap)) goto end;
    *dest=tmp; ok=1; goto end;
corrupt:
    err(out,cap,"Saved settings are damaged or unsupported; existing data was preserved");
end:
    if(q) s->sql.finalize(q);
    return ok;
}

KpStore *kp_store_open(const wchar_t *path,char *out,size_t cap) {
    KpStore *s=NULL; char *utf8=NULL; int n,rc; int64_t version=0,tables=0; sqlite3_stmt *q=NULL;
    const char *schema=
        "CREATE TABLE settings(id INTEGER PRIMARY KEY CHECK(id=1),version INTEGER NOT NULL,notifications INTEGER NOT NULL,"
        "autostart INTEGER NOT NULL,sensitivity INTEGER NOT NULL,retention_hours INTEGER NOT NULL);"
        "INSERT INTO settings VALUES(1,2,1,0,1,24);"
        "CREATE TABLE allowed_devices(position INTEGER PRIMARY KEY,stable_id TEXT NOT NULL UNIQUE COLLATE BINARY,name TEXT NOT NULL,added_utc INTEGER NOT NULL);"
        "CREATE TABLE logs(id INTEGER PRIMARY KEY AUTOINCREMENT,kind INTEGER NOT NULL,device_id TEXT NOT NULL,device_name TEXT NOT NULL,"
        "first_utc INTEGER NOT NULL,last_utc INTEGER NOT NULL,window_id INTEGER NOT NULL,start_us INTEGER NOT NULL,end_us INTEGER NOT NULL,"
        "window_count INTEGER NOT NULL,peak_score REAL NOT NULL,threshold REAL NOT NULL,sensitivity INTEGER NOT NULL,model_version TEXT NOT NULL,"
        "preprocess_version TEXT NOT NULL,summary TEXT NOT NULL,active INTEGER NOT NULL);"
        "CREATE INDEX logs_recent ON logs(last_utc DESC,id DESC);PRAGMA user_version=2;";
    clear_error(out,cap);
    if(!path || !*path || !(n=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,path,-1,NULL,0,NULL,NULL))) {
        err(out,cap,"Invalid database path"); return NULL;
    }
    s=(KpStore *)calloc(1,sizeof(*s)); utf8=(char *)malloc((size_t)n);
    if(!s||!utf8) { err(out,cap,"Not enough memory for database"); free(s); free(utf8); return NULL; }
    InitializeCriticalSection(&s->lock);
    s->dll=LoadLibraryExW(L"winsqlite3.dll",NULL,LOAD_LIBRARY_SEARCH_SYSTEM32);
    if(!s->dll) { err(out,cap,"Cannot load Windows system SQLite (Windows error %lu)",(unsigned long)GetLastError()); goto fail; }
#define LOAD(member) do { FARPROC p=GetProcAddress(s->dll,"sqlite3_" #member); if(!p) { err(out,cap,"Missing system SQLite function: %s",#member); goto fail; } memcpy(&s->sql.member,&p,sizeof(p)); } while(0)
    LOAD(open_v2); LOAD(close); LOAD(errmsg); LOAD(exec); LOAD(prepare_v2); LOAD(step); LOAD(finalize);
    LOAD(bind_int64); LOAD(bind_double); LOAD(bind_text); LOAD(bind_null); LOAD(column_int64); LOAD(column_double);
    LOAD(column_text); LOAD(column_bytes); LOAD(column_type); LOAD(last_insert_rowid); LOAD(busy_timeout);
#undef LOAD
    WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,path,-1,utf8,n,NULL,NULL);
    rc=s->sql.open_v2(utf8,&s->db,SQL_READWRITE|SQL_CREATE|SQL_FULLMUTEX,NULL); free(utf8); utf8=NULL;
    if(rc!=SQL_OK) { db_error(s,out,cap,"Cannot open database"); goto fail; }
    if(s->sql.busy_timeout(s->db,3000)!=SQL_OK) { db_error(s,out,cap,"Cannot configure database timeout"); goto fail; }
    /* Integrity/version checks precede any schema write. Never delete/recreate
       an unreadable database or reinterpret another application's database. */
    if(!prepare(s,"PRAGMA quick_check",&q,out,cap)) goto fail;
    if(s->sql.step(q)!=SQL_ROW || !s->sql.column_text(q,0) || strcmp((const char *)s->sql.column_text(q,0),"ok")!=0) {
        err(out,cap,"Database integrity check failed; file was preserved"); goto fail;
    }
    s->sql.finalize(q); q=NULL;
    if(!prepare(s,"PRAGMA user_version",&q,out,cap)) goto fail;
    if(s->sql.step(q)!=SQL_ROW || !integer_column(s,q,0,&version)) { err(out,cap,"Cannot read database version"); goto fail; }
    s->sql.finalize(q); q=NULL;
    if(version==0) {
        if(!prepare(s,"SELECT count(*) FROM sqlite_master WHERE type='table' AND name NOT LIKE 'sqlite_%'",&q,out,cap)) goto fail;
        if(s->sql.step(q)!=SQL_ROW || !integer_column(s,q,0,&tables)) { err(out,cap,"Cannot inspect database schema"); goto fail; }
        s->sql.finalize(q); q=NULL;
        if(tables) { err(out,cap,"Unrecognized database schema; file was preserved"); goto fail; }
        if(!execute(s,"BEGIN IMMEDIATE",out,cap)) goto fail;
        if(!execute(s,schema,out,cap)||!execute(s,"COMMIT",out,cap)) { execute(s,"ROLLBACK",NULL,0); goto fail; }
        s->schema_version=2;
    } else if(version==1) {
        KpSettings legacy;
        s->schema_version=1;
        if(!execute(s,"BEGIN IMMEDIATE",out,cap)) goto fail;
        /* Validate before migration, and retain old durations and all logs.
           A shorter duration requires confirmation in the settings screen. */
        if(!load_settings_locked(s,&legacy,out,cap) ||
           !execute(s,"ALTER TABLE settings ADD COLUMN retention_hours INTEGER NOT NULL DEFAULT 24;"
               "UPDATE settings SET retention_hours=retention_days*24,version=2;PRAGMA user_version=2;",out,cap) ||
           !execute(s,"COMMIT",out,cap)) { execute(s,"ROLLBACK",NULL,0); goto fail; }
        s->schema_version=2;
    } else if(version==2) s->schema_version=2;
    else { err(out,cap,"Unsupported database version %lld; file was preserved",(long long)version); goto fail; }
    return s;
fail:
    if(q && s->sql.finalize) s->sql.finalize(q);
    free(utf8); kp_store_close(s); return NULL;
}
void kp_store_close(KpStore *s) {
    if(!s) return;
    /* The owner must join workers before close, as with any handle lifetime. */
    EnterCriticalSection(&s->lock);
    if(s->db && s->sql.close) s->sql.close(s->db);
    LeaveCriticalSection(&s->lock); DeleteCriticalSection(&s->lock);
    if(s->dll) FreeLibrary(s->dll);
    free(s);
}
int kp_store_load_settings(KpStore *s,KpSettings *dest,char *out,size_t cap) {
    int ok=0; KpSettings temp;
    clear_error(out,cap);
    if(!s||!dest) { err(out,cap,"Invalid settings request"); return 0; }
    EnterCriticalSection(&s->lock);
    if(execute(s,"BEGIN",out,cap)) {
        if(load_settings_locked(s,&temp,out,cap) && execute(s,"COMMIT",out,cap)) { *dest=temp; ok=1; }
        else execute(s,"ROLLBACK",NULL,0);
    }
    LeaveCriticalSection(&s->lock); return ok;
}
int kp_store_save_settings(KpStore *s,const KpSettings *settings,char *out,size_t cap) {
    int ok=0; sqlite3_stmt *q=NULL; KpSettings existing;
    clear_error(out,cap);
    if(!s) { err(out,cap,"Database is not open"); return 0; }
    if(!valid_settings(settings,out,cap)) return 0;
    EnterCriticalSection(&s->lock);
    if(!execute(s,"BEGIN IMMEDIATE",out,cap)) goto end;
    /* A failed load is not permission to replace corrupt allow-list rows. */
    if(!load_settings_locked(s,&existing,out,cap)) goto rollback;
    if(!kp_retention_supported(settings->retention_hours) && settings->retention_hours!=existing.retention_hours) {
        err(out,cap,"Only 5, 24 or 72 retention hours can be newly selected"); goto rollback;
    }
    if(!prepare(s,"UPDATE settings SET notifications=?,autostart=?,sensitivity=?,retention_hours=? WHERE id=1",&q,out,cap)) goto rollback;
    if(!bind_int(s,q,1,settings->notifications)||!bind_int(s,q,2,settings->autostart)||!bind_int(s,q,3,settings->sensitivity)||!bind_int(s,q,4,settings->retention_hours)) goto binding;
    if(!done(s,q,out,cap)) goto rollback;
    s->sql.finalize(q); q=NULL;
    if(!execute(s,"DELETE FROM allowed_devices",out,cap)) goto rollback;
    for(size_t i=0;i<settings->allowed_count;i++) {
        if(!prepare(s,"INSERT INTO allowed_devices(position,stable_id,name,added_utc) VALUES(?,?,?,?)",&q,out,cap)) goto rollback;
        if(!bind_int(s,q,1,(int64_t)i)||!bind_text(s,q,2,settings->allowed[i].stable_id)||!bind_text(s,q,3,settings->allowed[i].name)||!bind_int(s,q,4,settings->allowed[i].added_utc)) goto binding;
        if(!done(s,q,out,cap)) goto rollback;
        s->sql.finalize(q); q=NULL;
    }
    if(!execute(s,"COMMIT",out,cap)) goto rollback;
    ok=1; goto end;
binding:
    db_error(s,out,cap,"Binding settings failed");
rollback:
    if(q) { s->sql.finalize(q); q=NULL; }
    execute(s,"ROLLBACK",NULL,0);
end:
    if(q) s->sql.finalize(q);
    LeaveCriticalSection(&s->lock); return ok;
}

static int valid_log(const KpLog *r,char *out,size_t cap) {
    if(!r || r->id>INT64_MAX || r->kind<KP_LOG_NORMAL||r->kind>KP_LOG_ERROR ||
       r->first_utc<0||r->last_utc<r->first_utc || r->start_us>INT64_MAX||r->end_us>INT64_MAX||r->end_us<r->start_us||
       r->window_id>INT64_MAX||r->window_count>INT64_MAX || !isfinite(r->peak_score)||r->peak_score<0||r->peak_score>1||
       !isfinite(r->threshold)||r->threshold<0||r->threshold>1 || r->sensitivity<KP_LOW||r->sensitivity>KP_HIGH ||
       (r->active!=0&&r->active!=1) || !text_valid(r->device_id,sizeof(r->device_id)) ||
       !text_valid(r->device_name,sizeof(r->device_name)) || !text_valid(r->model_version,sizeof(r->model_version)) ||
       !text_valid(r->preprocess_version,sizeof(r->preprocess_version)) || !text_valid(r->summary,sizeof(r->summary))) {
        err(out,cap,"Invalid log record"); return 0;
    }
    return 1;
}
#define LOG_COLUMNS "id,kind,device_id,device_name,first_utc,last_utc,window_id,start_us,end_us,window_count,peak_score,threshold,sensitivity,model_version,preprocess_version,summary,active"
int kp_store_put_log(KpStore *s,KpLog *r,char *out,size_t cap) {
    sqlite3_stmt *q=NULL; int ok=0;
    clear_error(out,cap);
    if(!s) { err(out,cap,"Database is not open"); return 0; }
    if(!valid_log(r,out,cap)) return 0;
    EnterCriticalSection(&s->lock);
    if(!prepare(s,"INSERT INTO logs(" LOG_COLUMNS ") VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?) "
        "ON CONFLICT(id) DO UPDATE SET kind=excluded.kind,device_id=excluded.device_id,device_name=excluded.device_name,"
        "first_utc=excluded.first_utc,last_utc=excluded.last_utc,window_id=excluded.window_id,start_us=excluded.start_us,end_us=excluded.end_us,"
        "window_count=excluded.window_count,peak_score=excluded.peak_score,threshold=excluded.threshold,sensitivity=excluded.sensitivity,"
        "model_version=excluded.model_version,preprocess_version=excluded.preprocess_version,summary=excluded.summary,active=excluded.active",&q,out,cap)) goto end;
    if((r->id ? !bind_int(s,q,1,(int64_t)r->id) : s->sql.bind_null(q,1)!=SQL_OK) ||
       !bind_int(s,q,2,r->kind)||!bind_text(s,q,3,r->device_id)||!bind_text(s,q,4,r->device_name)||
       !bind_int(s,q,5,r->first_utc)||!bind_int(s,q,6,r->last_utc)||!bind_int(s,q,7,(int64_t)r->window_id)||
       !bind_int(s,q,8,(int64_t)r->start_us)||!bind_int(s,q,9,(int64_t)r->end_us)||!bind_int(s,q,10,(int64_t)r->window_count)||
       s->sql.bind_double(q,11,r->peak_score)!=SQL_OK||s->sql.bind_double(q,12,r->threshold)!=SQL_OK||
       !bind_int(s,q,13,r->sensitivity)||!bind_text(s,q,14,r->model_version)||!bind_text(s,q,15,r->preprocess_version)||
       !bind_text(s,q,16,r->summary)||!bind_int(s,q,17,r->active)) { db_error(s,out,cap,"Binding log failed"); goto end; }
    if(!done(s,q,out,cap)) goto end;
    if(!r->id) r->id=(uint64_t)s->sql.last_insert_rowid(s->db);
    ok=1;
end:
    if(q) s->sql.finalize(q);
    LeaveCriticalSection(&s->lock); return ok;
}
static int read_log(KpStore *s,sqlite3_stmt *q,KpLog *r,char *out,size_t cap) {
    int64_t v[17]={0}; const int cols[]={0,1,4,5,6,7,8,9,12,16};
    memset(r,0,sizeof(*r));
    for(size_t i=0;i<sizeof(cols)/sizeof(cols[0]);i++) if(!integer_column(s,q,cols[i],&v[cols[i]])) goto corrupt;
    if(v[0]<=0||v[1]<KP_LOG_NORMAL||v[1]>KP_LOG_ERROR||v[6]<0||v[7]<0||v[8]<0||v[9]<0||
       v[12]<KP_LOW||v[12]>KP_HIGH||(v[16]!=0&&v[16]!=1)) goto corrupt;
    r->id=(uint64_t)v[0]; r->kind=(KpLogKind)v[1]; r->first_utc=v[4]; r->last_utc=v[5]; r->window_id=(uint64_t)v[6];
    r->start_us=(uint64_t)v[7]; r->end_us=(uint64_t)v[8]; r->window_count=(uint64_t)v[9]; r->sensitivity=(KpSensitivity)v[12]; r->active=(int)v[16];
    for(int i=10;i<=11;i++) if(s->sql.column_type(q,i)!=SQL_FLOAT && s->sql.column_type(q,i)!=SQL_INTEGER) goto corrupt;
    r->peak_score=s->sql.column_double(q,10); r->threshold=s->sql.column_double(q,11);
    if(!string_column(s,q,2,r->device_id,sizeof(r->device_id))||!string_column(s,q,3,r->device_name,sizeof(r->device_name))||
       !string_column(s,q,13,r->model_version,sizeof(r->model_version))||!string_column(s,q,14,r->preprocess_version,sizeof(r->preprocess_version))||
       !string_column(s,q,15,r->summary,sizeof(r->summary))||!valid_log(r,NULL,0)) goto corrupt;
    return 1;
corrupt:
    err(out,cap,"Stored log record is damaged; database was preserved"); return 0;
}
static int bind_filter(KpStore *s,sqlite3_stmt *q,const KpLogFilter *f) {
    return bind_text(s,q,1,f->device_search)&&bind_int(s,q,2,f->from_utc)&&bind_int(s,q,3,f->to_utc);
}
#define FILTER_WHERE " WHERE (?1='' OR instr(lower(device_name),lower(?1))>0 OR instr(lower(device_id),lower(?1))>0) AND (?2=0 OR last_utc>=?2) AND (?3=0 OR last_utc<=?3)"
int kp_store_query(KpStore *s,const KpLogFilter *f,KpLogPage *page,char *out,size_t cap) {
    int ok=0,rc; int64_t kind,count; sqlite3_stmt *q=NULL; KpLogPage *tmp=NULL; size_t limit;
    clear_error(out,cap);
    if(!s||!f||!page||f->kind<KP_LOG_ALL||f->kind>KP_LOG_ERROR||!text_valid(f->device_search,sizeof(f->device_search))||
       f->from_utc<0||f->to_utc<0||(f->from_utc&&f->to_utc&&f->from_utc>f->to_utc)||f->offset>INT64_MAX) {
        err(out,cap,"Invalid log filter"); return 0;
    }
    tmp=(KpLogPage *)calloc(1,sizeof(*tmp));
    if(!tmp) { err(out,cap,"Not enough memory for log query"); return 0; }
    limit=f->limit?f->limit:KP_PAGE_SIZE; if(limit>KP_PAGE_SIZE) limit=KP_PAGE_SIZE;
    EnterCriticalSection(&s->lock);
    if(!execute(s,"BEGIN",out,cap)) goto end;
    if(!prepare(s,"SELECT kind,count(*) FROM logs" FILTER_WHERE " GROUP BY kind",&q,out,cap)) goto rollback;
    if(!bind_filter(s,q,f)) goto binding;
    while((rc=s->sql.step(q))==SQL_ROW) {
        if(!integer_column(s,q,0,&kind)||kind<KP_LOG_NORMAL||kind>KP_LOG_ERROR||!integer_column(s,q,1,&count)||count<0) {
            err(out,cap,"Stored log classification is damaged"); goto rollback;
        }
        tmp->counts[kind]=(uint64_t)count;
        if(f->kind==KP_LOG_ALL||f->kind==kind) tmp->total+=(uint64_t)count;
    }
    if(rc!=SQL_DONE) { db_error(s,out,cap,"Counting logs failed"); goto rollback; }
    s->sql.finalize(q); q=NULL;
    if(!prepare(s,"SELECT " LOG_COLUMNS " FROM logs" FILTER_WHERE " AND (?4=-1 OR kind=?4) ORDER BY last_utc DESC,id DESC LIMIT ?5 OFFSET ?6",&q,out,cap)) goto rollback;
    if(!bind_filter(s,q,f)||!bind_int(s,q,4,f->kind)||!bind_int(s,q,5,(int64_t)limit)||!bind_int(s,q,6,(int64_t)f->offset)) goto binding;
    while((rc=s->sql.step(q))==SQL_ROW) {
        if(tmp->count>=KP_PAGE_SIZE||!read_log(s,q,&tmp->rows[tmp->count],out,cap)) goto rollback;
        tmp->count++;
    }
    if(rc!=SQL_DONE) { db_error(s,out,cap,"Reading logs failed"); goto rollback; }
    s->sql.finalize(q); q=NULL;
    if(!execute(s,"COMMIT",out,cap)) goto rollback;
    *page=*tmp; ok=1; goto end;
binding:
    db_error(s,out,cap,"Binding log filter failed");
rollback:
    if(q) { s->sql.finalize(q); q=NULL; }
    execute(s,"ROLLBACK",NULL,0);
end:
    if(q) s->sql.finalize(q);
    LeaveCriticalSection(&s->lock); free(tmp); return ok;
}
int kp_store_get_log(KpStore *s,uint64_t id,KpLog *dest,char *out,size_t cap) {
    int ok=0,rc; sqlite3_stmt *q=NULL; KpLog tmp;
    clear_error(out,cap);
    if(!s||!dest||!id||id>INT64_MAX) { err(out,cap,"Invalid log identity"); return 0; }
    EnterCriticalSection(&s->lock);
    if(!prepare(s,"SELECT " LOG_COLUMNS " FROM logs WHERE id=?",&q,out,cap)) goto end;
    if(!bind_int(s,q,1,(int64_t)id)) { db_error(s,out,cap,"Binding log identity failed"); goto end; }
    rc=s->sql.step(q);
    if(rc==SQL_ROW) { if(read_log(s,q,&tmp,out,cap)) { *dest=tmp; ok=1; } }
    else if(rc==SQL_DONE) err(out,cap,"Log was deleted or does not exist");
    else db_error(s,out,cap,"Reading log failed");
end:
    if(q) s->sql.finalize(q);
    LeaveCriticalSection(&s->lock); return ok;
}
int kp_store_delete_logs(KpStore *s,char *out,size_t cap) {
    int ok; clear_error(out,cap);
    if(!s) { err(out,cap,"Database is not open"); return 0; }
    EnterCriticalSection(&s->lock);
    ok=execute(s,"DELETE FROM logs",out,cap);
    LeaveCriticalSection(&s->lock); return ok;
}
static int retention(KpStore *s,int64_t cutoff,uint64_t *count,int remove,char *out,size_t cap) {
    sqlite3_stmt *q=NULL; int ok=0; int64_t value;
    clear_error(out,cap);
    if(!s||cutoff<0||(!remove&&!count)) { err(out,cap,"Invalid retention request"); return 0; }
    EnterCriticalSection(&s->lock);
    if(!prepare(s,remove?"DELETE FROM logs WHERE last_utc<?":"SELECT count(*) FROM logs WHERE last_utc<?",&q,out,cap)) goto end;
    if(!bind_int(s,q,1,cutoff)) { db_error(s,out,cap,"Binding retention cutoff failed"); goto end; }
    if(remove) ok=done(s,q,out,cap);
    else if(s->sql.step(q)==SQL_ROW&&integer_column(s,q,0,&value)&&value>=0) { *count=(uint64_t)value; ok=1; }
    else db_error(s,out,cap,"Counting retention candidates failed");
end:
    if(q) s->sql.finalize(q);
    LeaveCriticalSection(&s->lock); return ok;
}
int kp_store_count_before(KpStore *s,int64_t cutoff,uint64_t *count,char *out,size_t cap) { return retention(s,cutoff,count,0,out,cap); }
int kp_store_prune(KpStore *s,int64_t cutoff,char *out,size_t cap) { return retention(s,cutoff,NULL,1,out,cap); }
