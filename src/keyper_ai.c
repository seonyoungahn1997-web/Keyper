#include "keyper_ai.h"
#include <ctype.h>
#include <errno.h>
#include <float.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef KP_WITH_ONNX
#ifndef _WIN32
#error KP_WITH_ONNX currently supports Windows only.
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "keyper_ort.h"
#endif

typedef struct {
    KpAiContract public_contract;
    char input_name[128], output_name[128];
    double delta_scale_ms;
    int sigmoid;
} KpModelContract;

struct KpAi {
    KpAiMode mode;
    KpModelContract contract;
    float input[KP_MAX_WINDOW * 2];
#ifdef KP_WITH_ONNX
    HMODULE dll;
    const OrtApi *ort;
    OrtEnv *env;
    OrtSession *session;
    OrtMemoryInfo *memory;
#endif
};

static int fail(char *error, size_t cap, const char *format, ...) {
    if (error && cap) {
        va_list args;
        va_start(args, format);
        vsnprintf(error, cap, format, args);
        va_end(args);
        error[cap - 1] = 0;
    }
    return 0;
}

static char *trim(char *s) {
    char *end;
    while (*s && isspace((unsigned char)*s)) ++s;
    end = s + strlen(s);
    while (end > s && isspace((unsigned char)end[-1])) --end;
    *end = 0;
    return s;
}

static int number_u64(const char *text, uint64_t *value) {
    char *end;
    unsigned long long result;
    const char *p;
    if (!text || !*text) return 0;
    for (p = text; *p; ++p) if (*p < '0' || *p > '9') return 0;
    errno = 0;
    result = strtoull(text, &end, 10);
    if (errno || *end || result > UINT64_MAX) return 0;
    *value = (uint64_t)result;
    return 1;
}

static int number_double(const char *text, double *value) {
    char *end;
    double result;
    if (!text || !*text) return 0;
    errno = 0;
    result = strtod(text, &end);
    if (errno || end == text || *end || !isfinite(result)) return 0;
    *value = result;
    return 1;
}

enum {
    C_VERSION, C_CONFIRMED, C_MODEL_VERSION, C_PREPROCESS_VERSION, C_STATE_MODE,
    C_INPUT_NAME, C_OUTPUT_NAME, C_INPUT_DTYPE, C_OUTPUT_DTYPE,
    C_INPUT_SHAPE, C_OUTPUT_SHAPE, C_WINDOW, C_STRIDE, C_GAP,
    C_FEATURES, C_SCALE, C_FIRST_DELTA, C_DOWN, C_UP, C_REPEAT, C_MISSING,
    C_TRANSFORM, C_LOW, C_MEDIUM, C_HIGH, C_COUNT
};

static const char *const contract_keys[C_COUNT] = {
    "contract_version", "confirmed", "model_version", "preprocess_version", "state_mode",
    "input_name", "output_name", "input_dtype", "output_dtype",
    "input_shape", "output_shape", "window_size", "stride", "max_gap_us",
    "feature_order", "delta_scale_ms", "first_delta", "key_down", "key_up",
    "repeat_policy", "missing_policy", "score_transform", "threshold_low",
    "threshold_medium", "threshold_high"
};

/* A deliberately small contract grammar: UTF-8/ASCII key=value, whole-line
   #/; comments, no sections, no implicit defaults, no duplicate/unknown keys. */
