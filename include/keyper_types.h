#ifndef KEYPER_TYPES_H
#define KEYPER_TYPES_H
#include <stdint.h>
#include <stddef.h>
#include <wchar.h>

#define KP_ID 512
#define KP_NAME 128
#define KP_TEXT 512
#define KP_MAX_DEVICES 32
#define KP_MAX_ALLOWED 64
#define KP_MAX_WINDOW 512
#define KP_PAGE_SIZE 50
#define KP_RETENTION_DEFAULT_HOURS 24
/* Only these values can be newly selected. Old DB values 168/720/2160
   hours may remain until the user confirms a shorter retention period. */
static inline int kp_retention_supported(int hours) {
    return hours==5 || hours==24 || hours==72;
}

typedef enum { KP_WAITING, KP_NORMAL, KP_SUSPICIOUS, KP_EXCLUDED, KP_STOPPED, KP_ERROR } KpDeviceState;
typedef enum { KP_PREPARING, KP_ACTIVE, KP_PAUSED, KP_PROTECTION_ERROR } KpProtection;
typedef enum { KP_LOW, KP_MEDIUM, KP_HIGH } KpSensitivity;
typedef enum { KP_LOG_ALL=-1, KP_LOG_NORMAL, KP_LOG_SUSPICIOUS, KP_LOG_SYSTEM, KP_LOG_ERROR } KpLogKind;
typedef enum { KP_AI_UNAVAILABLE, KP_AI_DEMO, KP_AI_ONNX } KpAiMode;

/* UTF-8 strings; timestamps from collector are monotonic microseconds. */
typedef struct {
    uint32_t schema_version;
    uint64_t session_id;
    char device_id[KP_ID];
    uint64_t sequence_no;
    uint64_t timestamp_us;
    uint16_t key_code;
    uint8_t key_action; /* 1 = down (including repeat), 0 = up */
} KpInputEvent;

typedef struct {
    char stable_id[KP_ID];
    char name[KP_NAME];
    int64_t added_utc;
} KpAllowed;
typedef struct {
    int notifications;
    int autostart;
    KpSensitivity sensitivity;
    int retention_hours; /* 5 hours / 24 hours (1 day) / 72 hours (3 days) */
    size_t allowed_count;
    KpAllowed allowed[KP_MAX_ALLOWED];
} KpSettings;

typedef struct {
    uint64_t id;
    KpLogKind kind;
    char device_id[KP_ID];
    char device_name[KP_NAME];
    int64_t first_utc, last_utc;
    uint64_t window_id, start_us, end_us, window_count;
    double peak_score, threshold;
    KpSensitivity sensitivity;
    char model_version[64], preprocess_version[64];
    char summary[KP_TEXT];
    int active;
} KpLog;
typedef struct {
    KpLogKind kind;
    char device_search[KP_NAME];
    int64_t from_utc, to_utc; /* 0 = no bound, inclusive */
    size_t offset, limit;
} KpLogFilter;
typedef struct {
    KpLog rows[KP_PAGE_SIZE];
    size_t count;
    uint64_t total, counts[4]; /* counts ignore kind but honor name/date */
} KpLogPage;

typedef struct {
    char id[KP_ID], stable_id[KP_ID], name[KP_NAME];
    int connected;
    KpDeviceState state;
    int has_score;
    double score;
    int64_t last_analysis_utc;
    char error[KP_TEXT];
} KpDeviceView;
typedef struct {
    KpProtection protection;
    KpAiMode ai_mode;
    int input_ready;
    uint64_t completed_windows, suspicious_events, received_events, dropped_events, lost_logs;
    int64_t last_analysis_utc;
    KpDeviceView devices[KP_MAX_DEVICES];
    size_t device_count;
    KpSettings settings;
    char model_status[KP_TEXT], error[KP_TEXT];
    uint64_t command_serial;
    char command_status[KP_TEXT];
} KpSnapshot;
typedef struct {
    uint64_t log_id;
    char device_id[KP_ID], device_name[KP_NAME];
    int64_t utc;
    double score;
} KpAlert;

#endif
