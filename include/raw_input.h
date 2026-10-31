#ifndef KEYPER_RAW_INPUT_H
#define KEYPER_RAW_INPUT_H
#include <windows.h>
#include "keyper.h"
typedef struct KpRawInput KpRawInput;
KpRawInput *kp_raw_start(HWND target, KpApp *app, char *error, size_t cap);
void kp_raw_message(KpRawInput *raw, UINT message, WPARAM wp, LPARAM lp);
void kp_raw_stop(KpRawInput *raw);
#endif
