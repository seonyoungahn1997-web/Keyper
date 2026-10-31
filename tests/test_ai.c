#include "keyper_ai.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *valid_contract =
    "contract_version=1\nconfirmed=1\nmodel_version=test-fixture-v1\n"
    "preprocess_version=delta_action_v1\nstate_mode=stateless\n"
    "input_name=events\noutput_name=risk_score\ninput_dtype=float32\noutput_dtype=float32\n"
    "input_shape=1,32,2\noutput_shape=1,1\nwindow_size=32\nstride=16\n"
    "max_gap_us=3000000\nfeature_order=delta_ms,key_action\ndelta_scale_ms=100\n"
    "first_delta=zero\nkey_down=1\nkey_up=0\nrepeat_policy=keep\nmissing_policy=reject\n"
    "score_transform=identity\nthreshold_low=0.85\nthreshold_medium=0.70\nthreshold_high=0.55\n";

static void write_contract(const char *text) {
    FILE *file = fopen("build/test-ai-contract.tmp", "wb");
    assert(file);
    assert(fwrite(text, 1, strlen(text), file) == strlen(text));
    assert(fclose(file) == 0);
}

static void contract_error(const char *text, const char *expected) {
    char error[512];
    KpAi *ai;
    write_contract(text);
    ai = kp_ai_open(KP_AI_ONNX, L"build/does-not-exist-test.onnx", L"build/test-ai-contract.tmp", error, sizeof(error));
    assert(!ai);
    if (!strstr(error, expected)) {
        fprintf(stderr, "Expected '%s'; got '%s'\n", expected, error);
        abort();
    }
}

static void changed_contract(const char *from, const char *to, const char *expected) {
    char text[4096];
    const char *pos = strstr(valid_contract, from);
    size_t prefix;
    assert(pos);
    prefix = (size_t)(pos - valid_contract);
    assert(prefix + strlen(to) + strlen(pos + strlen(from)) < sizeof(text));
    memcpy(text, valid_contract, prefix);
    strcpy(text + prefix, to);
    strcat(text, pos + strlen(from));
    contract_error(text, expected);
}

static void make_events(KpInputEvent *events, uint64_t interval) {
    size_t i;
    memset(events, 0, 32 * sizeof(*events));
    for (i = 0; i < 32; ++i) {
        events[i].schema_version = 1;
        events[i].session_id = 42;
        strcpy(events[i].device_id, "test-keyboard");
        events[i].sequence_no = i + 1;
        events[i].timestamp_us = 1000 + i * interval;
        events[i].key_code = 30;
        events[i].key_action = (uint8_t)(i % 2);
    }
}

