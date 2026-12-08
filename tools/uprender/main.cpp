//
//  uprender — Cross-platform headless renderer for Universal Plug-In DSP code.
//  Links src/engine/JSEngine.cpp + UPFingerprint.cpp directly.
//

#include "UPFingerprint.h"
#include "JSEngine.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

namespace fs = std::filesystem;

#define MAX_MIDI 4096
#define MAX_SWAPS 16
#define MAX_EXPECT 16

typedef struct { uint64_t sample; uint8_t bytes[3]; uint32_t len; } MidiEv;
typedef struct { uint32_t block; char *source; int isSwitch; } Swap;
typedef struct { uint32_t ch; double min, max; } Expect;
typedef struct { uint32_t block, index; float value; } ParamSet;
typedef struct { uint32_t index; char name[JSE_PARAM_NAME_MAX]; float min, max, def; } ExpectDecl;
typedef struct { uint32_t index; float min, max; } ExpectValue;

static void copy_str(char *dst, size_t cap, const char *src) {
    if (!dst || cap == 0) return;
    if (!src) { dst[0] = '\0'; return; }
    size_t n = std::strlen(src);
    if (n >= cap) n = cap - 1;
    std::memcpy(dst, src, n);
    dst[n] = '\0';
}

static char *read_file(const char *path) {
    FILE *f = std::fopen(path, "rb");
    if (!f) return nullptr;
    std::fseek(f, 0, SEEK_END);
    long n = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    if (n < 0) { std::fclose(f); return nullptr; }
    char *buf = static_cast<char *>(std::malloc(static_cast<size_t>(n) + 1));
    if (!buf) { std::fclose(f); return nullptr; }
    if (n > 0 && std::fread(buf, 1, static_cast<size_t>(n), f) != static_cast<size_t>(n)) {
        std::free(buf);
        std::fclose(f);
        return nullptr;
    }
    buf[n] = '\0';
    std::fclose(f);
    return buf;
}

