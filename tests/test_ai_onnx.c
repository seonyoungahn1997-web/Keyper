#include "keyper_ai.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

static KpInputEvent events[32];
static unsigned checks;

static void prediction(const wchar_t *filename, int sigmoid, int expect_ok, double expected) {
    wchar_t model[256];
    char error[512];
    double score = -9;
    KpAi *ai;
    int ok;
    swprintf(model, sizeof(model) / sizeof(model[0]), L"build/onnx-fixtures/%ls", filename);
    ai = kp_ai_open(KP_AI_ONNX, model,
        sigmoid ? L"build/onnx-fixtures/sigmoid.ini" : L"build/onnx-fixtures/identity.ini", error, sizeof(error));
    if (!ai) { fprintf(stderr, "Open failed: %s\n", error); assert(ai); }
    ok = kp_ai_predict(ai, events, 32, &score, error, sizeof(error));
    if (ok != expect_ok) { fprintf(stderr, "Unexpected prediction: %s\n", error); assert(ok == expect_ok); }
    if (ok) assert(fabs(score - expected) < 1e-6);
    else assert(score == -9 && error[0]);
    kp_ai_close(ai);
    ++checks;
}

static void reject(const wchar_t *filename, const char *expected) {
    wchar_t model[256];
    char error[512];
    KpAi *ai;
    swprintf(model, sizeof(model) / sizeof(model[0]), L"build/onnx-fixtures/%ls", filename);
    ai = kp_ai_open(KP_AI_ONNX, model, L"build/onnx-fixtures/identity.ini", error, sizeof(error));
    assert(!ai);
    if (!strstr(error, expected)) { fprintf(stderr, "Expected '%s', got '%s'\n", expected, error); assert(0); }
    ++checks;
}

int main(void) {
    size_t i;
    for (i = 0; i < 32; ++i) {
        events[i].schema_version = 1;
        events[i].session_id = 7;
        strcpy(events[i].device_id, "synthetic-test-device");
        events[i].sequence_no = i + 1;
        events[i].timestamp_us = 1000 + 2000 * i;
        events[i].key_action = (uint8_t)(i % 2);
    }
    /* The real runtime averages the tensor constructed by C preprocessing.
       31 gaps * (2ms / 100ms) + 16 down events, divided by 64 features. */
    prediction(L"mean.onnx", 0, 1, (31 * 0.02 + 16) / 64);
    prediction(L"probability.onnx", 0, 1, 0.75);
    prediction(L"logit.onnx", 1, 1, 0.5);
    prediction(L"large-logit.onnx", 1, 1, 1);
    prediction(L"negative-logit.onnx", 1, 1, 0);
    prediction(L"nan.onnx", 0, 0, 0);
    prediction(L"infinity.onnx", 0, 0, 0);
    prediction(L"range.onnx", 0, 0, 0);
    reject(L"wrong-name.onnx", "name does not match");
    reject(L"wrong-dtype.onnx", "type/rank");
    reject(L"wrong-shape.onnx", "dimensions");
    reject(L"dynamic-shape.onnx", "dimensions");
    reject(L"external-state.onnx", "one input");
    printf("ONNX Runtime integration: %u checks passed (synthetic fixtures only).\n", checks);
    return 0;
}
