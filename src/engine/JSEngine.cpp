//
//  JSEngine.cpp
//  UniversalPlugin (Cross-Platform REAPER/CLAP Port)
//
//  QuickJS-ng implementation of JSEngine.h.
//  Preserves the exact threading, zero-copy buffer, watchdog, parameter,
//  probe, media, and hot-swap semantics of the upstream JavaScriptCore engine.
//

#include "JSEngine.h"
#include "UPNativeDSP.h"

#include "quickjs.h"

#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>

#define JSE_LIMIT_COMPILE 5.0   // seconds: evaluate + init()
#define JSE_LIMIT_BLOCK   0.25  // seconds: one process() block

static void jse_copy_str(char *dst, size_t cap, const char *src) {
    if (!dst || cap == 0) return;
    if (!src) { dst[0] = '\0'; return; }
    size_t n = std::strlen(src);
    if (n >= cap) n = cap - 1;
    std::memcpy(dst, src, n);
    dst[n] = '\0';
}

static char *jse_strdup(const char *s) {
    if (!s) return nullptr;
    size_t n = std::strlen(s) + 1;
    char *p = static_cast<char *>(std::malloc(n));
    if (p) std::memcpy(p, s, n);
    return p;
}

static const char *kFallbackRuntime =
    "var state = {};"
    "var __rt = {"
    "  compileCount: 0, hooks: null,"
    "  begin: function () { this.compileCount++; },"
    "  collect: function (h) {"
    "    var p = h.processBlock || h.process;"
    "    if (typeof p !== 'function') throw new Error('define a global function processBlock(inputs, outputs, frames, midi, midiCount) (no runtime loaded)');"
    "    this.hooks = { init: h.init, process: p, reset: h.reset }; return this.hooks;"
    "  },"
    "  onHostReset: function () { if (this.hooks && typeof this.hooks.reset === 'function') this.hooks.reset(); }"
    "};";

struct JSEPending {
    char *source;
    JSEParamDecl *decls;
};

struct JSELibraryPending {
    char *source;
    char *name;
};

struct JSEMediaDelivery {
    JSEMediaDelivery *next;
    char name[JSE_MEDIA_NAME_MAX];
    char error[256];
    uint32_t channels, frames;
    double sampleRate;
    float *data[JSE_MEDIA_MAX_CHANNELS];
};

struct JSEngine {
    // ---- render-thread state ----
    JSRuntime *qjsRt = nullptr;
    JSContext *ctx = nullptr;
    bool ctxUsable = false;

    JSValue rt = JS_UNDEFINED;
    JSValue fnHostReset = JS_UNDEFINED;
    JSValue fnInit = JS_UNDEFINED;
    JSValue fnProcess = JS_UNDEFINED;
    JSValue fnReset = JS_UNDEFINED;
    JSValue fnDeliverMedia = JS_UNDEFINED;
    JSValue fnSetMediaFiles = JS_UNDEFINED;
    JSValue jsInputs = JS_UNDEFINED;
    JSValue jsOutputs = JS_UNDEFINED;
    JSValue jsMidi = JS_UNDEFINED;
    JSValue jsParams = JS_UNDEFINED;
    JSValue jsProbes = JS_UNDEFINED;

    bool processValid = false;
    bool needsRebuild = false;
    bool allocated = false;
    uint32_t ctxCompiles = 0;

    // Watchdog state (checked from QuickJS interrupt handler)
    bool watchdogArmed = false;
    bool watchdogFired = false;
    uint32_t interruptChecks = 0;
    std::chrono::steady_clock::time_point watchdogDeadline;

    // DSP load
    std::atomic<float> loadRecent{0.0f};
    std::atomic<float> loadPeak{0.0f};

    char *currentSource = nullptr;
    char *runtimeSource = nullptr;
    char *librarySource = nullptr;
    char *libraryName = nullptr;

    double   sampleRate = 48000.0;
    uint32_t maxFrames = 0;
    uint32_t inChans = 0;
    uint32_t outChans = 0;
    float   *inBuf[JSE_MAX_CHANNELS] = {};
    float   *outBuf[JSE_MAX_CHANNELS] = {};
    uint8_t *midiBuf = nullptr;
    uint32_t midiCap = 0;
    uint32_t midiCount = 0;

    char *mediaFilesJSON = nullptr;

    // Parameter staging during compile
    JSEParamDecl stagingDecls[JSE_MAX_PARAMS] = {};
    bool declsOpen = false;
    bool stagingValuesChanged = false;
    char prevNames[JSE_MAX_PARAMS][JSE_PARAM_NAME_MAX] = {};
    float prevValues[JSE_MAX_PARAMS] = {};

    // ---- cross-thread ----
    std::atomic<JSEPending *> pending{nullptr};
    std::atomic<JSELibraryPending *> pendingLibrary{nullptr};
    std::atomic<JSEMediaDelivery *> mediaDeliveries{nullptr};
    std::atomic<char *> pendingMediaFiles{nullptr};
    std::atomic<JSEMediaWrite *> mediaWrites{nullptr};

    char mediaRequests[JSE_MEDIA_MAX_REQUESTS][JSE_MEDIA_NAME_MAX] = {};
    uint32_t mediaRequestCount = 0;

    std::atomic<bool> pendingReset{false};
    std::atomic<bool> pendingHostReset{false};

    uint8_t midiQueue[JSE_MIDI_QUEUE][4] = {};
    std::atomic<uint32_t> midiQueueHead{0};
    std::atomic<uint32_t> midiQueueTail{0};

    // Stored as plain floats aligned for both Float32Array view and atomic access.
    // On all 64-bit/32-bit x86/ARM targets, std::atomic<float> is lock-free and
    // has identical layout to float.
    static_assert(sizeof(std::atomic<float>) == sizeof(float), "atomic<float> must match float size");
    std::atomic<float> paramValues[JSE_MAX_PARAMS];
    std::atomic<float> probeValues[JSE_MAX_PROBES];

    std::mutex statusLock;
    bool  statusDirty = false;
    bool  statusIsError = false;
    char  statusText[JSE_STATUS_CAP] = {};
    char  libraryText[JSE_STATUS_CAP] = {};
    char  logText[JSE_LOG_CAP] = {};
    size_t logLen = 0;
    bool  declsDirty = false;
    bool  declsValuesChanged = false;
    JSEParamDecl publishedDecls[JSE_MAX_PARAMS] = {};
    up::NativeDSP nativeDsp;
};

// ── Watchdog ──────────────────────────────────────────────────────────

static int jse_interrupt_handler(JSContext *ctx, void *opaque) {
    (void)ctx;
    auto *e = static_cast<JSEngine *>(opaque);
    if (!e || !e->watchdogArmed) return 0;
    if ((++e->interruptChecks & 16383u) != 0) return 0;
    if (std::chrono::steady_clock::now() >= e->watchdogDeadline) {
        e->watchdogFired = true;
        return 1;
    }
    return 0;
}

static void jse_arm_watchdog(JSEngine *e, double seconds) {
    e->watchdogFired = false;
    e->interruptChecks = 0;
    auto dur = std::chrono::duration_cast<std::chrono::steady_clock::duration>(
        std::chrono::duration<double>(seconds));
    e->watchdogDeadline = std::chrono::steady_clock::now() + dur;
    e->watchdogArmed = true;
}

static void jse_disarm_watchdog(JSEngine *e) {
    e->watchdogArmed = false;
}

extern "C" bool JSEngineWatchdogAvailable(void) {
    return true;
}

// ── Status / Log ──────────────────────────────────────────────────────

static void jse_status_setc(JSEngine *e, bool library, bool isError, const char *fmt, ...) {
    char buf[JSE_STATUS_CAP];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);

    std::lock_guard<std::mutex> lock(e->statusLock);
    if (library) {
        jse_copy_str(e->libraryText, sizeof(e->libraryText), buf);
    } else {
        jse_copy_str(e->statusText, sizeof(e->statusText), buf);
        e->statusIsError = isError;
    }
    e->statusDirty = true;
}
#define jse_status_set(e, isError, ...) jse_status_setc(e, false, isError, __VA_ARGS__)