static int load_contract(const wchar_t *path, KpModelContract *out, char *error, size_t cap) {
    FILE *file;
    char line[1024], values[C_COUNT][256];
    unsigned char seen[C_COUNT] = {0};
    unsigned line_no = 0;
    uint64_t window, stride, gap;
    size_t i;
    char expected_shape[64];
    int confirmed = 0;
    if (!path || !*path) return fail(error, cap, "ONNX requires an explicit model contract path.");
#ifdef _WIN32
    file = _wfopen(path, L"rb");
#else
    {
        char narrow[4096];
        size_t n = wcstombs(narrow, path, sizeof(narrow));
        if (n == (size_t)-1 || n >= sizeof(narrow)) return fail(error, cap, "Invalid contract path.");
        file = fopen(narrow, "rb");
    }
#endif
    if (!file) return fail(error, cap, "Cannot open model contract (errno %d).", errno);
    memset(values, 0, sizeof(values));
    for (;;) {
        char *key, *value, *eq;
        size_t len = 0;
        int ch;
        while ((ch = fgetc(file)) != EOF && ch != '\n') {
            if (ch == 0 || len + 1 >= sizeof(line)) {
                fclose(file);
                return fail(error, cap, "Contract line %u contains a NUL byte or is too long.", line_no + 1);
            }
            line[len++] = (char)ch;
        }
        if (ch == EOF && !len) break;
        line[len] = 0;
        ++line_no;
        key = line;
        if (line_no == 1 && len >= 3 && (unsigned char)line[0] == 0xef &&
            (unsigned char)line[1] == 0xbb && (unsigned char)line[2] == 0xbf) key += 3;
        key = trim(key);
        if (!*key || *key == '#' || *key == ';') continue;
        eq = strchr(key, '=');
        if (!eq) {
            fclose(file);
            return fail(error, cap, "Contract line %u must be key=value.", line_no);
        }
        *eq = 0;
        key = trim(key);
        value = trim(eq + 1);
        for (i = 0; i < C_COUNT && strcmp(key, contract_keys[i]); ++i) {}
        if (i == C_COUNT || seen[i] || !*value || strlen(value) >= sizeof(values[0])) {
            fclose(file);
            return fail(error, cap, "Invalid, duplicate, or unknown contract field at line %u: %.80s", line_no, key);
        }
        strcpy(values[i], value);
        seen[i] = 1;
    }
    if (ferror(file)) {
        fclose(file);
        return fail(error, cap, "Cannot read model contract.");
    }
    fclose(file);
    for (i = 0; i < C_COUNT; ++i)
        if (!seen[i]) return fail(error, cap, "Missing contract field: %s", contract_keys[i]);
    if (strcmp(values[C_VERSION], "1")) return fail(error, cap, "Unsupported contract_version (expected 1).");
    if (!strcmp(values[C_CONFIRMED], "1")) confirmed = 1;
    else if (strcmp(values[C_CONFIRMED], "0")) return fail(error, cap, "confirmed must be 0 or 1.");
    if (strcmp(values[C_STATE_MODE], "stateless"))
        return fail(error, cap, "External recurrent state is unsupported; state_mode must be stateless.");
    if (strcmp(values[C_PREPROCESS_VERSION], "delta_action_v1") ||
        strcmp(values[C_FEATURES], "delta_ms,key_action") ||
        strcmp(values[C_FIRST_DELTA], "zero") || strcmp(values[C_DOWN], "1") ||
        strcmp(values[C_UP], "0") || strcmp(values[C_REPEAT], "keep") ||
        strcmp(values[C_MISSING], "reject"))
        return fail(error, cap, "Unsupported preprocessing contract; implement the training pipeline before connecting this model.");
    if (!number_u64(values[C_WINDOW], &window) || window < 2 || window > KP_MAX_WINDOW ||
        !number_u64(values[C_STRIDE], &stride) || stride < 1 || stride > window ||
        !number_u64(values[C_GAP], &gap) || gap < 1)
        return fail(error, cap, "Invalid window_size (2..%d), stride (1..window), or max_gap_us (>0).", KP_MAX_WINDOW);
    snprintf(expected_shape, sizeof(expected_shape), "1,%llu,2", (unsigned long long)window);
    if (strcmp(values[C_INPUT_DTYPE], "float32") || strcmp(values[C_OUTPUT_DTYPE], "float32") ||
        strcmp(values[C_INPUT_SHAPE], expected_shape) || strcmp(values[C_OUTPUT_SHAPE], "1,1"))
        return fail(error, cap, "Only float32 input [1,N,2] and float32 output [1,1] are supported; dimensions must be fixed.");
    if (strlen(values[C_MODEL_VERSION]) >= sizeof(out->public_contract.model_version) ||
        strlen(values[C_INPUT_NAME]) >= sizeof(out->input_name) ||
        strlen(values[C_OUTPUT_NAME]) >= sizeof(out->output_name))
        return fail(error, cap, "Model version or tensor name exceeds supported length.");
    memset(out, 0, sizeof(*out));
    if (!number_double(values[C_SCALE], &out->delta_scale_ms) || out->delta_scale_ms <= 0)
        return fail(error, cap, "delta_scale_ms must be finite and positive.");
    if (!number_double(values[C_LOW], &out->public_contract.thresholds[0]) ||
        !number_double(values[C_MEDIUM], &out->public_contract.thresholds[1]) ||
        !number_double(values[C_HIGH], &out->public_contract.thresholds[2]) ||
        out->public_contract.thresholds[0] > 1 || out->public_contract.thresholds[2] < 0 ||
        out->public_contract.thresholds[0] < out->public_contract.thresholds[1] ||
        out->public_contract.thresholds[1] < out->public_contract.thresholds[2])
        return fail(error, cap, "Thresholds must satisfy 1 >= low >= medium >= high >= 0.");
    if (!strcmp(values[C_TRANSFORM], "sigmoid")) out->sigmoid = 1;
    else if (strcmp(values[C_TRANSFORM], "identity"))
        return fail(error, cap, "score_transform must be identity (0..1) or sigmoid (one logit).");
    out->public_contract.window_size = (size_t)window;
    out->public_contract.stride = (size_t)stride;
    out->public_contract.max_gap_us = gap;
    strcpy(out->public_contract.model_version, values[C_MODEL_VERSION]);
    strcpy(out->public_contract.preprocess_version, values[C_PREPROCESS_VERSION]);
    strcpy(out->input_name, values[C_INPUT_NAME]);
    strcpy(out->output_name, values[C_OUTPUT_NAME]);
    if (!confirmed)
        return fail(error, cap, "Model contract is UNCONFIRMED (confirmed=0). Agree with the AI developer before enabling ONNX.");
    return 1;
}