static int hexval(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int parse_midi(const char *arg, MidiEv *ev) {
    const char *colon = std::strchr(arg, ':');
    if (!colon) return 0;
    ev->sample = std::strtoull(arg, nullptr, 10);
    const char *hex = colon + 1;
    size_t n = std::strlen(hex);
    if (n == 0 || n % 2 || n / 2 > 3) return 0;
    ev->len = static_cast<uint32_t>(n / 2);
    for (uint32_t i = 0; i < ev->len; ++i) {
        int hi = hexval(hex[2 * i]), lo = hexval(hex[2 * i + 1]);
        if (hi < 0 || lo < 0) return 0;
        ev->bytes[i] = static_cast<uint8_t>(hi * 16 + lo);
    }
    return 1;
}

static uint32_t rng_state = 0x12345678u;
static float frand(void) {
    rng_state ^= rng_state << 13;
    rng_state ^= rng_state >> 17;
    rng_state ^= rng_state << 5;
    return static_cast<float>(static_cast<double>(rng_state) / 2147483648.0) - 1.0f;
}

static void write_u32(FILE *f, uint32_t v) { std::fwrite(&v, 4, 1, f); }
static void write_u16(FILE *f, uint16_t v) { std::fwrite(&v, 2, 1, f); }

static int write_wav(const char *path, const float *interleaved, uint32_t frames,
                     uint32_t channels, uint32_t sr) {
    FILE *f = std::fopen(path, "wb");
    if (!f) return 0;
    uint32_t dataBytes = frames * channels * 4;
    std::fwrite("RIFF", 1, 4, f); write_u32(f, 36 + dataBytes); std::fwrite("WAVE", 1, 4, f);
    std::fwrite("fmt ", 1, 4, f); write_u32(f, 16);
    write_u16(f, 3); write_u16(f, static_cast<uint16_t>(channels));
    write_u32(f, sr); write_u32(f, sr * channels * 4);
    write_u16(f, static_cast<uint16_t>(channels * 4)); write_u16(f, 32);
    std::fwrite("data", 1, 4, f); write_u32(f, dataBytes);
    std::fwrite(interleaved, 4, static_cast<size_t>(frames) * channels, f);
    std::fclose(f);
    return 1;
}

static int read_wav(const char *path, float **chans, uint32_t *channels, uint32_t *frames, double *sr) {
    FILE *f = std::fopen(path, "rb");
    if (!f) return 0;
    char id[4]; uint32_t sz = 0; uint16_t fmt = 0, nch = 0, bits = 0; uint32_t rate = 0; int ok = 0;
    if (std::fread(id, 1, 4, f) != 4 || std::memcmp(id, "RIFF", 4) ||
        std::fread(&sz, 4, 1, f) != 1 || std::fread(id, 1, 4, f) != 4 || std::memcmp(id, "WAVE", 4)) {
        std::fclose(f); return 0;
    }
    while (std::fread(id, 1, 4, f) == 4 && std::fread(&sz, 4, 1, f) == 1) {
        if (!std::memcmp(id, "fmt ", 4)) {
            long at = std::ftell(f);
            std::fread(&fmt, 2, 1, f); std::fread(&nch, 2, 1, f); std::fread(&rate, 4, 1, f);
            std::fseek(f, 6, SEEK_CUR); std::fread(&bits, 2, 1, f);
            std::fseek(f, at + static_cast<long>(sz + (sz & 1)), SEEK_SET);
        } else if (!std::memcmp(id, "data", 4)) {
            if (!nch || nch > JSE_MEDIA_MAX_CHANNELS || bits < 8) break;
            uint32_t bps = bits / 8, n = sz / (bps * nch);
            for (uint32_t c = 0; c < nch; ++c)
                chans[c] = static_cast<float *>(std::calloc(n ? n : 1, sizeof(float)));
            for (uint32_t i = 0; i < n; ++i) {
                for (uint32_t c = 0; c < nch; ++c) {
                    if (fmt == 3 && bits == 32) { float v = 0; std::fread(&v, 4, 1, f); chans[c][i] = v; }
                    else if (fmt == 1 && bits == 16) { int16_t v = 0; std::fread(&v, 2, 1, f); chans[c][i] = v / 32768.0f; }
                    else { std::fseek(f, static_cast<long>(bps), SEEK_CUR); }
                }
            }
            *channels = nch; *frames = n; *sr = rate; ok = 1; break;
        } else {
            std::fseek(f, static_cast<long>(sz + (sz & 1)), SEEK_CUR);
        }
    }
    std::fclose(f);
    return ok;
}

static void media_set_files(JSEngine *e, const char *dir) {
    std::string json = "[";
    bool first = true;
    std::error_code ec;
    for (const auto &ent : fs::directory_iterator(fs::u8path(dir), ec)) {
        std::string name = ent.path().filename().u8string();
        if (name.empty() || name[0] == '.') continue;
        if (!first) json.push_back(',');
        first = false;
        json.push_back('"');
        json.append(name);
        json.push_back('"');
    }
    json.push_back(']');
    JSEngineSetMediaFiles(e, json.c_str());
}

static void media_service(JSEngine *e, const char *dir, int quiet) {
    char names[JSE_MEDIA_MAX_REQUESTS][JSE_MEDIA_NAME_MAX];
    uint32_t n = JSEngineCopyMediaRequests(e, names, JSE_MEDIA_MAX_REQUESTS);
    for (uint32_t i = 0; i < n; ++i) {
        std::string path = std::string(dir) + "/" + names[i];
        float *chans[JSE_MEDIA_MAX_CHANNELS] = {};
        uint32_t channels = 0, frames = 0; double sr = 0;
        if (read_wav(path.c_str(), chans, &channels, &frames, &sr)) {
            JSEngineDeliverMedia(e, names[i], channels, frames, sr,
                                 const_cast<const float *const *>(chans), nullptr);
            for (uint32_t c = 0; c < channels; ++c) std::free(chans[c]);
            if (!quiet) std::fprintf(stderr, "[media] delivered %s (%u ch, %u frames)\n", names[i], channels, frames);
        } else {
            JSEngineDeliverMedia(e, names[i], 0, 0, 0, nullptr, "no such file, or not a WAV uprender can read");
            if (!quiet) std::fprintf(stderr, "[media] %s: not found\n", names[i]);
        }
    }
    JSEMediaWrite *w = JSEngineTakeMediaWrites(e);
    while (w) {
        JSEMediaWrite *next = w->next;
        float *inter = static_cast<float *>(std::malloc(static_cast<size_t>(w->frames) * w->channels * sizeof(float)));
        for (uint32_t i = 0; i < w->frames; ++i)
            for (uint32_t c = 0; c < w->channels; ++c)
                inter[i * w->channels + c] = w->data[c][i];
        std::string path = std::string(dir) + "/" + w->name;
        if (write_wav(path.c_str(), inter, w->frames, w->channels, static_cast<uint32_t>(w->sampleRate))) {
            if (!quiet) std::fprintf(stderr, "[media] wrote %s (%u frames)\n", w->name, w->frames);
        } else {
            std::fprintf(stderr, "[media] could not write %s\n", path.c_str());
        }
        std::free(inter);
        JSEngineFreeMediaWrite(w);
        w = next;
    }
    media_set_files(e, dir);
}

static void usage(void) {
    std::fprintf(stderr,
        "usage: uprender file.js [--sr N] [--frames N] [--blocks N] [--in N] [--out N]\n"
        "                [--runtime runtime.js] [--library library.js] [--swap-library-at <block>:<file.js>]...\n"
        "                [--input silence|sine[:freq[:amp]]|impulse|noise]\n"
        "                [--midi <sample>:<hex>]... [--swap-at <block>:<file.js>]...\n"
        "                [--reset-at <block>]... [--host-reset-at <block>]...\n"
        "                [--wav out.wav] [--expect-rms <ch>:<min>:<max>]... [--quiet]\n"
        "                [--inject <block>:<hexbytes>]...\n");
}

int main(int argc, char **argv) {
    if (argc < 2) { usage(); return 3; }
    const char *path = nullptr;
    double sr = 48000; uint32_t frames = 512, blocks = 200, inCh = 2, outCh = 2;
    const char *inputKind = "silence"; double inFreq = 440, inAmp = 0.5;
    MidiEv midi[MAX_MIDI]; uint32_t nMidi = 0;
    MidiEv inject[MAX_MIDI]; uint32_t nInject = 0;
    Swap swaps[MAX_SWAPS]; uint32_t nSwaps = 0;
    uint32_t resets[MAX_SWAPS]; uint32_t nResets = 0;
    uint32_t hostResets[MAX_SWAPS]; uint32_t nHostResets = 0;
    Expect expects[MAX_EXPECT]; uint32_t nExpect = 0;
    ParamSet paramSets[MAX_EXPECT]; uint32_t nParamSets = 0;
    ExpectDecl expectDecls[MAX_EXPECT]; uint32_t nExpectDecls = 0;
    ExpectValue expectValues[MAX_EXPECT]; uint32_t nExpectValues = 0;
    ExpectValue expectProbes[MAX_EXPECT]; uint32_t nExpectProbes = 0;
    int printDecls = 0;
    const char *wavPath = nullptr;
    const char *mediaDir = nullptr; int quiet = 0;
    const char *runtimePath = "resources/runtime.js"; int runtimeExplicit = 0;
    const char *libraryPath = "resources/default-library/library.js"; int libraryExplicit = 0;
    Swap fwSwaps[MAX_SWAPS]; uint32_t nFwSwaps = 0;

    for (int i = 1; i < argc; ++i) {
        const char *a = argv[i];
        #define NEXT() (i + 1 < argc ? argv[++i] : (usage(), std::exit(3), static_cast<char *>(nullptr)))
        if (a[0] != '-') { path = a; }
        else if (!std::strcmp(a, "--fingerprint")) {
            char hex[65];
            const char *dir = NEXT();
            if (UPFingerprintFolder(dir, hex) != 0) { std::fprintf(stderr, "cannot fingerprint %s\n", dir); return 3; }
            std::printf("%s\n", hex);
            return 0;
        }
        else if (!std::strcmp(a, "--sr")) sr = std::atof(NEXT());
        else if (!std::strcmp(a, "--frames")) frames = static_cast<uint32_t>(std::atoi(NEXT()));
        else if (!std::strcmp(a, "--blocks")) blocks = static_cast<uint32_t>(std::atoi(NEXT()));
        else if (!std::strcmp(a, "--in")) inCh = static_cast<uint32_t>(std::atoi(NEXT()));
        else if (!std::strcmp(a, "--out")) outCh = static_cast<uint32_t>(std::atoi(NEXT()));
        else if (!std::strcmp(a, "--input")) {
            char *spec = NEXT();
            char *c1 = std::strchr(spec, ':');
            if (c1) { *c1 = '\0'; inFreq = std::atof(c1 + 1); char *c2 = std::strchr(c1 + 1, ':'); if (c2) inAmp = std::atof(c2 + 1); }
            inputKind = spec;
        }
        else if (!std::strcmp(a, "--midi")) {
            if (nMidi >= MAX_MIDI || !parse_midi(NEXT(), &midi[nMidi])) { std::fprintf(stderr, "bad --midi\n"); return 3; }
            nMidi++;
        }
        else if (!std::strcmp(a, "--inject")) {
            if (nInject >= MAX_MIDI || !parse_midi(NEXT(), &inject[nInject])) { std::fprintf(stderr, "bad --inject\n"); return 3; }
            nInject++;
        }
        else if (!std::strcmp(a, "--swap-at") || !std::strcmp(a, "--switch-at")) {
            int isSwitch = !std::strcmp(a, "--switch-at");
            char *spec = NEXT(); char *c = std::strchr(spec, ':');
            if (!c || nSwaps >= MAX_SWAPS) { std::fprintf(stderr, "bad %s\n", a); return 3; }
            *c = '\0';
            swaps[nSwaps].block = static_cast<uint32_t>(std::atoi(spec));
            swaps[nSwaps].source = read_file(c + 1);
            swaps[nSwaps].isSwitch = isSwitch;
            if (!swaps[nSwaps].source) { std::fprintf(stderr, "cannot read %s\n", c + 1); return 3; }
            nSwaps++;
        }
        else if (!std::strcmp(a, "--reset-at")) {
            if (nResets >= MAX_SWAPS) { std::fprintf(stderr, "too many --reset-at\n"); return 3; }
            resets[nResets++] = static_cast<uint32_t>(std::atoi(NEXT()));
        }
        else if (!std::strcmp(a, "--host-reset-at")) {
            if (nHostResets >= MAX_SWAPS) { std::fprintf(stderr, "too many --host-reset-at\n"); return 3; }
            hostResets[nHostResets++] = static_cast<uint32_t>(std::atoi(NEXT()));
        }
        else if (!std::strcmp(a, "--param-at")) {
            ParamSet ps;
            if (std::sscanf(NEXT(), "%u:%u=%f", &ps.block, &ps.index, &ps.value) != 3 || nParamSets >= MAX_EXPECT) {
                std::fprintf(stderr, "bad --param-at\n"); return 3;
            }
            paramSets[nParamSets++] = ps;
        }
        else if (!std::strcmp(a, "--print-decls")) printDecls = 1;
        else if (!std::strcmp(a, "--expect-decl")) {
            ExpectDecl ed; char *spec = NEXT();
            char *c1 = std::strchr(spec, ':'); if (!c1) { std::fprintf(stderr, "bad --expect-decl\n"); return 3; }
            char *c2 = std::strchr(c1 + 1, ':'); if (!c2) { std::fprintf(stderr, "bad --expect-decl\n"); return 3; }
            *c1 = '\0'; *c2 = '\0';
            ed.index = static_cast<uint32_t>(std::atoi(spec));
            copy_str(ed.name, sizeof(ed.name), c1 + 1);
            if (std::sscanf(c2 + 1, "%f:%f:%f", &ed.min, &ed.max, &ed.def) != 3 || nExpectDecls >= MAX_EXPECT) {
                std::fprintf(stderr, "bad --expect-decl\n"); return 3;
            }
            expectDecls[nExpectDecls++] = ed;
        }
        else if (!std::strcmp(a, "--expect-value")) {
            ExpectValue ev;
            if (std::sscanf(NEXT(), "%u:%f:%f", &ev.index, &ev.min, &ev.max) != 3 || nExpectValues >= MAX_EXPECT) {
                std::fprintf(stderr, "bad --expect-value\n"); return 3;
            }
            expectValues[nExpectValues++] = ev;
        }
        else if (!std::strcmp(a, "--expect-probe")) {
            ExpectValue ev;
            if (std::sscanf(NEXT(), "%u:%f:%f", &ev.index, &ev.min, &ev.max) != 3 || nExpectProbes >= MAX_EXPECT) {
                std::fprintf(stderr, "bad --expect-probe\n"); return 3;
            }
            expectProbes[nExpectProbes++] = ev;
        }
        else if (!std::strcmp(a, "--runtime")) { runtimePath = NEXT(); runtimeExplicit = 1; }
        else if (!std::strcmp(a, "--library")) { libraryPath = NEXT(); libraryExplicit = 1; if (!std::strcmp(libraryPath, "none")) libraryPath = nullptr; }
        else if (!std::strcmp(a, "--swap-library-at")) {
            char *spec = NEXT(); char *c = std::strchr(spec, ':');
            if (!c || nFwSwaps >= MAX_SWAPS) { std::fprintf(stderr, "bad --swap-library-at\n"); return 3; }
            *c = '\0';
            fwSwaps[nFwSwaps].block = static_cast<uint32_t>(std::atoi(spec));
            fwSwaps[nFwSwaps].source = read_file(c + 1);
            if (!fwSwaps[nFwSwaps].source) { std::fprintf(stderr, "cannot read %s\n", c + 1); return 3; }
            nFwSwaps++;
        }
        else if (!std::strcmp(a, "--wav")) wavPath = NEXT();
        else if (!std::strcmp(a, "--media")) mediaDir = NEXT();
        else if (!std::strcmp(a, "--expect-rms")) {
            char *spec = NEXT(); Expect ex;
            if (std::sscanf(spec, "%u:%lf:%lf", &ex.ch, &ex.min, &ex.max) != 3 || nExpect >= MAX_EXPECT) {
                std::fprintf(stderr, "bad --expect-rms\n"); return 3;
            }
            expects[nExpect++] = ex;
        }
        else if (!std::strcmp(a, "--quiet")) quiet = 1;
        else { usage(); return 3; }
        #undef NEXT
    }

    if (!path) { usage(); return 3; }
    if (inCh > JSE_MAX_CHANNELS) inCh = JSE_MAX_CHANNELS;
    if (outCh > JSE_MAX_CHANNELS) outCh = JSE_MAX_CHANNELS;

    char *source = read_file(path);
    if (!source) { std::fprintf(stderr, "cannot read %s\n", path); return 3; }

    JSEngine *e = JSEngineCreate();
    char *runtime = read_file(runtimePath);
    if (runtime) {
        JSEngineSetRuntimeSource(e, runtime);
        std::free(runtime);
    } else if (runtimeExplicit) {
        std::fprintf(stderr, "cannot read runtime %s\n", runtimePath); return 3;
    } else if (!quiet) {
        std::fprintf(stderr, "note: %s not found; using the built-in minimal runtime\n", runtimePath);
    }
    if (libraryPath) {
        char *lib = read_file(libraryPath);
        if (lib) { JSEngineSetLibrarySource(e, lib, libraryPath); std::free(lib); }
        else if (libraryExplicit) { std::fprintf(stderr, "cannot read library %s\n", libraryPath); return 3; }
        else if (!quiet) std::fprintf(stderr, "note: %s not found; running without a library\n", libraryPath);
    }
    JSEngineSetPendingSource(e, source);
    JSEngineAllocate(e, sr, frames, inCh, outCh);
    if (mediaDir) media_set_files(e, mediaDir);

    double sumsq[JSE_MAX_CHANNELS] = {}; double peak[JSE_MAX_CHANNELS] = {};
    uint32_t failedBlocks = 0; int sawError = 0;
    float *wav = wavPath ? static_cast<float *>(std::calloc(static_cast<size_t>(frames) * blocks * outCh, sizeof(float))) : nullptr;
    char status[JSE_STATUS_CAP], lib[JSE_STATUS_CAP], lastLib[JSE_STATUS_CAP] = "", log[JSE_LOG_CAP]; bool isErr = false;
    JSEParamDecl decls[JSE_MAX_PARAMS]; std::memset(decls, 0, sizeof decls); bool declsSeen = false;

    for (uint32_t b = 0; b < blocks; ++b) {
        uint64_t blockStart = static_cast<uint64_t>(b) * frames;
        for (uint32_t s = 0; s < nResets; ++s) if (resets[s] == b) JSEngineRequestReset(e);
        for (uint32_t s = 0; s < nHostResets; ++s) if (hostResets[s] == b) JSEngineRequestHostReset(e);
        for (uint32_t s = 0; s < nSwaps; ++s) if (swaps[s].block == b) {
            if (swaps[s].isSwitch) { JSEngineRequestReset(e); JSEngineSetPendingSourceResettingParams(e, swaps[s].source); }
            else JSEngineSetPendingSource(e, swaps[s].source);
        }
        for (uint32_t s = 0; s < nFwSwaps; ++s) if (fwSwaps[s].block == b) JSEngineSetLibrarySource(e, fwSwaps[s].source, "library/swapped.js");
        for (uint32_t s = 0; s < nParamSets; ++s) if (paramSets[s].block == b) JSEngineSetParamValue(e, paramSets[s].index, paramSets[s].value);

        for (uint32_t ch = 0; ch < inCh; ++ch) {
            float *in = JSEngineInputChannel(e, ch);
            for (uint32_t i = 0; i < frames; ++i) {
                uint64_t t = blockStart + i; float v = 0;
                if (!std::strcmp(inputKind, "sine")) v = static_cast<float>(inAmp * std::sin(2.0 * M_PI * inFreq * static_cast<double>(t) / sr));
                else if (!std::strcmp(inputKind, "impulse")) v = (t == 0) ? 1.0f : 0.0f;
                else if (!std::strcmp(inputKind, "noise")) v = frand() * static_cast<float>(inAmp);
                in[i] = v;
            }
        }
        for (uint32_t m = 0; m < nInject; ++m) if (inject[m].sample == b) JSEngineQueueMIDI(e, inject[m].bytes, inject[m].len);
        JSEngineClearMIDI(e);
        JSEngineDrainQueuedMIDI(e);
        for (uint32_t m = 0; m < nMidi; ++m) {
            if (midi[m].sample >= blockStart && midi[m].sample < blockStart + frames)
                JSEnginePushMIDI(e, static_cast<uint32_t>(midi[m].sample - blockStart), midi[m].bytes, midi[m].len);
        }

        JSEngineZeroOutputs(e, frames);
        bool ok = JSEngineProcess(e, frames);
        if (!ok) { JSEngineZeroOutputs(e, frames); failedBlocks++; }

        for (uint32_t ch = 0; ch < outCh; ++ch) {
            const float *out = JSEngineOutputChannel(e, ch);
            for (uint32_t i = 0; i < frames; ++i) {
                double v = out[i]; sumsq[ch] += v * v; if (std::fabs(v) > peak[ch]) peak[ch] = std::fabs(v);
                if (wav) wav[(static_cast<size_t>(blockStart) + i) * outCh + ch] = out[i];
            }
        }

        if (JSEngineCopyStatus(e, status, sizeof(status), &isErr, lib, sizeof(lib), log, sizeof(log))) {
            if (status[0] && !quiet) std::fprintf(stderr, "[block %u] %s%s\n", b, isErr ? "ERROR: " : "", status);
            if (isErr) sawError = 1;
            if (std::strcmp(lib, lastLib) != 0) {
                copy_str(lastLib, sizeof(lastLib), lib);
                if (lib[0]) { sawError = 1; if (!quiet) std::fprintf(stderr, "[block %u] LIBRARY ERROR: %s\n", b, lib); }
            }
            if (log[0] && !quiet) std::fprintf(stderr, "%s", log);
        }
        bool vc = false;
        if (JSEngineCopyParamDecls(e, decls, &vc)) declsSeen = true;
        if (mediaDir) media_service(e, mediaDir, quiet);
    }

    if (printDecls) {
        for (uint32_t i = 0; i < JSE_MAX_PARAMS; ++i) {
            if (!decls[i].used) continue;
            std::printf("param %u \"%s\" min=%g max=%g default=%g step=%g curve=%s unit=\"%s\"%s%s value=%g\n",
                        i, decls[i].name, decls[i].min, decls[i].max, decls[i].def, decls[i].step,
                        decls[i].curve ? "log" : "linear", decls[i].unit,
                        decls[i].choices[0] ? " choices=" : "", decls[i].choices[0] ? decls[i].choices : "",
                        JSEngineGetParamValue(e, i));
        }
    }
    int declFailed = 0;
    for (uint32_t x = 0; x < nExpectDecls; ++x) {
        const ExpectDecl *ed = &expectDecls[x];
        const JSEParamDecl *d = ed->index < JSE_MAX_PARAMS ? &decls[ed->index] : nullptr;
        if (!declsSeen || !d || !d->used || std::strcmp(d->name, ed->name) != 0 ||
            std::fabs(d->min - ed->min) > 1e-4f || std::fabs(d->max - ed->max) > 1e-4f || std::fabs(d->def - ed->def) > 1e-4f) {
            std::fprintf(stderr, "EXPECT FAILED: decl %u expected \"%s\" %g..%g default %g, got %s\"%s\" %g..%g default %g\n",
                         ed->index, ed->name, ed->min, ed->max, ed->def,
                         (d && d->used) ? "" : "(unused) ", d ? d->name : "", d ? d->min : 0, d ? d->max : 0, d ? d->def : 0);
            declFailed = 1;
        }
    }
    for (uint32_t x = 0; x < nExpectValues; ++x) {
        float v = JSEngineGetParamValue(e, expectValues[x].index);
        if (v < expectValues[x].min - 1e-5f || v > expectValues[x].max + 1e-5f) {
            std::fprintf(stderr, "EXPECT FAILED: param %u value %g not in [%g, %g]\n", expectValues[x].index, v, expectValues[x].min, expectValues[x].max);
            declFailed = 1;
        }
    }
    if (nExpectProbes) {
        static float probes[JSE_MAX_PROBES];
        JSEngineCopyProbeValues(e, probes);
        for (uint32_t x = 0; x < nExpectProbes; ++x) {
            float v = expectProbes[x].index < JSE_MAX_PROBES ? probes[expectProbes[x].index] : 0;
            if (v < expectProbes[x].min - 1e-5f || v > expectProbes[x].max + 1e-5f) {
                std::fprintf(stderr, "EXPECT FAILED: probe %u value %g not in [%g, %g]\n", expectProbes[x].index, v, expectProbes[x].min, expectProbes[x].max);
                declFailed = 1;
            }
        }
    }

    uint64_t total = static_cast<uint64_t>(frames) * blocks;
    int expectFailed = 0;
    for (uint32_t ch = 0; ch < outCh; ++ch) {
        double rms = std::sqrt(sumsq[ch] / static_cast<double>(total));
        if (!quiet) std::printf("ch%u rms=%.6f peak=%.6f\n", ch, rms, peak[ch]);
        for (uint32_t x = 0; x < nExpect; ++x) {
            if (expects[x].ch == ch && (rms < expects[x].min || rms > expects[x].max)) {
                std::fprintf(stderr, "EXPECT FAILED: ch%u rms %.6f not in [%.6f, %.6f]\n", ch, rms, expects[x].min, expects[x].max);
                expectFailed = 1;
            }
        }
    }
    if (failedBlocks && !quiet) std::fprintf(stderr, "%u of %u blocks produced silence (process() not running)\n", failedBlocks, blocks);
    if (wav && !write_wav(wavPath, wav, frames * blocks, outCh, static_cast<uint32_t>(sr))) std::fprintf(stderr, "could not write %s\n", wavPath);

    std::free(wav); std::free(source);
    for (uint32_t s = 0; s < nSwaps; ++s) std::free(swaps[s].source);
    for (uint32_t s = 0; s < nFwSwaps; ++s) std::free(fwSwaps[s].source);
    JSEngineDestroy(e);

    if (sawError) return 1;
    if (expectFailed || declFailed) return 2;
    return 0;
}