static void jse_library_status_clear(JSEngine *e) {
    std::lock_guard<std::mutex> lock(e->statusLock);
    if (e->libraryText[0]) {
        e->libraryText[0] = '\0';
        e->statusDirty = true;
    }
}

static void jse_log_append(JSEngine *e, const char *line) {
    std::lock_guard<std::mutex> lock(e->statusLock);
    size_t len = std::strlen(line);
    if (e->logLen + len + 2 < sizeof(e->logText)) {
        std::memcpy(e->logText + e->logLen, line, len);
        e->logLen += len;
        e->logText[e->logLen++] = '\n';
        e->logText[e->logLen] = '\0';
        e->statusDirty = true;
    }
}

extern "C" bool JSEngineCopyStatus(JSEngine *e,
                                   char *status, size_t statusCap, bool *isError,
                                   char *library, size_t libraryCap,
                                   char *log, size_t logCap) {
    if (log && logCap) log[0] = '\0';
    if (status && statusCap) status[0] = '\0';
    if (library && libraryCap) library[0] = '\0';

    std::lock_guard<std::mutex> lock(e->statusLock);
    if (!e->statusDirty) return false;
    e->statusDirty = false;
    if (status && statusCap) jse_copy_str(status, statusCap, e->statusText);
    if (isError) *isError = e->statusIsError;
    if (library && libraryCap) jse_copy_str(library, libraryCap, e->libraryText);
    if (e->logLen > 0) {
        if (log && logCap) jse_copy_str(log, logCap, e->logText);
        e->logLen = 0;
        e->logText[0] = '\0';
    }
    return true;
}

extern "C" void JSEngineRepublishStatus(JSEngine *e) {
    std::lock_guard<std::mutex> lock(e->statusLock);
    e->statusDirty = true;
}

// ── JS Helpers ────────────────────────────────────────────────────────

static void jse_val_to_cstr(JSContext *ctx, JSValueConst v, char *out, size_t cap) {
    out[0] = '\0';
    const char *s = JS_ToCString(ctx, v);
    if (!s) return;
    jse_copy_str(out, cap, s);
    JS_FreeCString(ctx, s);
}

static bool parse_stack_location(const char *stack, char *urlOut, size_t urlCap, int *lineOut, int *colOut) {
    if (!stack || !stack[0]) return false;
    // QuickJS stack format: "    at fn (file:line:col)\n" or "    at file:line:col\n"
    const char *p = stack;
    while (*p) {
        const char *nl = std::strchr(p, '\n');
        size_t len = nl ? static_cast<size_t>(nl - p) : std::strlen(p);
        std::string lineStr(p, len);
        auto lparen = lineStr.find('(');
        auto rparen = lineStr.rfind(')');
        std::string loc;
        if (lparen != std::string::npos && rparen != std::string::npos && rparen > lparen + 1) {
            loc = lineStr.substr(lparen + 1, rparen - lparen - 1);
        } else {
            auto atPos = lineStr.find("at ");
            if (atPos != std::string::npos) {
                loc = lineStr.substr(atPos + 3);
                while (!loc.empty() && (loc.back() == '\r' || loc.back() == ' ')) loc.pop_back();
            }
        }
        // Parse file:line or file:line:col from the right
        if (!loc.empty() && loc != "native") {
            auto c2 = loc.rfind(':');
            if (c2 != std::string::npos) {
                int n2 = std::atoi(loc.c_str() + c2 + 1);
                std::string prefix = loc.substr(0, c2);
                auto c1 = prefix.rfind(':');
                if (c1 != std::string::npos && n2 > 0) {
                    int n1 = std::atoi(prefix.c_str() + c1 + 1);
                    if (n1 > 0) {
                        jse_copy_str(urlOut, urlCap, prefix.substr(0, c1).c_str());
                        *lineOut = n1;
                        *colOut = n2;
                        return true;
                    }
                }
                if (n2 > 0) {
                    jse_copy_str(urlOut, urlCap, prefix.c_str());
                    *lineOut = n2;
                    *colOut = -1;
                    return true;
                }
            }
        }
        if (!nl) break;
        p = nl + 1;
    }
    return false;
}

static void jse_format_exception(JSContext *ctx, JSValueConst exc, const char *phase,
                                 const char *fallbackUrl, const char *suffix, char *out, size_t cap) {
    char msg[1200] = "";
    char url[128] = "";
    int line = -1, col = -1;

    jse_val_to_cstr(ctx, exc, msg, sizeof(msg));
    if (JS_IsObject(exc)) {
        JSValue lv = JS_GetPropertyStr(ctx, exc, "lineNumber");
        if (JS_IsNumber(lv)) {
            int32_t v = -1;
            JS_ToInt32(ctx, &v, lv);
            line = v;
        }
        JS_FreeValue(ctx, lv);

        JSValue cv = JS_GetPropertyStr(ctx, exc, "columnNumber");
        if (JS_IsNumber(cv)) {
            int32_t v = -1;
            JS_ToInt32(ctx, &v, cv);
            col = v;
        }
        JS_FreeValue(ctx, cv);

        JSValue uv = JS_GetPropertyStr(ctx, exc, "fileName");
        if (JS_IsString(uv)) jse_val_to_cstr(ctx, uv, url, sizeof(url));
        JS_FreeValue(ctx, uv);

        if (line < 0 || !url[0]) {
            JSValue sv = JS_GetPropertyStr(ctx, exc, "stack");
            if (JS_IsString(sv)) {
                const char *stackStr = JS_ToCString(ctx, sv);
                if (stackStr) {
                    char surl[128] = "";
                    int sline = -1, scol = -1;
                    if (parse_stack_location(stackStr, surl, sizeof(surl), &sline, &scol)) {
                        if (!url[0]) jse_copy_str(url, sizeof(url), surl);
                        if (line < 0) { line = sline; col = scol; }
                    }
                    JS_FreeCString(ctx, stackStr);
                }
            }
            JS_FreeValue(ctx, sv);
        }
    }
    if (!url[0] && line >= 0 && fallbackUrl && fallbackUrl[0]) {
        jse_copy_str(url, sizeof(url), fallbackUrl);
    }
    if (!suffix) suffix = "";
    if (line >= 0 && url[0] && col > 0) {
        std::snprintf(out, cap, "%s error (%s:%d:%d): %s%s", phase, url, line, col, msg, suffix);
    } else if (line >= 0 && url[0]) {
        std::snprintf(out, cap, "%s error (%s:%d): %s%s", phase, url, line, msg, suffix);
    } else if (line >= 0) {
        std::snprintf(out, cap, "%s error (line %d): %s%s", phase, line, msg, suffix);
    } else {
        std::snprintf(out, cap, "%s error: %s%s", phase, msg, suffix);
    }
}

static void jse_report_to(JSEngine *e, bool library, const char *phase, JSValueConst exc,
                          const char *fallbackUrl, const char *suffix, double limit) {
    if (e->watchdogFired) {
        e->watchdogFired = false;
        if (limit >= 1.0) {
            jse_status_setc(e, library, true,
                            "%s stopped after %.0f s \xE2\x80\x94 an infinite loop in top-level code or init()?%s",
                            phase, limit, suffix ? suffix : "");
        } else {
            jse_status_setc(e, library, true,
                            "%s ran for more than %.0f ms and was stopped \xE2\x80\x94 an infinite loop?%s",
                            phase, limit * 1000.0, suffix ? suffix : "");
        }
        return;
    }
    char buf[JSE_STATUS_CAP];
    jse_format_exception(e->ctx, exc, phase, fallbackUrl, suffix, buf, sizeof(buf));
    jse_status_setc(e, library, true, "%s", buf);
}
#define jse_report(e, phase, exc, url, suffix, limit) jse_report_to(e, false, phase, exc, url, suffix, limit)

