// ONNX Runtime for Blood. Its C API is a table of function pointers, which `extern service` cannot
// call, so this file wraps the few entries the engine uses. The library is opened at run time: the
// daemon starts, and records, on a machine without ONNX Runtime.
#define _GNU_SOURCE
#include <dlfcn.h>
#ifdef __GLIBC__
#include <malloc.h>
#endif
#include <onnxruntime/onnxruntime_c_api.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>
#include <sys/prctl.h>

// The daemon may stop while a native inference call is still running.
bool actas_ort_follow(uint32_t parent) {
    return !prctl(PR_SET_PDEATHSIG, SIGKILL, 0, 0, 0) && getppid() == parent;
}

enum { MAX_IO = 8 };

typedef struct {
    OrtSession *session;
    const char *in_names[MAX_IO];
    OrtValue *in[MAX_IO];
    size_t n_in;
    OrtValue *out[MAX_IO];
    size_t n_out;
} Session;

static const OrtApi *ort;
static OrtEnv *env;
static _Thread_local char last_error[1024];

static bool say(const char *msg) {
    strncpy(last_error, msg, sizeof last_error - 1);
    return false;
}

static bool ok(OrtStatus *st) {
    if (!st) return true;
    say(ort->GetErrorMessage(st));
    ort->ReleaseStatus(st);
    return false;
}

size_t actas_ort_error(char *dst, size_t cap) {
    size_t n = strnlen(last_error, cap);
    memcpy(dst, last_error, n);
    return n;
}

bool actas_ort_init(const char *lib) {
    if (env) return true;
    void *h = dlopen(lib, RTLD_NOW | RTLD_LOCAL);
    if (!h) return say(dlerror());
    const OrtApiBase *(*base)(void) = (const OrtApiBase *(*)(void))dlsym(h, "OrtGetApiBase");
    if (!base) return say(dlerror());
    ort = base()->GetApi(ORT_API_VERSION);
    if (!ort) return say("libonnxruntime.so es más antigua que las cabeceras con las que se compiló");
    return ok(ort->CreateEnv(ORT_LOGGING_LEVEL_ERROR, "actas", &env));
}

typedef enum { ENCODER, DECODER, DIARIZER, VOICE } Network;

static bool use_cuda(OrtSessionOptions *opts, Network kind) {
    OrtCUDAProviderOptionsV2 *cuda = nullptr;
    // Avoid benchmarking convolutions again for every new chunk length.
    const char *keys[] = {"cudnn_conv_algo_search"};
    const char *values[] = {kind == VOICE ? "DEFAULT" : "HEURISTIC"};
    bool done = ok(ort->CreateCUDAProviderOptions(&cuda)) &&
                ok(ort->UpdateCUDAProviderOptions(cuda, keys, values, 1)) &&
                ok(ort->SessionOptionsAppendExecutionProvider_CUDA_V2(opts, cuda));
    if (cuda) ort->ReleaseCUDAProviderOptions(cuda);
    return done;
}

void *actas_ort_load(const char *model, bool cuda, Network kind) {
    OrtSessionOptions *opts = nullptr;
    OrtSession *session = nullptr;
    long cpus = sysconf(_SC_NPROCESSORS_ONLN);
    bool large = kind == ENCODER || kind == DIARIZER;
    // Tiny decoder steps spend more CPU waking extra workers than computing.
    static const int workers[] = {[ENCODER] = 6, [DECODER] = 2, [DIARIZER] = 5, [VOICE] = 3};
    int threads = cuda ? 1 : workers[kind];
    if (cpus > 0 && cpus < threads) threads = (int)cpus;
    bool done = ok(ort->CreateSessionOptions(&opts)) &&
                ok(ort->SetSessionGraphOptimizationLevel(opts, cuda && large ? ORT_DISABLE_ALL : ORT_ENABLE_ALL)) &&
                (cuda || kind != ENCODER || ok(ort->AddSessionConfigEntry(opts, "session.disable_prepacking", "1"))) &&
                (cuda || ok(ort->AddSessionConfigEntry(opts, "session.intra_op.allow_spinning", "0"))) &&
                ok(ort->SetIntraOpNumThreads(opts, threads)) && ok(ort->SetInterOpNumThreads(opts, 1)) &&
                (!cuda || use_cuda(opts, kind)) && ok(ort->CreateSession(env, model, opts, &session));
    if (opts) ort->ReleaseSessionOptions(opts);
#ifdef __GLIBC__
    // Return the parallel loaders' temporary graph and weight buffers to the OS.
    malloc_trim(0);
#endif
    if (!done) return nullptr;
    Session *s = calloc(1, sizeof *s);
    if (!s) {
        ort->ReleaseSession(session);
        say("no hay memoria para la sesión de ONNX Runtime");
        return nullptr;
    }
    s->session = session;
    return s;
}

static void clear(OrtValue **values, size_t *n) {
    for (size_t i = 0; i < *n; i++)
        if (values[i]) ort->ReleaseValue(values[i]);
    *n = 0;
}