int main(void) {
    char error[512], text[4096];
    KpAi *ai;
    KpInputEvent events[32];
    const KpAiContract *contract;
    double fast, slow, score;

    assert(!kp_ai_open(KP_AI_UNAVAILABLE, NULL, NULL, error, sizeof(error)));
    assert(strstr(error, "not ready"));
    assert(!kp_ai_open((KpAiMode)100, NULL, NULL, error, sizeof(error)));
    assert(!kp_ai_contract(NULL));
    kp_ai_close(NULL);
    ai = kp_ai_open(KP_AI_DEMO, NULL, NULL, error, sizeof(error));
    assert(ai && !error[0]);
    contract = kp_ai_contract(ai);
    assert(contract->window_size == 32 && contract->stride == 16);
    assert(strstr(contract->model_version, "DEMO"));
    assert(contract->thresholds[0] >= contract->thresholds[1] && contract->thresholds[1] >= contract->thresholds[2]);
    make_events(events, 2000);
    assert(kp_ai_predict(ai, events, 32, &fast, error, sizeof(error)));
    assert(fabs(fast - (1.0 / 1.1)) < 1e-12);
    make_events(events, 300000);
    assert(kp_ai_predict(ai, events, 32, &slow, error, sizeof(error)));
    assert(fast > slow && slow >= 0 && fast <= 1);
    score = -9;
    assert(!kp_ai_predict(ai, events, 31, &score, error, sizeof(error)) && score == -9);
    assert(!kp_ai_predict(ai, NULL, 32, &score, error, sizeof(error)));
    assert(!kp_ai_predict(NULL, events, 32, &score, error, sizeof(error)));
    make_events(events, 0);
    assert(kp_ai_predict(ai, events, 32, &score, error, sizeof(error)) && score == 1);

    make_events(events, 2000); events[15].schema_version = 2;
    assert(!kp_ai_predict(ai, events, 32, &score, error, sizeof(error)));
    make_events(events, 2000); events[15].session_id = 99;
    assert(!kp_ai_predict(ai, events, 32, &score, error, sizeof(error)));
    make_events(events, 2000); strcpy(events[15].device_id, "different-device");
    assert(!kp_ai_predict(ai, events, 32, &score, error, sizeof(error)));
    make_events(events, 2000); memset(events[0].device_id, 'x', sizeof(events[0].device_id));
    assert(!kp_ai_predict(ai, events, 32, &score, error, sizeof(error)));
    make_events(events, 2000); events[0].device_id[0] = 0;
    assert(!kp_ai_predict(ai, events, 32, &score, error, sizeof(error)));
    make_events(events, 2000); events[15].key_action = 2;
    assert(!kp_ai_predict(ai, events, 32, &score, error, sizeof(error)));
    make_events(events, 2000); events[15].sequence_no++;
    assert(!kp_ai_predict(ai, events, 32, &score, error, sizeof(error)));
    make_events(events, 2000); events[15].timestamp_us = 0;
    assert(!kp_ai_predict(ai, events, 32, &score, error, sizeof(error)));
    make_events(events, 3000001);
    assert(!kp_ai_predict(ai, events, 32, &score, error, sizeof(error)));
    make_events(events, 3000000);
    assert(kp_ai_predict(ai, events, 32, &score, error, sizeof(error)));
    kp_ai_close(ai);

    assert(!kp_ai_open(KP_AI_ONNX, NULL, NULL, error, sizeof(error)) && strstr(error, "contract path"));
#ifdef KP_WITH_ONNX
    contract_error(valid_contract, "model file");
#else
    contract_error(valid_contract, "KP_WITH_ONNX");
#endif
    changed_contract("confirmed=1", "confirmed=0", "UNCONFIRMED");
    changed_contract("confirmed=1", "confirmed=yes", "confirmed must");
    changed_contract("contract_version=1", "contract_version=2", "contract_version");
    changed_contract("state_mode=stateless", "state_mode=external", "External recurrent state");
    changed_contract("input_shape=1,32,2", "input_shape=1,64,2", "dimensions must be fixed");
    changed_contract("input_shape=1,32,2", "input_shape=1,-1,2", "dimensions must be fixed");
    changed_contract("input_dtype=float32", "input_dtype=float64", "float32");
    changed_contract("output_shape=1,1", "output_shape=1,2", "output [1,1]");
    changed_contract("window_size=32", "window_size=1", "Invalid window_size");
    changed_contract("window_size=32", "window_size=18446744073709551616", "Invalid window_size");
    changed_contract("stride=16", "stride=33", "Invalid window_size");
    changed_contract("max_gap_us=3000000", "max_gap_us=-1", "Invalid window_size");
    changed_contract("max_gap_us=3000000", "max_gap_us=1.5", "Invalid window_size");
    changed_contract("max_gap_us=3000000", "max_gap_us=0", "Invalid window_size");
    changed_contract("delta_scale_ms=100", "delta_scale_ms=0", "positive");
    changed_contract("delta_scale_ms=100", "delta_scale_ms=nan", "positive");
    changed_contract("threshold_low=0.85", "threshold_low=0.5", "Thresholds");
    changed_contract("threshold_high=0.55", "threshold_high=-0.1", "Thresholds");
    changed_contract("threshold_low=0.85", "threshold_low=1.1", "Thresholds");
    changed_contract("threshold_low=0.85", "threshold_low=inf", "Thresholds");
    changed_contract("score_transform=identity", "score_transform=softmax", "score_transform");
    changed_contract("first_delta=zero", "first_delta=previous", "preprocessing");
    changed_contract("repeat_policy=keep", "repeat_policy=drop", "preprocessing");
    changed_contract("feature_order=delta_ms,key_action", "feature_order=key_action,delta_ms", "preprocessing");
    changed_contract("stride=16\n", "", "Missing contract field: stride");
    changed_contract("stride=16", "stride=", "Invalid, duplicate, or unknown");
    snprintf(text, sizeof(text), "%sstride=16\n", valid_contract);
    contract_error(text, "duplicate");
    snprintf(text, sizeof(text), "%sunknown=1\n", valid_contract);
    contract_error(text, "unknown");
    snprintf(text, sizeof(text), "%s[model]\n", valid_contract);
    contract_error(text, "key=value");
    assert(remove("build/test-ai-contract.tmp") == 0);
    puts("AI contract and demo tests passed.");
    return 0;
}