static JSValue jse_make_typed_array_nocopy(JSContext *ctx, const char *ctorName,
                                           void *ptr, size_t byteLen,
                                           JSReallocArrayBufferDataFunc *reallocFunc) {
    JSValue ab = JS_NewArrayBuffer(ctx, static_cast<uint8_t *>(ptr), byteLen, 0, reallocFunc, nullptr, false);
    if (JS_IsException(ab)) return ab;
    JSValue global = JS_GetGlobalObject(ctx);
    JSValue ctor = JS_GetPropertyStr(ctx, global, ctorName);
    JSValue ta = JS_CallConstructor(ctx, ctor, 1, &ab);
    JS_FreeValue(ctx, ctor);
    JS_FreeValue(ctx, global);
    JS_FreeValue(ctx, ab);
    return ta;
}

static void *jse_free_media_bytes(JSRuntime *rt, void *opaque, void *ptr, size_t size) {
    (void)rt; (void)opaque;
    if (size == 0) {
        std::free(ptr);
        return nullptr;
    }
    return std::realloc(ptr, size);
}

// ── Parameters (cross-thread) ─────────────────────────────────────────

extern "C" void JSEngineSetParamValue(JSEngine *e, uint32_t index, float value) {
    if (index >= JSE_MAX_PARAMS) return;
    e->paramValues[index].store(value, std::memory_order_relaxed);
}

extern "C" float JSEngineGetParamValue(JSEngine *e, uint32_t index) {
    if (index >= JSE_MAX_PARAMS) return 0.0f;
    return e->paramValues[index].load(std::memory_order_relaxed);
}

extern "C" void JSEngineCopyParamValues(JSEngine *e, float out[JSE_MAX_PARAMS]) {
    for (uint32_t i = 0; i < JSE_MAX_PARAMS; ++i)
        out[i] = e->paramValues[i].load(std::memory_order_relaxed);
}

extern "C" void JSEngineCopyProbeValues(JSEngine *e, float out[JSE_MAX_PROBES]) {
    for (uint32_t i = 0; i < JSE_MAX_PROBES; ++i)
        out[i] = e->probeValues[i].load(std::memory_order_relaxed);
}

extern "C" bool JSEngineCopyParamDecls(JSEngine *e, JSEParamDecl out[JSE_MAX_PARAMS], bool *valuesChanged) {
    std::lock_guard<std::mutex> lock(e->statusLock);
    if (!e->declsDirty) return false;
    std::memcpy(out, e->publishedDecls, sizeof(e->publishedDecls));
    if (valuesChanged) *valuesChanged = e->declsValuesChanged;
    e->declsDirty = false;
    e->declsValuesChanged = false;
    return true;
}

static bool jse_apply_param_rule(JSEngine *e, uint32_t i, const JSEParamDecl *d) {
    float cur = e->paramValues[i].load(std::memory_order_relaxed);
    float want = d->def;
    for (uint32_t j = 0; j < JSE_MAX_PARAMS; ++j) {
        if (e->prevNames[j][0] && std::strcmp(d->name, e->prevNames[j]) == 0) {
            float v = e->prevValues[j];
            want = v < d->min ? d->min : v > d->max ? d->max : v;
            break;
        }
    }
    if (want == cur) return false;
    e->paramValues[i].store(want, std::memory_order_relaxed);
    return true;
}

static void jse_commit_param_decls(JSEngine *e) {
    for (uint32_t i = 0; i < JSE_MAX_PARAMS; ++i) {
        const JSEParamDecl *d = &e->stagingDecls[i];
        jse_copy_str(e->prevNames[i], sizeof(e->prevNames[i]), d->used ? d->name : "");
        if (!d->used && e->paramValues[i].load(std::memory_order_relaxed) != 0.0f) {
            e->paramValues[i].store(0.0f, std::memory_order_relaxed);
            e->stagingValuesChanged = true;
        }
    }
    std::lock_guard<std::mutex> lock(e->statusLock);
    std::memcpy(e->publishedDecls, e->stagingDecls, sizeof(e->publishedDecls));
    e->declsDirty = true;
    e->declsValuesChanged = e->declsValuesChanged || e->stagingValuesChanged;
    e->stagingValuesChanged = false;
}

// ── Native Callbacks ──────────────────────────────────────────────────

static JSValue jse_log_callback(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    auto *e = static_cast<JSEngine *>(JS_GetContextOpaque(ctx));
    if (!e) return JS_UNDEFINED;
    char line[512];
    size_t pos = 0;
    line[0] = '\0';
    for (int i = 0; i < argc && pos + 2 < sizeof(line); ++i) {
        char part[256];
        jse_val_to_cstr(ctx, argv[i], part, sizeof(part));
        if (i > 0 && pos + 1 < sizeof(line)) line[pos++] = ' ';
        size_t len = std::strlen(part);
        if (len > sizeof(line) - pos - 1) len = sizeof(line) - pos - 1;
        std::memcpy(line + pos, part, len);
        pos += len;
        line[pos] = '\0';
    }
    jse_log_append(e, line);
    return JS_UNDEFINED;
}

static JSValue jse_declare_param_callback(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    auto *e = static_cast<JSEngine *>(JS_GetContextOpaque(ctx));
    if (!e) return JS_UNDEFINED;
    if (!e->declsOpen) {
        return JS_ThrowTypeError(ctx, "param() must be called at top level or in init(), not in process()");
    }
    if (argc < 5) {
        return JS_ThrowTypeError(ctx, "param(): internal error (bad declaration)");
    }
    double idx = 0;
    JS_ToFloat64(ctx, &idx, argv[0]);
    if (!(idx >= 0 && idx < JSE_MAX_PARAMS)) {
        return JS_ThrowRangeError(ctx, "param(): too many parameters (max %d)", JSE_MAX_PARAMS);
    }
    auto uIdx = static_cast<uint32_t>(idx);
    JSEParamDecl *d = &e->stagingDecls[uIdx];
    std::memset(d, 0, sizeof(*d));
    d->used = true;
    jse_val_to_cstr(ctx, argv[1], d->name, sizeof(d->name));
    double minV = 0, maxV = 1, defV = 0;
    JS_ToFloat64(ctx, &minV, argv[2]);
    JS_ToFloat64(ctx, &maxV, argv[3]);
    JS_ToFloat64(ctx, &defV, argv[4]);
    d->min = static_cast<float>(minV);
    d->max = static_cast<float>(maxV);
    d->def = static_cast<float>(defV);
    if (argc > 5 && JS_IsString(argv[5])) jse_val_to_cstr(ctx, argv[5], d->unit, sizeof(d->unit));
    if (argc > 6 && JS_IsNumber(argv[6])) {
        int32_t c = 0;
        JS_ToInt32(ctx, &c, argv[6]);
        d->curve = static_cast<uint8_t>(c);
    }
    if (argc > 7 && JS_IsNumber(argv[7])) {
        double s = 0;
        JS_ToFloat64(ctx, &s, argv[7]);
        d->step = static_cast<float>(s);
    }
    if (argc > 8 && JS_IsString(argv[8])) jse_val_to_cstr(ctx, argv[8], d->choices, sizeof(d->choices));
    if (!(d->min < d->max)) d->max = d->min + 1.0f;
    if (d->def < d->min) d->def = d->min;
    if (d->def > d->max) d->def = d->max;
    if (d->step < 0) d->step = 0;
    if (!d->name[0]) std::snprintf(d->name, sizeof(d->name), "Param %u", uIdx + 1);
    if (jse_apply_param_rule(e, uIdx, d)) e->stagingValuesChanged = true;
    return JS_UNDEFINED;
}

