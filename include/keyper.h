#ifndef KEYPER_H
#define KEYPER_H
#include "keyper_types.h"
typedef struct KpApp KpApp;
typedef struct {
    const wchar_t *database_path;
    KpAiMode mode;
    const wchar_t *model_path;
    const wchar_t *contract_path;
} KpOptions;
/* All APIs can be called from the collector or UI thread. */
KpApp *kp_app_create(const KpOptions *options, char *error, size_t cap);
void kp_app_destroy(KpApp *app);
void kp_app_snapshot(KpApp *app, KpSnapshot *snapshot);
int kp_app_connect(KpApp *app, const char *device_id, const char *stable_id, const char *name);
int kp_app_disconnect(KpApp *app, const char *device_id);
void kp_app_set_input_ready(KpApp *app, int ready);
void kp_app_input_fault(KpApp *app, const char *reason);
int kp_app_submit(KpApp *app, const KpInputEvent *event);
/* Pause/exclude immediately invalidate in-flight inference. Commands return
   accepted (1) / rejected (0). Inspect command_status/serial for completion. */
int kp_app_pause(KpApp *app);
int kp_app_resume(KpApp *app);
int kp_app_set_settings(KpApp *app, const KpSettings *settings);
int kp_app_allow(KpApp *app, const char *device_id, int allowed);
int kp_app_remove_allowed(KpApp *app, const char *stable_id);
int kp_app_delete_logs(KpApp *app);
int kp_app_query_logs(KpApp *app, const KpLogFilter *filter, KpLogPage *page, char *error, size_t cap);
int kp_app_get_log(KpApp *app, uint64_t id, KpLog *log, char *error, size_t cap);
int kp_app_count_expired(KpApp *app, int retention_hours, uint64_t *count, char *error, size_t cap);
int kp_app_pop_alert(KpApp *app, KpAlert *alert);
/* Testing/integration: waits for current queue and inference to finish. */
int kp_app_wait_idle(KpApp *app, unsigned timeout_ms);
#endif