#ifdef KP_WITH_ONNX
static int ort_ok(KpAi *ai, OrtStatus *status, char *error, size_t cap) {
    if (!status) return 1;
    fail(error, cap, "ONNX Runtime: %s", ai->ort->GetErrorMessage(status));
    ai->ort->ReleaseStatus(status);
    return 0;
}

static int check_shape(KpAi *ai, const OrtTensorTypeAndShapeInfo *info,
                       const int64_t *expected, size_t rank, char *error, size_t cap) {
    ONNXTensorElementDataType dtype;
    int64_t shape[3];
    size_t actual_rank, i;
    if (!ort_ok(ai, ai->ort->GetTensorElementType(info, &dtype), error, cap) ||
        !ort_ok(ai, ai->ort->GetDimensionsCount(info, &actual_rank), error, cap)) return 0;
    if (dtype != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT || actual_rank != rank)
        return fail(error, cap, "Model tensor type/rank does not match the confirmed float32 contract.");
    if (!ort_ok(ai, ai->ort->GetDimensions(info, shape, rank), error, cap)) return 0;
    for (i = 0; i < rank; ++i)
        if (shape[i] != expected[i]) return fail(error, cap, "Model tensor dimensions do not match the confirmed contract (dynamic dimensions unsupported).");
    return 1;
}

static int check_io(KpAi *ai, int output, char *error, size_t cap) {
    OrtAllocator *allocator = NULL;
    OrtTypeInfo *type_info = NULL;
    const OrtTensorTypeAndShapeInfo *tensor_info = NULL;
    char *name = NULL;
    ONNXType onnx_type;
    int ok = 0;
    int64_t input_shape[3] = {1, (int64_t)ai->contract.public_contract.window_size, 2};
    int64_t output_shape[2] = {1, 1};
    if (!ort_ok(ai, ai->ort->GetAllocatorWithDefaultOptions(&allocator), error, cap)) return 0;
    if (!ort_ok(ai, output ? ai->ort->SessionGetOutputName(ai->session, 0, allocator, &name)
                          : ai->ort->SessionGetInputName(ai->session, 0, allocator, &name), error, cap)) goto done;
    if (!name || strcmp(name, output ? ai->contract.output_name : ai->contract.input_name)) {
        fail(error, cap, "Model %s name does not match the confirmed contract.", output ? "output" : "input");
        goto done;
    }
    if (!ort_ok(ai, output ? ai->ort->SessionGetOutputTypeInfo(ai->session, 0, &type_info)
                          : ai->ort->SessionGetInputTypeInfo(ai->session, 0, &type_info), error, cap) ||
        !ort_ok(ai, ai->ort->GetOnnxTypeFromTypeInfo(type_info, &onnx_type), error, cap)) goto done;
    if (onnx_type != ONNX_TYPE_TENSOR) {
        fail(error, cap, "Only tensor model inputs/outputs are supported.");
        goto done;
    }
    if (!ort_ok(ai, ai->ort->CastTypeInfoToTensorInfo(type_info, &tensor_info), error, cap)) goto done;
    if (!tensor_info) { fail(error, cap, "Missing ONNX tensor metadata."); goto done; }
    ok = check_shape(ai, tensor_info, output ? output_shape : input_shape, output ? 2 : 3, error, cap);
done:
    if (name) allocator->Free(allocator, name);
    if (type_info) ai->ort->ReleaseTypeInfo(type_info);
    return ok;
}