static JSValue jse_media_request_callback(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    auto *e = static_cast<JSEngine *>(JS_GetContextOpaque(ctx));
    if (!e || argc < 1) return JS_UNDEFINED;
    char name[JSE_MEDIA_NAME_MAX];
    jse_val_to_cstr(ctx, argv[0], name, sizeof(name));
    std::lock_guard<std::mutex> lock(e->statusLock);
    bool dup = false;
    for (uint32_t i = 0; i < e->mediaRequestCount; ++i) {
        if (std::strcmp(e->mediaRequests[i], name) == 0) dup = true;
    }
    if (!dup && e->mediaRequestCount < JSE_MEDIA_MAX_REQUESTS) {
        jse_copy_str(e->mediaRequests[e->mediaRequestCount++], JSE_MEDIA_NAME_MAX, name);
    }
    return JS_UNDEFINED;
}

static JSValue jse_media_write_callback(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    auto *e = static_cast<JSEngine *>(JS_GetContextOpaque(ctx));
    if (!e) return JS_UNDEFINED;
    if (argc < 3 || !JS_IsObject(argv[1])) {
        return JS_ThrowTypeError(ctx, "media.write(name, [channels], { sampleRate })");
    }
    auto *w = static_cast<JSEMediaWrite *>(std::calloc(1, sizeof(JSEMediaWrite)));
    jse_val_to_cstr(ctx, argv[0], w->name, sizeof(w->name));
    JS_ToFloat64(ctx, &w->sampleRate, argv[2]);

    JSValue lenV = JS_GetPropertyStr(ctx, argv[1], "length");
    uint32_t n = 0;
    JS_ToUint32(ctx, &n, lenV);
    JS_FreeValue(ctx, lenV);

    if (n < 1 || n > JSE_MEDIA_MAX_CHANNELS) {
        std::free(w);
        return JS_ThrowRangeError(ctx, "media.write(): 1 to 8 channels");
    }

    JSValue global = JS_GetGlobalObject(ctx);
    JSValue f32Ctor = JS_GetPropertyStr(ctx, global, "Float32Array");
    JS_FreeValue(ctx, global);

    for (uint32_t c = 0; c < n; ++c) {
        JSValue chVal = JS_GetPropertyUint32(ctx, argv[1], c);
        int isF32 = JS_IsInstanceOf(ctx, chVal, f32Ctor);
        size_t byteOffset = 0, byteLength = 0, bpe = 0;
        JSValue ab = isF32 > 0 ? JS_GetTypedArrayBuffer(ctx, chVal, &byteOffset, &byteLength, &bpe) : JS_EXCEPTION;
        JS_FreeValue(ctx, chVal);
        if (isF32 <= 0 || JS_IsException(ab)) {
            if (JS_IsException(ab)) JS_FreeValue(ctx, JS_GetException(ctx));
            JS_FreeValue(ctx, f32Ctor);
            JSEngineFreeMediaWrite(w);
            return JS_ThrowTypeError(ctx, "media.write(): channels must be Float32Arrays");
        }
        size_t abSize = 0;
        uint8_t *abPtr = JS_GetArrayBuffer(ctx, &abSize, ab);
        uint32_t frames = static_cast<uint32_t>(byteLength / sizeof(float));
        if (c == 0) w->frames = frames;
        else if (frames < w->frames) w->frames = frames;
        w->data[c] = static_cast<float *>(std::malloc(byteLength ? byteLength : 4));
        if (abPtr && byteLength && byteOffset + byteLength <= abSize) {
            std::memcpy(w->data[c], abPtr + byteOffset, byteLength);
        }
        JS_FreeValue(ctx, ab);
    }
    JS_FreeValue(ctx, f32Ctor);

    w->channels = n;
    if (w->frames == 0 || static_cast<uint64_t>(w->frames) * n > 64u * 1024u * 1024u) {
        JSEngineFreeMediaWrite(w);
        return JS_ThrowRangeError(ctx, "media.write(): empty, or more than 64M samples");
    }

    JSEMediaWrite *head = e->mediaWrites.load(std::memory_order_relaxed);
    do { w->next = head; } while (!e->mediaWrites.compare_exchange_weak(head, w, std::memory_order_release, std::memory_order_relaxed));
    return JS_UNDEFINED;
}

// ── Context Lifecycle ─────────────────────────────────────────────────

static void jse_free_val(JSContext *ctx, JSValue *slot) {
    if (!JS_IsUndefined(*slot)) {
        JS_FreeValue(ctx, *slot);
        *slot = JS_UNDEFINED;
    }
}

static void jse_teardown_context(JSEngine *e) {
    if (!e->ctx) return;
    jse_free_val(e->ctx, &e->fnInit);
    jse_free_val(e->ctx, &e->fnProcess);
    jse_free_val(e->ctx, &e->fnReset);
    jse_free_val(e->ctx, &e->fnHostReset);
    jse_free_val(e->ctx, &e->fnDeliverMedia);
    jse_free_val(e->ctx, &e->fnSetMediaFiles);
    jse_free_val(e->ctx, &e->rt);
    jse_free_val(e->ctx, &e->jsInputs);
    jse_free_val(e->ctx, &e->jsOutputs);
    jse_free_val(e->ctx, &e->jsMidi);
    jse_free_val(e->ctx, &e->jsParams);
    jse_free_val(e->ctx, &e->jsProbes);
    JS_FreeContext(e->ctx);
    e->ctx = nullptr;
    if (e->qjsRt) {
        JS_FreeRuntime(e->qjsRt);
        e->qjsRt = nullptr;
    }
    e->ctxUsable = false;
    e->processValid = false;
    e->ctxCompiles = 0;
    e->watchdogArmed = false;
    e->watchdogFired = false;
}

static void jse_drain_media(JSEngine *e) {
    JSEMediaDelivery *d = e->mediaDeliveries.exchange(nullptr, std::memory_order_acq_rel);
    while (d) {
        JSEMediaDelivery *next = d->next;
        if (!JS_IsUndefined(e->fnDeliverMedia)) {
            JSContext *ctx = e->ctx;
            JSValue arr = JS_NewArray(ctx);
            for (uint32_t c = 0; c < d->channels; ++c) {
                JSValue ta = jse_make_typed_array_nocopy(
                    ctx, "Float32Array", d->data[c],
                    static_cast<size_t>(d->frames) * sizeof(float),
                    jse_free_media_bytes);
                d->data[c] = nullptr; // QuickJS owns it now
                JS_SetPropertyUint32(ctx, arr, c, ta);
            }
            JSValue args[5] = {
                JS_NewString(ctx, d->name),
                arr,
                JS_NewFloat64(ctx, d->sampleRate),
                JS_NewUint32(ctx, d->frames),
                JS_NewString(ctx, d->error)
            };
            jse_arm_watchdog(e, JSE_LIMIT_BLOCK);
            JSValue res = JS_Call(ctx, e->fnDeliverMedia, e->rt, 5, args);
            jse_disarm_watchdog(e);
            for (int i = 0; i < 5; ++i) JS_FreeValue(ctx, args[i]);
            if (JS_IsException(res)) {
                JSValue exc = JS_GetException(ctx);
                jse_report(e, "media", exc, "runtime.js", nullptr, JSE_LIMIT_BLOCK);
                JS_FreeValue(ctx, exc);
            } else {
                JS_FreeValue(ctx, res);
            }
        }
        for (uint32_t c = 0; c < JSE_MEDIA_MAX_CHANNELS; ++c) std::free(d->data[c]);
        std::free(d);
        d = next;
    }

    char *files = e->pendingMediaFiles.exchange(nullptr, std::memory_order_acq_rel);
    if (files) {
        std::free(e->mediaFilesJSON);
        e->mediaFilesJSON = files;
        if (!JS_IsUndefined(e->fnSetMediaFiles)) {
            JSValue arg = JS_NewString(e->ctx, files);
            jse_arm_watchdog(e, JSE_LIMIT_BLOCK);
            JSValue res = JS_Call(e->ctx, e->fnSetMediaFiles, e->rt, 1, &arg);
            jse_disarm_watchdog(e);
            JS_FreeValue(e->ctx, arg);
            if (JS_IsException(res)) {
                JSValue exc = JS_GetException(e->ctx);
                jse_report(e, "media", exc, "runtime.js", nullptr, JSE_LIMIT_BLOCK);
                JS_FreeValue(e->ctx, exc);
            } else {
                JS_FreeValue(e->ctx, res);
            }
        }
    }
}