void actas_ort_free(Session *s) {
    clear(s->in, &s->n_in);
    clear(s->out, &s->n_out);
    ort->ReleaseSession(s->session);
    free(s);
}

static bool input(Session *s, const char *name, const void *data, size_t bytes, const int64_t *dims, size_t rank,
                  ONNXTensorElementDataType type) {
    OrtAllocator *a = nullptr;
    OrtValue *v = nullptr;
    void *dst = nullptr;
    size_t capacity = 0;
    if (s->n_in == MAX_IO) {
        clear(s->in, &s->n_in);
        return say("demasiadas entradas");
    }
    if (!ok(ort->GetAllocatorWithDefaultOptions(&a)) || !ok(ort->CreateTensorAsOrtValue(a, dims, rank, type, &v)))
        goto fail;
    s->in_names[s->n_in] = name;
    s->in[s->n_in++] = v;
    if (!ok(ort->GetTensorSizeInBytes(v, &capacity)) || !ok(ort->GetTensorMutableData(v, &dst))) goto fail;
    if (bytes != capacity) {
        say("el tamaño de la entrada de ONNX Runtime no coincide con sus dimensiones");
        goto fail;
    }
    if (bytes) memcpy(dst, data, bytes);
    return true;
fail:
    clear(s->in, &s->n_in);
    return false;
}

// `name` must outlive the run: the engine passes string constants.
bool actas_ort_f32(Session *s, const char *name, const float *x, size_t n, const int64_t *dims, size_t rank) {
    return input(s, name, x, n * sizeof *x, dims, rank, ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT);
}

bool actas_ort_i64(Session *s, const char *name, const int64_t *x, size_t n, const int64_t *dims, size_t rank) {
    return input(s, name, x, n * sizeof *x, dims, rank, ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64);
}

bool actas_ort_i32(Session *s, const char *name, const int32_t *x, size_t n, const int64_t *dims, size_t rank) {
    return input(s, name, x, n * sizeof *x, dims, rank, ONNX_TENSOR_ELEMENT_DATA_TYPE_INT32);
}

// Runs with the inputs set since the last run. `outputs` holds `n` names, each ended by a NUL.
bool actas_ort_run(Session *s, const char *outputs, size_t n) {
    const char *names[MAX_IO];
    clear(s->out, &s->n_out);
    if (n > MAX_IO) return say("demasiadas salidas");
    for (size_t i = 0; i < n; i++) {
        names[i] = outputs;
        outputs += strlen(outputs) + 1;
        s->out[i] = nullptr;
    }
    s->n_out = n;
    bool done = ok(ort->Run(s->session, nullptr, s->in_names, (const OrtValue *const *)s->in, s->n_in, names, n, s->out));
    clear(s->in, &s->n_in);
    return done;
}

// Dimensions of output `i`; returns its rank.
size_t actas_ort_dims(Session *s, size_t i, int64_t *dims, size_t cap) {
    OrtTensorTypeAndShapeInfo *info = nullptr;
    size_t rank = 0;
    if (i >= s->n_out || !ok(ort->GetTensorTypeAndShape(s->out[i], &info))) return 0;
    if (ok(ort->GetDimensionsCount(info, &rank)) && rank <= cap) ok(ort->GetDimensions(info, dims, rank));
    ort->ReleaseTensorTypeAndShapeInfo(info);
    return rank;
}

size_t actas_ort_floats(Session *s, size_t i) {
    size_t bytes = 0;
    if (i >= s->n_out || !ok(ort->GetTensorSizeInBytes(s->out[i], &bytes))) return 0;
    return bytes / sizeof(float);
}

// Copies `n` floats of output `i`, starting at float `from`.
bool actas_ort_read(Session *s, size_t i, size_t from, float *dst, size_t n) {
    void *src = nullptr;
    size_t available = actas_ort_floats(s, i);
    if (from > available || n > available - from) return say("salida de ONNX Runtime incompleta");
    if (n == 0) return true;
    if (i >= s->n_out || !ok(ort->GetTensorMutableData(s->out[i], &src))) return false;
    memcpy(dst, (const float *)src + from, n * sizeof *dst);
    return true;
}

// Value of a metadata key of the model; returns its length, 0 when absent.
size_t actas_ort_metadata(Session *s, const char *key, char *dst, size_t cap) {
    OrtModelMetadata *meta = nullptr;
    OrtAllocator *a = nullptr;
    char *value = nullptr;
    size_t n = 0;
    if (!ok(ort->SessionGetModelMetadata(s->session, &meta))) return 0;
    if (ok(ort->GetAllocatorWithDefaultOptions(&a)) &&
        ok(ort->ModelMetadataLookupCustomMetadataMap(meta, a, key, &value)) && value) {
        n = strnlen(value, cap);
        memcpy(dst, value, n);
        ok(ort->AllocatorFree(a, value));
    }
    ort->ReleaseModelMetadata(meta);
    return n;
}