static int open_onnx(KpAi *ai, const wchar_t *model_path, char *error, size_t cap) {
    typedef const OrtApiBase *(ORT_API_CALL *GetApiBaseFn)(void);
    GetApiBaseFn get_api_base;
    const OrtApiBase *base;
    wchar_t dll_path[32768], *slash;
    DWORD n, attributes;
    OrtSessionOptions *options = NULL;
    size_t inputs, outputs, initializers;
    int ok = 0;
    if (!model_path || !*model_path) return fail(error, cap, "No ONNX model path supplied.");
    attributes = GetFileAttributesW(model_path);
    if (attributes == INVALID_FILE_ATTRIBUTES)
        return fail(error, cap, "ONNX model file is missing or inaccessible (Windows error %lu).", (unsigned long)GetLastError());
    if (attributes & FILE_ATTRIBUTE_DIRECTORY)
        return fail(error, cap, "ONNX model path refers to a directory, not a model file.");
    n = GetModuleFileNameW(NULL, dll_path, (DWORD)(sizeof(dll_path) / sizeof(dll_path[0])));
    if (!n || n >= sizeof(dll_path) / sizeof(dll_path[0])) return fail(error, cap, "Cannot locate executable directory for ONNX Runtime.");
    slash = wcsrchr(dll_path, L'\\');
    if (!slash || (size_t)(slash + 1 - dll_path) + wcslen(L"onnxruntime.dll") >= sizeof(dll_path) / sizeof(dll_path[0]))
        return fail(error, cap, "Executable directory path is too long.");
    wcscpy(slash + 1, L"onnxruntime.dll");
    /* An absolute path plus restricted dependency search avoids loading a DLL
       from the current directory or a user-writable PATH entry. */
    ai->dll = LoadLibraryExW(dll_path, NULL, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!ai->dll) return fail(error, cap, "Cannot load onnxruntime.dll beside the executable (Windows error %lu).", (unsigned long)GetLastError());
    {
        FARPROC proc = GetProcAddress(ai->dll, "OrtGetApiBase");
        if (!proc) return fail(error, cap, "onnxruntime.dll does not export OrtGetApiBase.");
        /* Windows function-pointer representations are the same size. */
        memcpy(&get_api_base, &proc, sizeof(get_api_base));
    }
    base = get_api_base();
    ai->ort = base ? base->GetApi(ORT_API_VERSION) : NULL;
    if (!ai->ort) return fail(error, cap, "ONNX Runtime DLL does not support the SDK API version %d used by this build.", ORT_API_VERSION);
    if (!ort_ok(ai, ai->ort->CreateEnv(ORT_LOGGING_LEVEL_WARNING, "Keyper", &ai->env), error, cap) ||
        !ort_ok(ai, ai->ort->DisableTelemetryEvents(ai->env), error, cap) ||
        !ort_ok(ai, ai->ort->CreateSessionOptions(&options), error, cap)) goto done;
    if (!ort_ok(ai, ai->ort->SetIntraOpNumThreads(options, 1), error, cap) ||
        !ort_ok(ai, ai->ort->SetInterOpNumThreads(options, 1), error, cap) ||
        !ort_ok(ai, ai->ort->SetSessionExecutionMode(options, ORT_SEQUENTIAL), error, cap) ||
        !ort_ok(ai, ai->ort->SetSessionGraphOptimizationLevel(options, ORT_ENABLE_BASIC), error, cap) ||
        !ort_ok(ai, ai->ort->CreateSession(ai->env, model_path, options, &ai->session), error, cap)) goto done;
    if (!ort_ok(ai, ai->ort->SessionGetInputCount(ai->session, &inputs), error, cap) ||
        !ort_ok(ai, ai->ort->SessionGetOutputCount(ai->session, &outputs), error, cap) ||
        !ort_ok(ai, ai->ort->SessionGetOverridableInitializerCount(ai->session, &initializers), error, cap)) goto done;
    if (inputs != 1 || outputs != 1 || initializers != 0) {
        fail(error, cap, "Only one input, one output, and no overridable initializers are supported. External recurrent state requires another adapter.");
        goto done;
    }
    if (!check_io(ai, 0, error, cap) || !check_io(ai, 1, error, cap) ||
        !ort_ok(ai, ai->ort->CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &ai->memory), error, cap)) goto done;
    ok = 1;