static bool jse_create_context(JSEngine *e) {
    jse_teardown_context(e);
    if (!e->allocated) return false;

    e->qjsRt = JS_NewRuntime();
    if (!e->qjsRt) return false;
    JS_SetInterruptHandler(e->qjsRt, jse_interrupt_handler, e);
    JS_SetMaxStackSize(e->qjsRt, 512u * 1024u);
    JS_UpdateStackTop(e->qjsRt);

    e->ctx = JS_NewContext(e->qjsRt);
    if (!e->ctx) {
        JS_FreeRuntime(e->qjsRt);
        e->qjsRt = nullptr;
        return false;
    }
    JS_SetContextOpaque(e->ctx, e);
    JSContext *ctx = e->ctx;

    JSValue global = JS_GetGlobalObject(ctx);
    JS_SetPropertyStr(ctx, global, "sampleRate", JS_NewFloat64(ctx, e->sampleRate));
    JS_SetPropertyStr(ctx, global, "maxFrames",  JS_NewUint32(ctx, e->maxFrames));
    JS_SetPropertyStr(ctx, global, "numInputs",  JS_NewUint32(ctx, e->inChans));
    JS_SetPropertyStr(ctx, global, "numOutputs", JS_NewUint32(ctx, e->outChans));
    JS_SetPropertyStr(ctx, global, "log",            JS_NewCFunction(ctx, jse_log_callback, "log", 1));
    JS_SetPropertyStr(ctx, global, "__declareParam", JS_NewCFunction(ctx, jse_declare_param_callback, "__declareParam", 9));
    JS_SetPropertyStr(ctx, global, "__mediaRequest", JS_NewCFunction(ctx, jse_media_request_callback, "__mediaRequest", 1));
    JS_SetPropertyStr(ctx, global, "__mediaWrite",   JS_NewCFunction(ctx, jse_media_write_callback, "__mediaWrite", 3));
    JS_SetPropertyStr(ctx, global, "__nativeAcoustic", JS_NewCFunction(ctx, [](JSContext *c, JSValueConst, int argc, JSValueConst *argv) -> JSValue {
        auto *eng = static_cast<JSEngine *>(JS_GetContextOpaque(c));
        if (!eng || argc < 3 || eng->outChans < 2 || !eng->outBuf[0] || !eng->outBuf[1]) return JS_UNDEFINED;
        int32_t instId = 0, frames = 0, midiCount = 0;
        JS_ToInt32(c, &instId, argv[0]);
        JS_ToInt32(c, &frames, argv[1]);
        JS_ToInt32(c, &midiCount, argv[2]);
        if (frames <= 0) return JS_UNDEFINED;
        uint32_t nf = static_cast<uint32_t>(frames);
        if (nf > eng->maxFrames) nf = eng->maxFrames;
        uint32_t nm = midiCount > 0 ? static_cast<uint32_t>(midiCount) : 0u;
        if (nm > eng->midiCount) nm = eng->midiCount;
        double params[16] = {};
        int np = argc - 3;
        if (np > 16) np = 16;
        for (int i = 0; i < np; ++i) JS_ToFloat64(c, &params[i], argv[3 + i]);
        eng->nativeDsp.process(instId, eng->outBuf[0], eng->outBuf[1], nf, eng->midiBuf, nm, params, np, eng->sampleRate);
        return JS_UNDEFINED;
    }, "__nativeAcoustic", 12));

    e->jsInputs = JS_NewArray(ctx);
    for (uint32_t ch = 0; ch < e->inChans; ++ch) {
        JSValue ta = jse_make_typed_array_nocopy(ctx, "Float32Array", e->inBuf[ch],
                                                 static_cast<size_t>(e->maxFrames) * sizeof(float), nullptr);
        JS_SetPropertyUint32(ctx, e->jsInputs, ch, ta);
    }
    e->jsOutputs = JS_NewArray(ctx);
    for (uint32_t ch = 0; ch < e->outChans; ++ch) {
        JSValue ta = jse_make_typed_array_nocopy(ctx, "Float32Array", e->outBuf[ch],
                                                 static_cast<size_t>(e->maxFrames) * sizeof(float), nullptr);
        JS_SetPropertyUint32(ctx, e->jsOutputs, ch, ta);
    }
    e->jsMidi = jse_make_typed_array_nocopy(ctx, "Uint8Array", e->midiBuf, e->midiCap, nullptr);
    e->jsParams = jse_make_typed_array_nocopy(ctx, "Float32Array", e->paramValues, sizeof(e->paramValues), nullptr);
    JS_SetPropertyStr(ctx, global, "__params", JS_DupValue(ctx, e->jsParams));

    for (uint32_t i = 0; i < JSE_MAX_PROBES; ++i) e->probeValues[i].store(0.0f, std::memory_order_relaxed);
    e->jsProbes = jse_make_typed_array_nocopy(ctx, "Float32Array", e->probeValues, sizeof(e->probeValues), nullptr);
    JS_SetPropertyStr(ctx, global, "__probes", JS_DupValue(ctx, e->jsProbes));

    // Evaluate runtime.js
    const char *rtSrc = e->runtimeSource ? e->runtimeSource : kFallbackRuntime;
    jse_arm_watchdog(e, JSE_LIMIT_COMPILE);
    JSValue rtRes = JS_Eval(ctx, rtSrc, std::strlen(rtSrc), "runtime.js", JS_EVAL_TYPE_GLOBAL);
    jse_disarm_watchdog(e);
    if (JS_IsException(rtRes)) {
        JSValue exc = JS_GetException(ctx);
        jse_report(e, "runtime", exc, "runtime.js", nullptr, JSE_LIMIT_COMPILE);
        JS_FreeValue(ctx, exc);
        JS_FreeValue(ctx, global);
        return false;
    }
    JS_FreeValue(ctx, rtRes);

    JSValue rtObj = JS_GetPropertyStr(ctx, global, "__rt");
    JS_FreeValue(ctx, global);
    if (!JS_IsObject(rtObj)) {
        JS_FreeValue(ctx, rtObj);
        jse_status_set(e, true, "runtime error: runtime.js did not define __rt");
        return false;
    }
    e->rt = rtObj;

    auto getFn = [&](const char *name) -> JSValue {
        JSValue v = JS_GetPropertyStr(ctx, e->rt, name);
        if (JS_IsFunction(ctx, v)) return v;
        JS_FreeValue(ctx, v);
        return JS_UNDEFINED;
    };
    e->fnHostReset    = getFn("onHostReset");
    e->fnDeliverMedia = getFn("deliverMedia");
    e->fnSetMediaFiles = getFn("setMediaFiles");

    if (!JS_IsUndefined(e->fnSetMediaFiles) && e->mediaFilesJSON) {
        JSValue arg = JS_NewString(ctx, e->mediaFilesJSON);
        JSValue r = JS_Call(ctx, e->fnSetMediaFiles, e->rt, 1, &arg);
        JS_FreeValue(ctx, arg);
        JS_FreeValue(ctx, r);
    }

    e->ctxUsable = true;

    // Evaluate library (optional)
    if (e->librarySource && e->librarySource[0]) {
        const char *libName = e->libraryName ? e->libraryName : "library.js";
        jse_arm_watchdog(e, JSE_LIMIT_COMPILE);
        JSValue libRes = JS_Eval(ctx, e->librarySource, std::strlen(e->librarySource), libName, JS_EVAL_TYPE_GLOBAL);
        jse_disarm_watchdog(e);
        if (JS_IsException(libRes)) {
            JSValue exc = JS_GetException(ctx);
            jse_report_to(e, true, "library", exc, libName,
                          " \xE2\x80\x94 the patch runs without it", JSE_LIMIT_COMPILE);
            JS_FreeValue(ctx, exc);
            return true;
        }
        JS_FreeValue(ctx, libRes);
    }
    jse_library_status_clear(e);
    return true;
}

