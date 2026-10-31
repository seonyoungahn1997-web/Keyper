#ifndef KEYPER_STORE_H
#define KEYPER_STORE_H
#include "keyper_types.h"
typedef struct KpStore KpStore;
/* Each call is thread safe. Errors are UTF-8 and zero-terminated. */
KpStore *kp_store_open(const wchar_t *path, char *error, size_t cap);
void kp_store_close(KpStore *store);
void kp_settings_defaults(KpSettings *settings);
int kp_store_load_settings(KpStore *store, KpSettings *settings, char *error, size_t cap);
int kp_store_save_settings(KpStore *store, const KpSettings *settings, char *error, size_t cap);
/* id=0 inserts and fills id; id!=0 updates/upserts the same logical event. */
int kp_store_put_log(KpStore *store, KpLog *log, char *error, size_t cap);
int kp_store_query(KpStore *store, const KpLogFilter *filter, KpLogPage *page, char *error, size_t cap);
int kp_store_get_log(KpStore *store, uint64_t id, KpLog *log, char *error, size_t cap);
int kp_store_delete_logs(KpStore *store, char *error, size_t cap);
int kp_store_count_before(KpStore *store, int64_t cutoff, uint64_t *count, char *error, size_t cap);
int kp_store_prune(KpStore *store, int64_t cutoff, char *error, size_t cap);
#endif
