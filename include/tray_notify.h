#ifndef KEYPER_TRAY_NOTIFY_H
#define KEYPER_TRAY_NOTIFY_H
#include <windows.h>
#include <shellapi.h>
#include "keyper_types.h"

typedef struct KpTray KpTray;
typedef struct {
    BOOL (WINAPI *notify)(DWORD, PNOTIFYICONDATAW);
    ULONGLONG (WINAPI *ticks)(void);
} KpTrayHooks; /* NULL uses real Windows APIs; hooks are for unit tests. */
enum { KP_TRAY_NONE, KP_TRAY_OPEN_APP, KP_TRAY_OPEN_LOG };
KpTray *kp_tray_create(HWND window, UINT callback, const KpTrayHooks *hooks, char *error, size_t cap);
int kp_tray_notify(KpTray *tray, const KpAlert *alert, int demo, char *error, size_t cap);
int kp_tray_handle(KpTray *tray, WPARAM wp, LPARAM lp, uint64_t *log_id);
void kp_tray_sync(KpTray *tray, const KpSnapshot *snapshot);
void kp_tray_tick(KpTray *tray);
int kp_tray_is_ready(const KpTray *tray);
int kp_tray_recreate(KpTray *tray, char *error, size_t cap);
void kp_tray_destroy(KpTray *tray);
#endif