static void jse_compile(JSEngine *e) {
    if (!e->ctx || !e->ctxUsable || !e->currentSource) return;
    JSContext *ctx = e->ctx;

    std::string wrapped;
    wrapped.reserve(std::strlen(JSE_WRAP_PREFIX) + std::strlen(e->currentSource) + std::strlen(JSE_WRAP_SUFFIX) + 1);
    wrapped.append(JSE_WRAP_PREFIX);
    wrapped.append(e->currentSource);
    wrapped.append(JSE_WRAP_SUFFIX);

    const char *keep = e->processValid ? " \xE2\x80\x94 previous version still running" : "";

    std::memset(e->stagingDecls, 0, sizeof(e->stagingDecls));
    for (uint32_t i = 0; i < JSE_MAX_PARAMS; ++i)
        e->prevValues[i] = e->paramValues[i].load(std::memory_order_relaxed);
    e->stagingValuesChanged = false;
    e->declsOpen = true;

    JSValue newInit = JS_UNDEFINED;
    JSValue newProcess = JS_UNDEFINED;
    JSValue newReset = JS_UNDEFINED;
    bool ok = false;

    jse_arm_watchdog(e, JSE_LIMIT_COMPILE);
    JSValue result = JS_Eval(ctx, wrapped.c_str(), wrapped.size(), "dsp.js", JS_EVAL_TYPE_GLOBAL);
    jse_disarm_watchdog(e);

    if (JS_IsException(result)) {
        JSValue exc = JS_GetException(ctx);
        jse_report(e, "compile", exc, "dsp.js", keep, JSE_LIMIT_COMPILE);
        JS_FreeValue(ctx, exc);
        goto done;
    }

    if (!JS_IsObject(result)) {
        JS_FreeValue(ctx, result);
        jse_status_set(e, true, "compile error: runtime did not return hooks%s", keep);
        goto done;
    }

    {
        auto grabFn = [&](const char *name) -> JSValue {
            JSValue v = JS_GetPropertyStr(ctx, result, name);
            if (JS_IsFunction(ctx, v)) return v;
            JS_FreeValue(ctx, v);
            return JS_UNDEFINED;
        };
        newInit    = grabFn("init");
        newProcess = grabFn("process");
        newReset   = grabFn("reset");
    }
    JS_FreeValue(ctx, result);

    if (JS_IsUndefined(newProcess)) {
        jse_status_set(e, true, "compile error: no process(inputs, outputs) or processBlock(...) defined%s", keep);
        goto done;
    }

    if (!JS_IsUndefined(newInit)) {
        JSValue args[2] = {
            JS_NewFloat64(ctx, e->sampleRate),
            JS_NewUint32(ctx, e->maxFrames)
        };
        jse_arm_watchdog(e, JSE_LIMIT_COMPILE);
        JSValue initRes = JS_Call(ctx, newInit, JS_UNDEFINED, 2, args);
        jse_disarm_watchdog(e);
        JS_FreeValue(ctx, args[0]);
        JS_FreeValue(ctx, args[1]);
        if (JS_IsException(initRes)) {
            JSValue exc = JS_GetException(ctx);
            jse_report(e, "init()", exc, "dsp.js", keep, JSE_LIMIT_COMPILE);
            JS_FreeValue(ctx, exc);
            goto done;
        }
        JS_FreeValue(ctx, initRes);
    }

    ok = true;

done:
    e->declsOpen = false;
    if (!ok) {
        JS_FreeValue(ctx, newInit);
        JS_FreeValue(ctx, newProcess);
        JS_FreeValue(ctx, newReset);
        return;
    }

    jse_free_val(ctx, &e->fnInit);
    jse_free_val(ctx, &e->fnProcess);
    jse_free_val(ctx, &e->fnReset);
    e->fnInit = newInit;
    e->fnProcess = newProcess;
    e->fnReset = newReset;
    e->processValid = true;
    e->ctxCompiles++;
    jse_commit_param_decls(e);

    JS_RunGC(e->qjsRt);

    uint32_t nParams = 0;
    for (uint32_t i = 0; i < JSE_MAX_PARAMS; ++i)
        if (e->stagingDecls[i].used) ++nParams;

    jse_status_set(e, false,
                   "compiled OK \xE2\x80\x94 %s, %u param%s, %.0f Hz, %u in / %u out, blocks up to %u frames",
                   e->ctxCompiles == 1 ? "fresh state" : "state kept",
                   nParams, nParams == 1 ? "" : "s",
                   e->sampleRate, e->inChans, e->outChans, e->maxFrames);
}

