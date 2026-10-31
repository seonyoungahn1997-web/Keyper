#ifndef KEYPER_AI_H
#define KEYPER_AI_H
#include "keyper_types.h"
typedef struct KpAi KpAi;
typedef struct {
    size_t window_size, stride;
    uint64_t max_gap_us;
    double thresholds[3]; /* low, medium, high */
    char model_version[64], preprocess_version[64];
} KpAiContract;
/* ONNX requires explicit contract; never silently falls back to demo. */
KpAi *kp_ai_open(KpAiMode mode, const wchar_t *model_path, const wchar_t *contract_path, char *error, size_t cap);
void kp_ai_close(KpAi *ai);
const KpAiContract *kp_ai_contract(const KpAi *ai);
int kp_ai_predict(KpAi *ai, const KpInputEvent *events, size_t count, double *score, char *error, size_t cap);
#endif