done:
    if (options) ai->ort->ReleaseSessionOptions(options);
    return ok;
}

static int run_onnx(KpAi *ai, double *score, char *error, size_t cap) {
    OrtValue *input = NULL, *output = NULL;
    const OrtValue *inputs[1];
    const char *input_names[] = {ai->contract.input_name};
    const char *output_names[] = {ai->contract.output_name};
    OrtTensorTypeAndShapeInfo *info = NULL;
    int64_t input_shape[3] = {1, (int64_t)ai->contract.public_contract.window_size, 2};
    const int64_t output_shape[2] = {1, 1};
    int is_tensor = 0, ok = 0;
    float *data = NULL;
    double raw;
    if (!ort_ok(ai, ai->ort->CreateTensorWithDataAsOrtValue(ai->memory, ai->input,
        ai->contract.public_contract.window_size * 2 * sizeof(float), input_shape, 3,
        ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &input), error, cap)) goto done;
    inputs[0] = input;
    if (!ort_ok(ai, ai->ort->Run(ai->session, NULL, input_names, inputs, 1, output_names, 1, &output), error, cap)) goto done;
    if (!output) { fail(error, cap, "ONNX Runtime returned no output value."); goto done; }
    if (!ort_ok(ai, ai->ort->IsTensor(output, &is_tensor), error, cap)) goto done;
    if (!is_tensor) { fail(error, cap, "ONNX output is not a tensor."); goto done; }
    if (!ort_ok(ai, ai->ort->GetTensorTypeAndShape(output, &info), error, cap) ||
        !check_shape(ai, info, output_shape, 2, error, cap) ||
        !ort_ok(ai, ai->ort->GetTensorMutableData(output, (void **)&data), error, cap)) goto done;
    if (!data || !isfinite(data[0])) { fail(error, cap, "ONNX output contains NaN or infinity."); goto done; }
    raw = data[0];
    if (ai->contract.sigmoid) {
        /* Stable for large positive and negative logits. */
        raw = raw >= 0 ? 1.0 / (1.0 + exp(-raw)) : exp(raw) / (1.0 + exp(raw));
    }
    if (!isfinite(raw) || raw < 0 || raw > 1) {
        fail(error, cap, "ONNX risk score is outside the agreed 0..1 range.");
        goto done;
    }
    *score = raw;
    ok = 1;
done:
    if (info) ai->ort->ReleaseTensorTypeAndShapeInfo(info);
    if (output) ai->ort->ReleaseValue(output);
    if (input) ai->ort->ReleaseValue(input);
    return ok;
}
#endif

KpAi *kp_ai_open(KpAiMode mode, const wchar_t *model_path, const wchar_t *contract_path, char *error, size_t cap) {
    KpAi *ai;
    if (error && cap) error[0] = 0;
    if (mode == KP_AI_UNAVAILABLE) {
        fail(error, cap, "AI model is not ready. Supply an agreed ONNX model/contract, or explicitly select DEMO for UI testing.");
        return NULL;
    }
    if (mode != KP_AI_DEMO && mode != KP_AI_ONNX) {
        fail(error, cap, "Unsupported AI mode.");
        return NULL;
    }
    ai = (KpAi *)calloc(1, sizeof(*ai));
    if (!ai) { fail(error, cap, "Cannot allocate AI runtime."); return NULL; }
    ai->mode = mode;
    if (mode == KP_AI_DEMO) {
        ai->contract.public_contract.window_size = 32;
        ai->contract.public_contract.stride = 16;
        ai->contract.public_contract.max_gap_us = 3000000;
        ai->contract.public_contract.thresholds[0] = 0.85;
        ai->contract.public_contract.thresholds[1] = 0.70;
        ai->contract.public_contract.thresholds[2] = 0.55;
        strcpy(ai->contract.public_contract.model_version, "DEMO-timing-heuristic-v1");
        strcpy(ai->contract.public_contract.preprocess_version, "delta_action_v1");
        ai->contract.delta_scale_ms = 100;
        return ai;
    }
    if (!load_contract(contract_path, &ai->contract, error, cap)) { kp_ai_close(ai); return NULL; }
#ifdef KP_WITH_ONNX
    if (!open_onnx(ai, model_path, error, cap)) { kp_ai_close(ai); return NULL; }
    return ai;
#else
    (void)model_path;
    fail(error, cap, "This build has no ONNX backend. Rebuild with KP_WITH_ONNX and the ONNX Runtime SDK.");
    kp_ai_close(ai);
    return NULL;
#endif
}