static bool jse_check_syntax_live(JSEngine *e, const char *source, const char *urlName) {
    JS_UpdateStackTop(e->qjsRt);
    jse_arm_watchdog(e, JSE_LIMIT_COMPILE);
    JSValue v = JS_Eval(e->ctx, source, std::strlen(source), urlName,
                        JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
    jse_disarm_watchdog(e);
    if (JS_IsException(v)) {
        JSValue exc = JS_GetException(e->ctx);
        jse_report_to(e, true, "library", exc, urlName,
                      " \xE2\x80\x94 the previous library is still running", JSE_LIMIT_COMPILE);
        JS_FreeValue(e->ctx, exc);
        return false;
    }
    JS_FreeValue(e->ctx, v);
    return true;
}

// ── Public API ────────────────────────────────────────────────────────

extern "C" bool JSEngineCheckSyntax(const char *source, bool asPatch, const char *urlName,
                                    char *err, size_t errCap) {
    if (err && errCap) err[0] = '\0';
    if (!source) return true;

    JSRuntime *rt = JS_NewRuntime();
    if (!rt) return true;
    JS_SetMaxStackSize(rt, 512u * 1024u);
    JS_UpdateStackTop(rt);
    JSContext *ctx = JS_NewContext(rt);
    if (!ctx) { JS_FreeRuntime(rt); return true; }

    std::string text;
    const char *srcPtr = source;
    size_t srcLen = std::strlen(source);
    if (asPatch) {
        text.reserve(std::strlen(JSE_WRAP_PREFIX) + srcLen + std::strlen(JSE_WRAP_SUFFIX) + 1);
        text.append(JSE_WRAP_PREFIX);
        text.append(source);
        text.append(JSE_WRAP_SUFFIX);
        srcPtr = text.c_str();
        srcLen = text.size();
    }
    const char *url = urlName ? urlName : (asPatch ? "dsp.js" : "library.js");
    JSValue v = JS_Eval(ctx, srcPtr, srcLen, url, JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
    bool ok = !JS_IsException(v);
    if (!ok) {
        JSValue exc = JS_GetException(ctx);
        if (err && errCap) {
            jse_format_exception(ctx, exc, asPatch ? "compile" : "library", url,
                                 asPatch ? " \xE2\x80\x94 previous version still running"
                                         : " \xE2\x80\x94 the previous library is still running",
                                 err, errCap);
        }
        JS_FreeValue(ctx, exc);
    } else {
        JS_FreeValue(ctx, v);
    }
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    return ok;
}

static void jse_free_pending(JSEPending *p) {
    if (!p) return;
    std::free(p->source);
    std::free(p->decls);
    delete p;
}

static void jse_free_library_pending(JSELibraryPending *p) {
    if (!p) return;
    std::free(p->source);
    std::free(p->name);
    delete p;
}

extern "C" JSEngine *JSEngineCreate(void) {
    auto *e = new JSEngine();
    for (uint32_t i = 0; i < JSE_MAX_PARAMS; ++i) e->paramValues[i].store(0.0f, std::memory_order_relaxed);
    for (uint32_t i = 0; i < JSE_MAX_PROBES; ++i) e->probeValues[i].store(0.0f, std::memory_order_relaxed);
    jse_status_set(e, false, "Waiting for first render\xE2\x80\xA6");
    return e;
}

extern "C" void JSEngineDestroy(JSEngine *e) {
    if (!e) return;
    JSEngineDeallocate(e);
    jse_free_pending(e->pending.exchange(nullptr));
    jse_free_library_pending(e->pendingLibrary.exchange(nullptr));
    std::free(e->currentSource);
    std::free(e->runtimeSource);
    std::free(e->librarySource);
    std::free(e->libraryName);
    JSEMediaDelivery *d = e->mediaDeliveries.exchange(nullptr);
    while (d) {
        JSEMediaDelivery *n = d->next;
        for (uint32_t c = 0; c < JSE_MEDIA_MAX_CHANNELS; ++c) std::free(d->data[c]);
        std::free(d);
        d = n;
    }
    JSEMediaWrite *w = e->mediaWrites.exchange(nullptr);
    while (w) {
        JSEMediaWrite *n = w->next;
        JSEngineFreeMediaWrite(w);
        w = n;
    }
    std::free(e->pendingMediaFiles.exchange(nullptr));
    std::free(e->mediaFilesJSON);
    delete e;
}

extern "C" void JSEngineSetRuntimeSource(JSEngine *e, const char *utf8Runtime) {
    std::free(e->runtimeSource);
    e->runtimeSource = utf8Runtime ? jse_strdup(utf8Runtime) : nullptr;
}

extern "C" void JSEngineSetLibrarySource(JSEngine *e, const char *utf8Source, const char *utf8Name) {
    auto *p = new JSELibraryPending();
    p->source = jse_strdup(utf8Source ? utf8Source : "");
    p->name = jse_strdup(utf8Name && utf8Name[0] ? utf8Name : "library.js");
    jse_free_library_pending(e->pendingLibrary.exchange(p, std::memory_order_acq_rel));
}

extern "C" void JSEngineSetPendingSourceWithDecls(JSEngine *e, const char *utf8Source,
                                                  const JSEParamDecl *decls) {
    auto *p = new JSEPending();
    p->source = jse_strdup(utf8Source ? utf8Source : "");
    p->decls = nullptr;
    if (decls) {
        p->decls = static_cast<JSEParamDecl *>(std::malloc(sizeof(JSEParamDecl) * JSE_MAX_PARAMS));
        std::memcpy(p->decls, decls, sizeof(JSEParamDecl) * JSE_MAX_PARAMS);
    }
    jse_free_pending(e->pending.exchange(p, std::memory_order_acq_rel));
}

extern "C" void JSEngineSetPendingSource(JSEngine *e, const char *utf8Source) {
    JSEngineSetPendingSourceWithDecls(e, utf8Source, nullptr);
}

extern "C" void JSEngineSetPendingSourceResettingParams(JSEngine *e, const char *utf8Source) {
    JSEParamDecl none[JSE_MAX_PARAMS];
    std::memset(none, 0, sizeof(none));
    JSEngineSetPendingSourceWithDecls(e, utf8Source, none);
}

extern "C" void JSEngineRequestReset(JSEngine *e) {
    e->pendingReset.store(true, std::memory_order_release);
}

extern "C" void JSEngineRequestHostReset(JSEngine *e) {
    e->pendingHostReset.store(true, std::memory_order_release);
}

extern "C" void JSEngineAllocate(JSEngine *e, double sampleRate, uint32_t maxFrames,
                                 uint32_t inChannels, uint32_t outChannels) {
    jse_teardown_context(e);
    for (uint32_t ch = 0; ch < JSE_MAX_CHANNELS; ++ch) {
        std::free(e->inBuf[ch]);  e->inBuf[ch] = nullptr;
        std::free(e->outBuf[ch]); e->outBuf[ch] = nullptr;
    }
    std::free(e->midiBuf); e->midiBuf = nullptr;

    if (maxFrames == 0) maxFrames = 1;
    if (inChannels  > JSE_MAX_CHANNELS) inChannels  = JSE_MAX_CHANNELS;
    if (outChannels > JSE_MAX_CHANNELS) outChannels = JSE_MAX_CHANNELS;

    e->sampleRate = sampleRate;
    e->maxFrames  = maxFrames;
    e->inChans    = inChannels;
    e->outChans   = outChannels;

    for (uint32_t ch = 0; ch < inChannels; ++ch)
        e->inBuf[ch] = static_cast<float *>(std::calloc(maxFrames, sizeof(float)));
    for (uint32_t ch = 0; ch < outChannels; ++ch)
        e->outBuf[ch] = static_cast<float *>(std::calloc(maxFrames, sizeof(float)));

    e->midiCap = JSE_MIDI_MAX_EVENTS * JSE_MIDI_RECORD_SIZE;
    e->midiBuf = static_cast<uint8_t *>(std::calloc(1, e->midiCap));
    e->midiCount = 0;

    e->allocated = true;
    e->needsRebuild = true;
}

extern "C" void JSEngineDeallocate(JSEngine *e) {
    jse_teardown_context(e);
    e->nativeDsp.reset();
    for (uint32_t ch = 0; ch < JSE_MAX_CHANNELS; ++ch) {
        std::free(e->inBuf[ch]);  e->inBuf[ch] = nullptr;
        std::free(e->outBuf[ch]); e->outBuf[ch] = nullptr;
    }
    std::free(e->midiBuf); e->midiBuf = nullptr;
    e->allocated = false;
}

extern "C" float *JSEngineInputChannel(JSEngine *e, uint32_t channel) {
    return (channel < e->inChans) ? e->inBuf[channel] : nullptr;
}

extern "C" float *JSEngineOutputChannel(JSEngine *e, uint32_t channel) {
    return (channel < e->outChans) ? e->outBuf[channel] : nullptr;
}

extern "C" void JSEngineZeroInputs(JSEngine *e, uint32_t frames) {
    if (frames > e->maxFrames) frames = e->maxFrames;
    for (uint32_t ch = 0; ch < e->inChans; ++ch)
        std::memset(e->inBuf[ch], 0, frames * sizeof(float));
}

extern "C" void JSEngineZeroOutputs(JSEngine *e, uint32_t frames) {
    if (frames > e->maxFrames) frames = e->maxFrames;
    for (uint32_t ch = 0; ch < e->outChans; ++ch)
        std::memset(e->outBuf[ch], 0, frames * sizeof(float));
}

extern "C" void JSEngineClearMIDI(JSEngine *e) {
    e->midiCount = 0;
}

extern "C" void JSEngineQueueMIDI(JSEngine *e, const uint8_t *data, uint32_t length) {
    if (length == 0 || length > 3) return;
    uint32_t head = e->midiQueueHead.load(std::memory_order_relaxed);
    uint32_t tail = e->midiQueueTail.load(std::memory_order_acquire);
    if (head - tail >= JSE_MIDI_QUEUE) return;
    uint8_t *r = e->midiQueue[head % JSE_MIDI_QUEUE];
    r[0] = static_cast<uint8_t>(length);
    r[1] = data[0];
    r[2] = length > 1 ? data[1] : 0;
    r[3] = length > 2 ? data[2] : 0;
    e->midiQueueHead.store(head + 1, std::memory_order_release);
}

extern "C" void JSEngineDrainQueuedMIDI(JSEngine *e) {
    uint32_t tail = e->midiQueueTail.load(std::memory_order_relaxed);
    uint32_t head = e->midiQueueHead.load(std::memory_order_acquire);
    while (tail != head) {
        const uint8_t *r = e->midiQueue[tail % JSE_MIDI_QUEUE];
        JSEnginePushMIDI(e, 0, r + 1, r[0]);
        ++tail;
    }
    e->midiQueueTail.store(tail, std::memory_order_release);
}

extern "C" void JSEnginePushMIDI(JSEngine *e, uint32_t frameOffset,
                                 const uint8_t *data, uint32_t length) {
    if (!e->midiBuf || length == 0 || length > 3) return;
    uint32_t idx = e->midiCount;
    if ((idx + 1) * JSE_MIDI_RECORD_SIZE > e->midiCap) return;
    uint8_t *r = e->midiBuf + idx * JSE_MIDI_RECORD_SIZE;
    r[0] = static_cast<uint8_t>(frameOffset & 0xFF);
    r[1] = static_cast<uint8_t>((frameOffset >> 8) & 0xFF);
    r[2] = static_cast<uint8_t>(length);
    r[3] = data[0];
    r[4] = length > 1 ? data[1] : 0;
    r[5] = length > 2 ? data[2] : 0;
    r[6] = 0;
    r[7] = 0;
    e->midiCount++;
}

extern "C" bool JSEngineProcess(JSEngine *e, uint32_t frames) {
    if (!e->allocated) return false;

    // Audio hosts (including REAPER) may invoke process() from different worker
    // threads across blocks. Refresh QuickJS's stack top on every block so
    // js_check_stack_overflow() compares against the active thread's stack.
    if (e->qjsRt) JS_UpdateStackTop(e->qjsRt);

    if (e->pendingReset.exchange(false, std::memory_order_acq_rel)) {
        jse_teardown_context(e);
        e->needsRebuild = true;
    }

    JSELibraryPending *lp = e->pendingLibrary.exchange(nullptr, std::memory_order_acq_rel);
    if (lp) {
        bool same = (e->librarySource ? std::strcmp(lp->source, e->librarySource) == 0 : lp->source[0] == '\0');
        if (same) {
            std::free(e->libraryName); e->libraryName = lp->name; lp->name = nullptr;
            JSEngineRepublishStatus(e);
        } else if (lp->source[0] && e->ctx && e->ctxUsable && !jse_check_syntax_live(e, lp->source, lp->name)) {
            // reported; nothing changes
        } else {
            std::free(e->librarySource); e->librarySource = lp->source; lp->source = nullptr;
            std::free(e->libraryName);   e->libraryName = lp->name;     lp->name = nullptr;
            jse_teardown_context(e);
            e->needsRebuild = true;
        }
        jse_free_library_pending(lp);
    }

    JSEPending *p = e->pending.exchange(nullptr, std::memory_order_acq_rel);
    if (p) {
        std::free(e->currentSource);
        e->currentSource = p->source;
        p->source = nullptr;
        if (p->decls) {
            for (uint32_t i = 0; i < JSE_MAX_PARAMS; ++i)
                jse_copy_str(e->prevNames[i], sizeof(e->prevNames[i]), p->decls[i].used ? p->decls[i].name : "");
        }
        jse_free_pending(p);
        e->needsRebuild = true;
    }

    if (!e->ctx) {
        if (!jse_create_context(e)) return false;
    }
    if (e->needsRebuild) {
        e->needsRebuild = false;
        jse_compile(e);
    }

    if (e->ctxUsable) jse_drain_media(e);

    if (e->pendingHostReset.exchange(false, std::memory_order_acq_rel) &&
        !JS_IsUndefined(e->fnHostReset) && e->ctxUsable) {
        jse_arm_watchdog(e, JSE_LIMIT_BLOCK);
        JSValue r = JS_Call(e->ctx, e->fnHostReset, e->rt, 0, nullptr);
        jse_disarm_watchdog(e);
        if (JS_IsException(r)) {
            JSValue exc = JS_GetException(e->ctx);
            jse_report(e, "reset()", exc, "dsp.js", nullptr, JSE_LIMIT_BLOCK);
            JS_FreeValue(e->ctx, exc);
        } else {
            JS_FreeValue(e->ctx, r);
        }
    }

    if (!e->processValid || JS_IsUndefined(e->fnProcess)) return false;

    JSContext *ctx = e->ctx;
    JSValue args[5] = {
        e->jsInputs,
        e->jsOutputs,
        JS_NewUint32(ctx, frames),
        e->jsMidi,
        JS_NewUint32(ctx, e->midiCount)
    };

    auto t0 = std::chrono::steady_clock::now();
    jse_arm_watchdog(e, JSE_LIMIT_BLOCK);
    JSValue res = JS_Call(ctx, e->fnProcess, JS_UNDEFINED, 5, args);
    jse_disarm_watchdog(e);
    auto t1 = std::chrono::steady_clock::now();

    JS_FreeValue(ctx, args[2]);
    JS_FreeValue(ctx, args[4]);

    if (JS_IsException(res)) {
        JSValue exc = JS_GetException(ctx);
        jse_report(e, "process()", exc, "dsp.js",
                   " \xE2\x80\x94 muted until the next save", JSE_LIMIT_BLOCK);
        JS_FreeValue(ctx, exc);
        e->processValid = false;
        return false;
    }
    JS_FreeValue(ctx, res);

    if (frames > 0 && e->sampleRate > 0) {
        double spent = std::chrono::duration<double>(t1 - t0).count();
        float load = static_cast<float>(spent / (static_cast<double>(frames) / e->sampleRate));
        float recent = e->loadRecent.load(std::memory_order_relaxed);
        recent += (load - recent) * 0.1f;
        e->loadRecent.store(recent, std::memory_order_relaxed);
        float peak = e->loadPeak.load(std::memory_order_relaxed);
        peak = load > peak ? load : peak * 0.995f;
        e->loadPeak.store(peak, std::memory_order_relaxed);
    }
    return true;
}

extern "C" void JSEngineGetLoad(JSEngine *e, float *recent, float *peak) {
    if (recent) *recent = e->loadRecent.load(std::memory_order_relaxed);
    if (peak)   *peak   = e->loadPeak.load(std::memory_order_relaxed);
}

// ── Media ─────────────────────────────────────────────────────────────

extern "C" uint32_t JSEngineCopyMediaRequests(JSEngine *e, char out[][JSE_MEDIA_NAME_MAX], uint32_t cap) {
    std::lock_guard<std::mutex> lock(e->statusLock);
    uint32_t n = e->mediaRequestCount < cap ? e->mediaRequestCount : cap;
    for (uint32_t i = 0; i < n; ++i) jse_copy_str(out[i], JSE_MEDIA_NAME_MAX, e->mediaRequests[i]);
    e->mediaRequestCount = 0;
    return n;
}

extern "C" void JSEngineDeliverMedia(JSEngine *e, const char *name, uint32_t channels, uint32_t frames,
                                     double sampleRate, const float *const *data, const char *error) {
    if (channels > JSE_MEDIA_MAX_CHANNELS) channels = JSE_MEDIA_MAX_CHANNELS;
    auto *d = static_cast<JSEMediaDelivery *>(std::calloc(1, sizeof(JSEMediaDelivery)));
    jse_copy_str(d->name, sizeof(d->name), name ? name : "");
    jse_copy_str(d->error, sizeof(d->error), error ? error : "");
    d->sampleRate = sampleRate;
    d->frames = frames;
    d->channels = (error && error[0]) ? 0 : channels;
    for (uint32_t c = 0; c < d->channels; ++c) {
        size_t bytes = static_cast<size_t>(frames) * sizeof(float);
        d->data[c] = static_cast<float *>(std::malloc(bytes ? bytes : 4));
        if (data && data[c] && bytes) std::memcpy(d->data[c], data[c], bytes);
        else if (bytes) std::memset(d->data[c], 0, bytes);
    }
    JSEMediaDelivery *head = e->mediaDeliveries.load(std::memory_order_relaxed);
    do { d->next = head; } while (!e->mediaDeliveries.compare_exchange_weak(head, d, std::memory_order_release, std::memory_order_relaxed));
}

extern "C" void JSEngineSetMediaFiles(JSEngine *e, const char *json) {
    std::free(e->pendingMediaFiles.exchange(jse_strdup(json ? json : "[]"), std::memory_order_acq_rel));
}

extern "C" JSEMediaWrite *JSEngineTakeMediaWrites(JSEngine *e) {
    return e->mediaWrites.exchange(nullptr, std::memory_order_acq_rel);
}

extern "C" void JSEngineFreeMediaWrite(JSEMediaWrite *w) {
    if (!w) return;
    for (uint32_t c = 0; c < JSE_MEDIA_MAX_CHANNELS; ++c) std::free(w->data[c]);
    std::free(w);
}