void kp_ai_close(KpAi *ai) {
    if (!ai) return;
#ifdef KP_WITH_ONNX
    if (ai->ort) {
        if (ai->memory) ai->ort->ReleaseMemoryInfo(ai->memory);
        if (ai->session) ai->ort->ReleaseSession(ai->session);
        if (ai->env) ai->ort->ReleaseEnv(ai->env);
    }
    if (ai->dll) FreeLibrary(ai->dll);
#endif
    /* Inputs exist in RAM only and are cleared after every prediction. */
    memset(ai, 0, sizeof(*ai));
    free(ai);
}

const KpAiContract *kp_ai_contract(const KpAi *ai) {
    return ai ? &ai->contract.public_contract : NULL;
}

int kp_ai_predict(KpAi *ai, const KpInputEvent *events, size_t count, double *score, char *error, size_t cap) {
    size_t i;
    double mean = 0, variance = 0;
    int ok = 0;
    if (error && cap) error[0] = 0;
    if (!ai || !events || !score) return fail(error, cap, "Missing AI runtime, events, or score output.");
    if (count != ai->contract.public_contract.window_size)
        return fail(error, cap, "AI window must contain exactly %zu events; no padding is applied.", ai->contract.public_contract.window_size);
    for (i = 0; i < count; ++i) {
        uint64_t delta = 0;
        double normalized;
        if (!memchr(events[i].device_id, 0, sizeof(events[i].device_id)) || !events[i].device_id[0] ||
            events[i].schema_version != 1 || events[i].key_action > 1 ||
            events[i].session_id != events[0].session_id || strcmp(events[i].device_id, events[0].device_id)) {
            fail(error, cap, "Invalid event format, or mixed device/session input window."); goto done;
        }
        if (i) {
            if (events[i - 1].sequence_no == UINT64_MAX ||
                events[i].sequence_no != events[i - 1].sequence_no + 1 ||
                events[i].timestamp_us < events[i - 1].timestamp_us) {
                fail(error, cap, "AI window contains missing, duplicate, or out-of-order events."); goto done;
            }
            delta = events[i].timestamp_us - events[i - 1].timestamp_us;
            if (delta > ai->contract.public_contract.max_gap_us) {
                fail(error, cap, "AI window crosses an input gap longer than max_gap_us."); goto done;
            }
        }
        normalized = ((double)delta / 1000.0) / ai->contract.delta_scale_ms;
        if (!isfinite(normalized) || normalized > FLT_MAX) {
            fail(error, cap, "Normalized input interval cannot be represented as float32."); goto done;
        }
        ai->input[2 * i] = (float)normalized;
        ai->input[2 * i + 1] = (float)events[i].key_action;
    }
    if (ai->mode == KP_AI_DEMO) {
        /* UI demonstration only: faster, more regular event intervals produce
           a higher illustrative score. No trained model or accuracy claim. */
        for (i = 1; i < count; ++i) mean += (double)(events[i].timestamp_us - events[i - 1].timestamp_us) / 1000.0;
        mean /= (double)(count - 1);
        for (i = 1; i < count; ++i) {
            double d = (double)(events[i].timestamp_us - events[i - 1].timestamp_us) / 1000.0 - mean;
            variance += d * d;
        }
        variance /= (double)(count - 1);
        *score = (1.0 / (1.0 + mean / 20.0)) * (1.0 / (1.0 + sqrt(variance) / (mean + 1.0)));
        ok = 1;
    } else {
#ifdef KP_WITH_ONNX
        ok = run_onnx(ai, score, error, cap);
#else
        fail(error, cap, "ONNX backend is unavailable in this build.");
#endif
    }
done:
    memset(ai->input, 0, sizeof(ai->input));
    return ok;
}
