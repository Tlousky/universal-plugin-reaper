#include "UPPlugin.h"
#include "../ui/UPEditor.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace up {

namespace {

std::filesystem::path currentModulePath() {
#ifdef _WIN32
    HMODULE hm = nullptr;
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                           GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(&currentModulePath), &hm)) {
        wchar_t buf[MAX_PATH * 4];
        DWORD len = GetModuleFileNameW(hm, buf, static_cast<DWORD>(sizeof(buf) / sizeof(buf[0])));
        if (len > 0) return std::filesystem::path(buf, buf + len);
    }
    return {};
#else
    Dl_info info{};
    if (dladdr(reinterpret_cast<const void *>(&currentModulePath), &info) && info.dli_fname) {
        return std::filesystem::u8path(info.dli_fname);
    }
    return {};
#endif
}

int64_t nowMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

// Minimal JSON string extractor for our flat state object
bool extractJsonString(const std::string &json, const std::string &key, std::string &out) {
    std::string needle = "\"" + key + "\"";
    auto pos = json.find(needle);
    if (pos == std::string::npos) return false;
    pos = json.find(':', pos + needle.size());
    if (pos == std::string::npos) return false;
    ++pos;
    while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t' || json[pos] == '\n' || json[pos] == '\r')) ++pos;
    if (pos >= json.size() || json[pos] != '"') return false;
    ++pos;
    std::string res;
    while (pos < json.size()) {
        char c = json[pos++];
        if (c == '"') { out = std::move(res); return true; }
        if (c == '\\' && pos < json.size()) {
            char esc = json[pos++];
            switch (esc) {
                case '"': res.push_back('"'); break;
                case '\\': res.push_back('\\'); break;
                case '/': res.push_back('/'); break;
                case 'b': res.push_back('\b'); break;
                case 'f': res.push_back('\f'); break;
                case 'n': res.push_back('\n'); break;
                case 'r': res.push_back('\r'); break;
                case 't': res.push_back('\t'); break;
                case 'u': {
                    if (pos + 4 <= json.size()) {
                        unsigned int cp = 0;
                        std::sscanf(json.c_str() + pos, "%4x", &cp);
                        pos += 4;
                        if (cp < 0x80) res.push_back(static_cast<char>(cp));
                        else if (cp < 0x800) {
                            res.push_back(static_cast<char>(0xC0 | (cp >> 6)));
                            res.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                        } else {
                            res.push_back(static_cast<char>(0xE0 | (cp >> 12)));
                            res.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                            res.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                        }
                    }
                    break;
                }
                default: res.push_back(esc); break;
            }
        } else {
            res.push_back(c);
        }
    }
    return false;
}

bool extractJsonFloatArray(const std::string &json, const std::string &key, float out[JSE_MAX_PARAMS]) {
    std::string needle = "\"" + key + "\"";
    auto pos = json.find(needle);
    if (pos == std::string::npos) return false;
    pos = json.find('[', pos + needle.size());
    if (pos == std::string::npos) return false;
    auto end = json.find(']', pos);
    if (end == std::string::npos) return false;
    std::string body = json.substr(pos + 1, end - pos - 1);
    const char *p = body.c_str();
    uint32_t idx = 0;
    while (*p && idx < JSE_MAX_PARAMS) {
        while (*p == ' ' || *p == ',' || *p == '\t' || *p == '\n' || *p == '\r') ++p;
        if (!*p) break;
        char *next = nullptr;
        float v = std::strtof(p, &next);
        if (next == p) break;
        out[idx++] = std::isfinite(v) ? v : 0.0f;
        p = next;
    }
    return idx > 0;
}

const char *nativeGuiApi() {
#if defined(_WIN32)
    return CLAP_WINDOW_API_WIN32;
#elif defined(__APPLE__)
    return CLAP_WINDOW_API_COCOA;
#else
    return CLAP_WINDOW_API_X11;
#endif
}

} // namespace

// ── CLAP Plugin Descriptor ────────────────────────────────────────────

static const char *kFeatures[] = {
    CLAP_PLUGIN_FEATURE_INSTRUMENT,
    CLAP_PLUGIN_FEATURE_AUDIO_EFFECT,
    CLAP_PLUGIN_FEATURE_STEREO,
    nullptr
};

static const clap_plugin_descriptor_t kDescriptor = {
    CLAP_VERSION,
    "com.inkandswitch.universal-plugin.reaper",
    "Universal Plug-In",
    "Ink & Switch (REAPER Port)",
    "https://github.com/Tlousky/universal-plugin-reaper",
    "https://github.com/Tlousky/universal-plugin-reaper",
    "https://github.com/Tlousky/universal-plugin-reaper/issues",
    "0.1.0",
    "Live-program audio and MIDI plug-ins in JavaScript inside REAPER",
    kFeatures
};

// ── CLAP Extensions ───────────────────────────────────────────────────

static uint32_t audioPortsCount(const clap_plugin_t *, bool) { return 1; }

static bool audioPortsGet(const clap_plugin_t *, uint32_t index, bool isInput, clap_audio_port_info_t *info) {
    if (index != 0 || !info) return false;
    std::memset(info, 0, sizeof(*info));
    info->id = isInput ? 0 : 1;
    std::snprintf(info->name, sizeof(info->name), "%s", isInput ? "Main Input" : "Main Output");
    info->flags = CLAP_AUDIO_PORT_IS_MAIN;
    info->channel_count = 2;
    info->port_type = CLAP_PORT_STEREO;
    info->in_place_pair = isInput ? 1 : 0;
    return true;
}

static const clap_plugin_audio_ports_t kAudioPortsExt = {
    audioPortsCount,
    audioPortsGet
};

static uint32_t notePortsCount(const clap_plugin_t *, bool) { return 1; }

static bool notePortsGet(const clap_plugin_t *, uint32_t index, bool isInput, clap_note_port_info_t *info) {
    if (index != 0 || !info) return false;
    std::memset(info, 0, sizeof(*info));
    info->id = isInput ? 0 : 1;
    info->supported_dialects = CLAP_NOTE_DIALECT_MIDI | CLAP_NOTE_DIALECT_CLAP;
    info->preferred_dialect = CLAP_NOTE_DIALECT_MIDI;
    std::snprintf(info->name, sizeof(info->name), "%s", isInput ? "MIDI Input" : "MIDI Output");
    return true;
}

static const clap_plugin_note_ports_t kNotePortsExt = {
    notePortsCount,
    notePortsGet
};

static uint32_t paramsCount(const clap_plugin_t *) { return JSE_MAX_PARAMS; }

static bool paramsGetInfo(const clap_plugin_t *p, uint32_t index, clap_param_info_t *info) {
    if (index >= JSE_MAX_PARAMS || !info) return false;
    auto *self = static_cast<UPPlugin *>(p->plugin_data);
    JSEParamDecl decls[JSE_MAX_PARAMS];
    self->copyParamDecls(decls);
    const JSEParamDecl &d = decls[index];

    std::memset(info, 0, sizeof(*info));
    info->id = index;
    info->flags = CLAP_PARAM_IS_AUTOMATABLE;
    std::snprintf(info->name, sizeof(info->name), "%s",
                  (d.used && d.name[0]) ? d.name : ("Knob " + std::to_string(index + 1)).c_str());
    info->module[0] = '\0';
    info->min_value = 0.0;
    info->max_value = 1.0;
    info->default_value = d.used ? JSEParamToPosition(&d, d.def) : 0.0;
    return true;
}

static bool paramsGetValue(const clap_plugin_t *p, clap_id paramId, double *outValue) {
    if (paramId >= JSE_MAX_PARAMS || !outValue) return false;
    auto *self = static_cast<UPPlugin *>(p->plugin_data);
    JSEParamDecl decls[JSE_MAX_PARAMS];
    self->copyParamDecls(decls);
    float scaled = JSEngineGetParamValue(self->engine(), paramId);
    *outValue = JSEParamToPosition(&decls[paramId], scaled);
    return true;
}

static bool paramsValueToText(const clap_plugin_t *p, clap_id paramId, double value, char *outBuf, uint32_t cap) {
    if (paramId >= JSE_MAX_PARAMS || !outBuf || cap == 0) return false;
    auto *self = static_cast<UPPlugin *>(p->plugin_data);
    JSEParamDecl decls[JSE_MAX_PARAMS];
    self->copyParamDecls(decls);
    const JSEParamDecl &d = decls[paramId];
    float scaled = JSEParamFromPosition(&d, static_cast<float>(value));

    if (d.used && d.choices[0]) {
        int idx = static_cast<int>(std::lround(scaled - d.min));
        int cur = 0;
        const char *s = d.choices;
        while (*s) {
            const char *sep = std::strchr(s, '\x1f');
            size_t len = sep ? static_cast<size_t>(sep - s) : std::strlen(s);
            if (cur == idx) {
                std::snprintf(outBuf, cap, "%.*s", static_cast<int>(len), s);
                return true;
            }
            if (!sep) break;
            s = sep + 1;
            ++cur;
        }
    }
    if (d.used && d.unit[0]) {
        std::snprintf(outBuf, cap, "%.3g %s", scaled, d.unit);
    } else {
        std::snprintf(outBuf, cap, "%.3g", scaled);
    }
    return true;
}

static bool paramsTextToValue(const clap_plugin_t *p, clap_id paramId, const char *text, double *outValue) {
    if (paramId >= JSE_MAX_PARAMS || !text || !outValue) return false;
    auto *self = static_cast<UPPlugin *>(p->plugin_data);
    JSEParamDecl decls[JSE_MAX_PARAMS];
    self->copyParamDecls(decls);
    char *end = nullptr;
    float v = std::strtof(text, &end);
    if (end == text) return false;
    *outValue = JSEParamToPosition(&decls[paramId], v);
    return true;
}

static void paramsFlush(const clap_plugin_t *p, const clap_input_events_t *in, const clap_output_events_t *out) {
    static_cast<UPPlugin *>(p->plugin_data)->flushParams(in, out);
}

static const clap_plugin_params_t kParamsExt = {
    paramsCount,
    paramsGetInfo,
    paramsGetValue,
    paramsValueToText,
    paramsTextToValue,
    paramsFlush
};

static bool stateSave(const clap_plugin_t *p, const clap_ostream_t *stream) {
    return static_cast<const UPPlugin *>(p->plugin_data)->saveState(stream);
}

static bool stateLoad(const clap_plugin_t *p, const clap_istream_t *stream) {
    return static_cast<UPPlugin *>(p->plugin_data)->loadState(stream);
}

static const clap_plugin_state_t kStateExt = {
    stateSave,
    stateLoad
};

static void timerOnTimer(const clap_plugin_t *p, clap_id) {
    static_cast<UPPlugin *>(p->plugin_data)->pollMainThread();
}

static const clap_plugin_timer_support_t kTimerExt = {
    timerOnTimer
};

static bool guiIsApiSupported(const clap_plugin_t *, const char *api, bool isFloating) {
    return !isFloating && api && std::strcmp(api, nativeGuiApi()) == 0;
}

static bool guiGetPreferredApi(const clap_plugin_t *, const char **api, bool *isFloating) {
    if (api) *api = nativeGuiApi();
    if (isFloating) *isFloating = false;
    return true;
}

static bool guiCreateCb(const clap_plugin_t *p, const char *api, bool isFloating) {
    return static_cast<UPPlugin *>(p->plugin_data)->guiCreate(api, isFloating);
}

static void guiDestroyCb(const clap_plugin_t *p) {
    static_cast<UPPlugin *>(p->plugin_data)->guiDestroy();
}

static bool guiSetScaleCb(const clap_plugin_t *, double) { return true; }

static bool guiGetSizeCb(const clap_plugin_t *p, uint32_t *w, uint32_t *h) {
    return static_cast<const UPPlugin *>(p->plugin_data)->guiGetSize(w, h);
}

static bool guiCanResizeCb(const clap_plugin_t *) { return true; }

static bool guiGetResizeHintsCb(const clap_plugin_t *, clap_gui_resize_hints_t *hints) {
    if (!hints) return false;
    hints->can_resize_horizontally = true;
    hints->can_resize_vertically = true;
    hints->preserve_aspect_ratio = false;
    hints->aspect_ratio_width = 0;
    hints->aspect_ratio_height = 0;
    return true;
}

static bool guiAdjustSizeCb(const clap_plugin_t *, uint32_t *w, uint32_t *h) {
    if (w) *w = std::max<uint32_t>(480, std::min<uint32_t>(4000, *w));
    if (h) *h = std::max<uint32_t>(320, std::min<uint32_t>(3000, *h));
    return true;
}

static bool guiSetSizeCb(const clap_plugin_t *p, uint32_t w, uint32_t h) {
    return static_cast<UPPlugin *>(p->plugin_data)->guiSetSize(w, h);
}

static bool guiSetParentCb(const clap_plugin_t *p, const clap_window_t *win) {
    return static_cast<UPPlugin *>(p->plugin_data)->guiSetParent(win);
}

static bool guiSetTransientCb(const clap_plugin_t *, const clap_window_t *) { return false; }
static void guiSuggestTitleCb(const clap_plugin_t *, const char *) {}

static bool guiShowCb(const clap_plugin_t *p) {
    return static_cast<UPPlugin *>(p->plugin_data)->guiShow();
}

static bool guiHideCb(const clap_plugin_t *p) {
    return static_cast<UPPlugin *>(p->plugin_data)->guiHide();
}

static const clap_plugin_gui_t kGuiExt = {
    guiIsApiSupported,
    guiGetPreferredApi,
    guiCreateCb,
    guiDestroyCb,
    guiSetScaleCb,
    guiGetSizeCb,
    guiCanResizeCb,
    guiGetResizeHintsCb,
    guiAdjustSizeCb,
    guiSetSizeCb,
    guiSetParentCb,
    guiSetTransientCb,
    guiSuggestTitleCb,
    guiShowCb,
    guiHideCb
};

// ── UPPlugin Implementation ───────────────────────────────────────────

UPPlugin::UPPlugin(const clap_host_t *host, std::unique_ptr<UPStore> store)
    : host_(host), store_(std::move(store)), engine_(JSEngineCreate()) {
    plugin_.desc = &kDescriptor;
    plugin_.plugin_data = this;
    plugin_.init = [](const clap_plugin_t *p) { return static_cast<UPPlugin *>(p->plugin_data)->init(); };
    plugin_.destroy = [](const clap_plugin_t *p) { delete static_cast<UPPlugin *>(p->plugin_data); };
    plugin_.activate = [](const clap_plugin_t *p, double sr, uint32_t minF, uint32_t maxF) {
        return static_cast<UPPlugin *>(p->plugin_data)->activate(sr, minF, maxF);
    };
    plugin_.deactivate = [](const clap_plugin_t *p) { static_cast<UPPlugin *>(p->plugin_data)->deactivate(); };
    plugin_.start_processing = [](const clap_plugin_t *p) { return static_cast<UPPlugin *>(p->plugin_data)->startProcessing(); };
    plugin_.stop_processing = [](const clap_plugin_t *p) { static_cast<UPPlugin *>(p->plugin_data)->stopProcessing(); };
    plugin_.reset = [](const clap_plugin_t *p) { static_cast<UPPlugin *>(p->plugin_data)->reset(); };
    plugin_.process = [](const clap_plugin_t *p, const clap_process_t *proc) {
        return static_cast<UPPlugin *>(p->plugin_data)->process(proc);
    };
    plugin_.get_extension = [](const clap_plugin_t *, const char *id) -> const void * {
        if (std::strcmp(id, CLAP_EXT_AUDIO_PORTS) == 0) return &kAudioPortsExt;
        if (std::strcmp(id, CLAP_EXT_NOTE_PORTS) == 0) return &kNotePortsExt;
        if (std::strcmp(id, CLAP_EXT_PARAMS) == 0) return &kParamsExt;
        if (std::strcmp(id, CLAP_EXT_STATE) == 0) return &kStateExt;
        if (std::strcmp(id, CLAP_EXT_GUI) == 0) return &kGuiExt;
        if (std::strcmp(id, CLAP_EXT_TIMER_SUPPORT) == 0) return &kTimerExt;
        return nullptr;
    };
    plugin_.on_main_thread = [](const clap_plugin_t *p) {
        static_cast<UPPlugin *>(p->plugin_data)->pollMainThread();
    };
}

UPPlugin::~UPPlugin() {
    if (hostTimer_ && timerId_ != CLAP_INVALID_ID) {
        hostTimer_->unregister_timer(host_, timerId_);
        timerId_ = CLAP_INVALID_ID;
    }
    guiDestroy();
    JSEngineDestroy(engine_);
    engine_ = nullptr;
}

bool UPPlugin::init() {
    if (host_ && host_->get_extension) {
        hostParams_ = static_cast<const clap_host_params_t *>(host_->get_extension(host_, CLAP_EXT_PARAMS));
        hostTimer_ = static_cast<const clap_host_timer_support_t *>(host_->get_extension(host_, CLAP_EXT_TIMER_SUPPORT));
    }

    std::string rt = store_->loadRuntimeSource();
    if (!rt.empty()) JSEngineSetRuntimeSource(engine_, rt.c_str());

    libraryCode_ = store_->loadDefaultLibrarySource();
    if (!libraryCode_.empty()) {
        JSEngineSetLibrarySource(engine_, libraryCode_.c_str(), libraryName_.c_str());
    }

    sourceCode_ = store_->loadDefaultPatchSource();
    JSEngineSetPendingSource(engine_, sourceCode_.c_str());
    JSEngineSetMediaFiles(engine_, store_->mediaFilesJSON().c_str());

    if (hostTimer_) {
        hostTimer_->register_timer(host_, 33, &timerId_);
    }
    return true;
}

bool UPPlugin::activate(double sampleRate, uint32_t, uint32_t maxFrames) {
    sampleRate_ = sampleRate > 0 ? sampleRate : 48000.0;
    maxFrames_ = maxFrames > 0 ? maxFrames : 512;
    JSEngineAllocate(engine_, sampleRate_, maxFrames_, inChannels_, outChannels_);
    return true;
}

void UPPlugin::deactivate() {
    JSEngineDeallocate(engine_);
}

bool UPPlugin::startProcessing() { return true; }
void UPPlugin::stopProcessing() {}

void UPPlugin::reset() {
    JSEngineRequestHostReset(engine_);
}

void UPPlugin::handleIncomingEvents(const clap_input_events_t *in) {
    if (!in || !in->size || !in->get) return;
    uint32_t count = in->size(in);
    for (uint32_t i = 0; i < count; ++i) {
        const clap_event_header_t *hdr = in->get(in, i);
        if (!hdr || hdr->space_id != CLAP_CORE_EVENT_SPACE_ID) continue;

        if (hdr->type == CLAP_EVENT_MIDI) {
            auto *ev = reinterpret_cast<const clap_event_midi_t *>(hdr);
            JSEnginePushMIDI(engine_, hdr->time, ev->data, 3);
        } else if (hdr->type == CLAP_EVENT_NOTE_ON) {
            auto *ev = reinterpret_cast<const clap_event_note_t *>(hdr);
            uint8_t ch = static_cast<uint8_t>(ev->channel >= 0 ? (ev->channel & 0x0F) : 0);
            uint8_t vel = static_cast<uint8_t>(std::max(1, std::min(127, static_cast<int>(std::lround(ev->velocity * 127.0)))));
            uint8_t msg[3] = { static_cast<uint8_t>(0x90 | ch), static_cast<uint8_t>(ev->key & 0x7F), vel };
            JSEnginePushMIDI(engine_, hdr->time, msg, 3);
        } else if (hdr->type == CLAP_EVENT_NOTE_OFF) {
            auto *ev = reinterpret_cast<const clap_event_note_t *>(hdr);
            uint8_t ch = static_cast<uint8_t>(ev->channel >= 0 ? (ev->channel & 0x0F) : 0);
            uint8_t vel = static_cast<uint8_t>(std::max(0, std::min(127, static_cast<int>(std::lround(ev->velocity * 127.0)))));
            uint8_t msg[3] = { static_cast<uint8_t>(0x80 | ch), static_cast<uint8_t>(ev->key & 0x7F), vel };
            JSEnginePushMIDI(engine_, hdr->time, msg, 3);
        } else if (hdr->type == CLAP_EVENT_PARAM_VALUE) {
            auto *ev = reinterpret_cast<const clap_event_param_value_t *>(hdr);
            if (ev->param_id < JSE_MAX_PARAMS) {
                JSEParamDecl d;
                {
                    std::lock_guard<std::mutex> lock(stateLock_);
                    d = paramDecls_[ev->param_id];
                }
                float scaled = JSEParamFromPosition(&d, static_cast<float>(ev->value));
                JSEngineSetParamValue(engine_, ev->param_id, scaled);
            }
        }
    }
}

void UPPlugin::emitPendingUiParamEvents(const clap_output_events_t *out) {
    if (!out || !out->try_push) return;
    std::vector<ParamUiChange> pending;
    {
        std::lock_guard<std::mutex> lock(uiParamMutex_);
        if (uiParamQueue_.empty()) return;
        pending.swap(uiParamQueue_);
    }
    JSEParamDecl decls[JSE_MAX_PARAMS];
    copyParamDecls(decls);

    for (const auto &c : pending) {
        if (c.index >= JSE_MAX_PARAMS) continue;
        auto pushGesture = [&](uint16_t type) {
            clap_event_param_gesture_t gev{};
            gev.header.size = sizeof(gev);
            gev.header.time = 0;
            gev.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
            gev.header.type = type;
            gev.param_id = c.index;
            out->try_push(out, &gev.header);
        };
        if (c.gesture == 1 || c.gesture == 0) pushGesture(CLAP_EVENT_PARAM_GESTURE_BEGIN);
        clap_event_param_value_t pev{};
        pev.header.size = sizeof(pev);
        pev.header.time = 0;
        pev.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
        pev.header.type = CLAP_EVENT_PARAM_VALUE;
        pev.param_id = c.index;
        pev.note_id = -1;
        pev.port_index = -1;
        pev.channel = -1;
        pev.key = -1;
        pev.value = JSEParamToPosition(&decls[c.index], c.value);
        out->try_push(out, &pev.header);
        if (c.gesture == 2 || c.gesture == 0) pushGesture(CLAP_EVENT_PARAM_GESTURE_END);
    }
}

clap_process_status UPPlugin::process(const clap_process_t *proc) {
    lastRenderMs_.store(nowMs(), std::memory_order_relaxed);
    const uint32_t frames = std::min(proc->frames_count, maxFrames_);
    if (frames == 0) return CLAP_PROCESS_CONTINUE;

    JSEngineClearMIDI(engine_);
    JSEngineDrainQueuedMIDI(engine_);
    handleIncomingEvents(proc->in_events);
    emitPendingUiParamEvents(proc->out_events);

    // Copy host audio inputs into engine buffers
    JSEngineZeroInputs(engine_, frames);
    if (proc->audio_inputs_count > 0 && proc->audio_inputs && proc->audio_inputs[0].data32) {
        uint32_t chCount = std::min(proc->audio_inputs[0].channel_count, inChannels_);
        for (uint32_t ch = 0; ch < chCount; ++ch) {
            float *dst = JSEngineInputChannel(engine_, ch);
            const float *src = proc->audio_inputs[0].data32[ch];
            if (dst && src) std::memcpy(dst, src, frames * sizeof(float));
        }
    }

    JSEngineZeroOutputs(engine_, frames);
    bool ok = JSEngineProcess(engine_, frames);

    if (proc->audio_outputs_count > 0 && proc->audio_outputs && proc->audio_outputs[0].data32) {
        uint32_t chCount = std::min(proc->audio_outputs[0].channel_count, outChannels_);
        for (uint32_t ch = 0; ch < chCount; ++ch) {
            float *dst = proc->audio_outputs[0].data32[ch];
            const float *src = ok ? JSEngineOutputChannel(engine_, ch) : nullptr;
            if (!dst) continue;
            if (src) {
                // Sanitize NaN/Inf and apply transparent soft ceiling so a patch can
                // never clip past 0 dBFS or trigger REAPER's auto-mute.
                for (uint32_t i = 0; i < frames; ++i) {
                    float s = src[i];
                    if (!std::isfinite(s)) {
                        s = 0.0f;
                    } else if (s > 0.95f || s < -0.95f) {
                        s = std::tanh(s);
                    }
                    dst[i] = s;
                }
            } else {
                std::memset(dst, 0, frames * sizeof(float));
            }
        }
    }

    return CLAP_PROCESS_CONTINUE;
}

void UPPlugin::flushParams(const clap_input_events_t *in, const clap_output_events_t *out) {
    handleIncomingEvents(in);
    emitPendingUiParamEvents(out);
}

// ── State Persistence ─────────────────────────────────────────────────

bool UPPlugin::saveState(const clap_ostream_t *stream) const {
    if (!stream || !stream->write) return false;
    std::string src, lib, linked;
    JSEParamDecl decls[JSE_MAX_PARAMS];
    {
        std::lock_guard<std::mutex> lock(stateLock_);
        src = sourceCode_;
        lib = libraryCode_;
        linked = linkedPatch_;
        std::memcpy(decls, paramDecls_, sizeof(decls));
    }
    float vals[JSE_MAX_PARAMS];
    JSEngineCopyParamValues(engine_, vals);

    std::ostringstream ss;
    ss.imbue(std::locale::classic());
    ss << "{\"version\":1,\"source\":" << UPStore::jsonEscape(src)
       << ",\"library\":" << UPStore::jsonEscape(lib)
       << ",\"linkedPatch\":" << UPStore::jsonEscape(linked)
       << ",\"paramNames\":[";
    for (uint32_t i = 0; i < JSE_MAX_PARAMS; ++i) {
        if (i > 0) ss << ',';
        ss << UPStore::jsonEscape(decls[i].used ? decls[i].name : "");
    }
    ss << "],\"params\":[";
    for (uint32_t i = 0; i < JSE_MAX_PARAMS; ++i) {
        if (i > 0) ss << ',';
        ss << (std::isfinite(vals[i]) ? vals[i] : 0.0f);
    }
    ss << "]}";

    std::string data = ss.str();
    size_t written = 0;
    while (written < data.size()) {
        int64_t n = stream->write(stream, data.data() + written, data.size() - written);
        if (n <= 0) return false;
        written += static_cast<size_t>(n);
    }
    return true;
}

bool UPPlugin::loadState(const clap_istream_t *stream) {
    if (!stream || !stream->read) return false;
    std::string data;
    char buf[4096];
    for (;;) {
        int64_t n = stream->read(stream, buf, sizeof(buf));
        if (n < 0) return false;
        if (n == 0) break;
        data.append(buf, static_cast<size_t>(n));
        if (data.size() > 8u * 1024u * 1024u) return false;
    }
    if (data.empty()) return false;

    std::string src, lib, linked;
    bool hasSrc = extractJsonString(data, "source", src);
    bool hasLib = extractJsonString(data, "library", lib);
    extractJsonString(data, "linkedPatch", linked);

    float vals[JSE_MAX_PARAMS]{};
    bool hasParams = extractJsonFloatArray(data, "params", vals);

    // Seed previous param names so restored values are preserved on first compile
    JSEParamDecl restoredDecls[JSE_MAX_PARAMS]{};
    bool hasNames = false;
    auto np = data.find("\"paramNames\"");
    if (np != std::string::npos) {
        auto lb = data.find('[', np);
        auto rb = data.find(']', lb);
        if (lb != std::string::npos && rb != std::string::npos) {
            size_t p = lb + 1;
            uint32_t idx = 0;
            while (p < rb && idx < JSE_MAX_PARAMS) {
                auto q1 = data.find('"', p);
                if (q1 == std::string::npos || q1 >= rb) break;
                size_t q2 = q1 + 1;
                std::string nm;
                while (q2 < rb && data[q2] != '"') {
                    if (data[q2] == '\\' && q2 + 1 < rb) ++q2;
                    nm.push_back(data[q2++]);
                }
                if (!nm.empty()) {
                    restoredDecls[idx].used = true;
                    std::snprintf(restoredDecls[idx].name, sizeof(restoredDecls[idx].name), "%s", nm.c_str());
                    hasNames = true;
                }
                ++idx;
                p = q2 + 1;
            }
        }
    }

    {
        std::lock_guard<std::mutex> lock(stateLock_);
        if (hasSrc) sourceCode_ = src;
        if (hasLib) libraryCode_ = lib;
        linkedPatch_ = linked;
    }

    if (hasParams) {
        for (uint32_t i = 0; i < JSE_MAX_PARAMS; ++i) {
            JSEngineSetParamValue(engine_, i, vals[i]);
        }
    }
    if (hasLib) {
        JSEngineSetLibrarySource(engine_, lib.c_str(), libraryName_.c_str());
    }
    if (hasSrc) {
        if (hasNames) JSEngineSetPendingSourceWithDecls(engine_, src.c_str(), restoredDecls);
        else JSEngineSetPendingSource(engine_, src.c_str());
    }
    if (editor_) {
        if (hasSrc) editor_->pushCode(src, false);
        if (hasLib) editor_->pushLibraryCode(lib, false);
        editor_->pushPatchFiles();
    }
    return true;
}

// ── Main-Thread Polling & Actions ─────────────────────────────────────

void UPPlugin::pollMainThread() {
    JSEParamDecl newDecls[JSE_MAX_PARAMS];
    bool valuesChanged = false;
    if (JSEngineCopyParamDecls(engine_, newDecls, &valuesChanged)) {
        {
            std::lock_guard<std::mutex> lock(stateLock_);
            std::memcpy(paramDecls_, newDecls, sizeof(paramDecls_));
            ++paramDeclsGen_;
        }
        if (hostParams_ && hostParams_->rescan) {
            uint32_t flags = CLAP_PARAM_RESCAN_INFO | CLAP_PARAM_RESCAN_TEXT;
            if (valuesChanged) flags |= CLAP_PARAM_RESCAN_VALUES;
            hostParams_->rescan(host_, flags);
        }
        if (editor_) editor_->pushParamDecls(paramDeclsJSON());
    }

    char status[JSE_STATUS_CAP]{}, libErr[JSE_STATUS_CAP]{}, logBuf[JSE_LOG_CAP]{};
    bool isError = false;
    if (JSEngineCopyStatus(engine_, status, sizeof(status), &isError,
                           libErr, sizeof(libErr), logBuf, sizeof(logBuf))) {
        std::ofstream lf(store_->userRoot() / "plugin.log", std::ios::app);
        if (lf) {
            if (status[0]) lf << (isError ? "[ERROR] " : "[STATUS] ") << status << '\n';
            if (libErr[0]) lf << "[LIB_ERROR] " << libErr << '\n';
            if (logBuf[0]) lf << logBuf;
        }
        if (editor_) {
            if (status[0] || libErr[0]) editor_->pushStatus(status, isError, libErr);
            if (logBuf[0]) editor_->appendLog(logBuf);
        }
    }

    serviceMedia();
    if (editor_) editor_->poll();
}

void UPPlugin::serviceMedia() {
    char reqs[JSE_MEDIA_MAX_REQUESTS][JSE_MEDIA_NAME_MAX];
    uint32_t n = JSEngineCopyMediaRequests(engine_, reqs, JSE_MEDIA_MAX_REQUESTS);
    for (uint32_t i = 0; i < n; ++i) {
        WavBuffer wav;
        if (store_->readMediaWav(reqs[i], wav)) {
            std::vector<const float *> ptrs(wav.channels);
            for (uint32_t c = 0; c < wav.channels; ++c) ptrs[c] = wav.data[c].data();
            JSEngineDeliverMedia(engine_, reqs[i], wav.channels, wav.frames, wav.sampleRate, ptrs.data(), nullptr);
        } else {
            JSEngineDeliverMedia(engine_, reqs[i], 0, 0, 0, nullptr, "file not found or unreadable WAV");
        }
    }

    JSEMediaWrite *w = JSEngineTakeMediaWrites(engine_);
    bool wroteAny = false;
    while (w) {
        JSEMediaWrite *next = w->next;
        store_->writeMediaWav(w->name, w->channels, w->frames, w->sampleRate,
                              const_cast<const float *const *>(w->data));
        JSEngineFreeMediaWrite(w);
        wroteAny = true;
        w = next;
    }
    if (wroteAny) {
        JSEngineSetMediaFiles(engine_, store_->mediaFilesJSON().c_str());
        if (editor_) editor_->pushMediaFiles();
    }
}

void UPPlugin::setSourceCode(const std::string &code, bool resetState, bool resetParams) {
    std::string linked;
    {
        std::lock_guard<std::mutex> lock(stateLock_);
        sourceCode_ = code;
        linked = linkedPatch_;
    }
    if (!linked.empty()) store_->writePatch(linked, code);

    char err[JSE_STATUS_CAP] = {};
    if (!JSEngineCheckSyntax(code.c_str(), true, "dsp.js", err, sizeof(err))) {
        if (editor_) editor_->pushStatus(err, true, "");
    }
    if (resetState) JSEngineRequestReset(engine_);
    if (resetParams) JSEngineSetPendingSourceResettingParams(engine_, code.c_str());
    else JSEngineSetPendingSource(engine_, code.c_str());
}

void UPPlugin::setLibraryCode(const std::string &code, const std::string &name) {
    {
        std::lock_guard<std::mutex> lock(stateLock_);
        libraryCode_ = code;
        if (!name.empty()) libraryName_ = name;
    }
    char err[JSE_STATUS_CAP] = {};
    if (!JSEngineCheckSyntax(code.c_str(), false, libraryName_.c_str(), err, sizeof(err))) {
        if (editor_) editor_->pushStatus("", false, err);
    }
    JSEngineSetLibrarySource(engine_, code.c_str(), libraryName_.c_str());
}

void UPPlugin::linkPatch(const std::string &name) {
    std::string code;
    if (!store_->readPatch(name, code)) return;
    {
        std::lock_guard<std::mutex> lock(stateLock_);
        linkedPatch_ = name;
        sourceCode_ = code;
    }
    JSEngineRequestReset(engine_);
    JSEngineSetPendingSourceResettingParams(engine_, code.c_str());
    if (editor_) {
        editor_->pushCode(code, true);
        editor_->pushPatchFiles();
    }
}

void UPPlugin::unlinkPatch() {
    {
        std::lock_guard<std::mutex> lock(stateLock_);
        linkedPatch_.clear();
    }
    if (editor_) editor_->pushPatchFiles();
}

bool UPPlugin::loadExample(const std::string &name) {
    std::string code;
    if (!store_->readExample(name, code)) return false;
    {
        std::lock_guard<std::mutex> lock(stateLock_);
        linkedPatch_.clear();
        sourceCode_ = code;
    }
    JSEngineRequestReset(engine_);
    JSEngineSetPendingSourceResettingParams(engine_, code.c_str());
    if (editor_) {
        editor_->pushCode(code, false);
        editor_->pushPatchFiles();
    }
    return true;
}

bool UPPlugin::loadPreset(const std::string &file) {
    std::string code;
    if (!store_->readPreset(file, code)) return false;
    {
        std::lock_guard<std::mutex> lock(stateLock_);
        linkedPatch_.clear();
        sourceCode_ = code;
    }
    JSEngineRequestReset(engine_);
    JSEngineSetPendingSourceResettingParams(engine_, code.c_str());
    if (editor_) {
        editor_->pushCode(code, false);
        editor_->pushPatchFiles();
    }
    return true;
}

bool UPPlugin::createPatch(const std::string &name, const std::string &code) {
    if (!store_->writePatch(name, code)) return false;
    {
        std::lock_guard<std::mutex> lock(stateLock_);
        linkedPatch_ = name;
        sourceCode_ = code;
    }
    JSEngineRequestReset(engine_);
    JSEngineSetPendingSourceResettingParams(engine_, code.c_str());
    if (editor_) {
        editor_->pushCode(code, true);
        editor_->pushPatchFiles();
    }
    return true;
}

bool UPPlugin::deletePatch(const std::string &name) {
    bool ok = store_->deletePatch(name);
    {
        std::lock_guard<std::mutex> lock(stateLock_);
        if (linkedPatch_ == name) linkedPatch_.clear();
    }
    if (editor_) editor_->pushPatchFiles();
    return ok;
}

void UPPlugin::queueMidiFromUI(uint8_t status, uint8_t d1, uint8_t d2) {
    uint8_t msg[3] = { status, d1, d2 };
    JSEngineQueueMIDI(engine_, msg, 3);
}

void UPPlugin::setParamFromUI(uint32_t index, float scaledValue, const std::string &gesture) {
    if (index >= JSE_MAX_PARAMS) return;
    JSEngineSetParamValue(engine_, index, scaledValue);
    int g = 0;
    if (gesture == "begin") g = 1;
    else if (gesture == "end") g = 2;
    {
        std::lock_guard<std::mutex> lock(uiParamMutex_);
        uiParamQueue_.push_back({ index, scaledValue, g });
    }
    if (hostParams_ && hostParams_->request_flush) {
        hostParams_->request_flush(host_);
    }
}

std::string UPPlugin::sourceCode() const {
    std::lock_guard<std::mutex> lock(stateLock_);
    return sourceCode_;
}

std::string UPPlugin::libraryCode() const {
    std::lock_guard<std::mutex> lock(stateLock_);
    return libraryCode_;
}

std::string UPPlugin::linkedPatch() const {
    std::lock_guard<std::mutex> lock(stateLock_);
    return linkedPatch_;
}

bool UPPlugin::isEngineAlive() const {
    int64_t last = lastRenderMs_.load(std::memory_order_relaxed);
    return last > 0 && (nowMs() - last) < 500;
}

void UPPlugin::copyParamDecls(JSEParamDecl out[JSE_MAX_PARAMS]) const {
    std::lock_guard<std::mutex> lock(stateLock_);
    std::memcpy(out, paramDecls_, sizeof(paramDecls_));
}

std::string UPPlugin::paramDeclsJSON() const {
    JSEParamDecl decls[JSE_MAX_PARAMS];
    copyParamDecls(decls);
    auto safeNum = [](float v) { return std::isfinite(v) ? v : 0.0f; };
    std::ostringstream ss;
    ss.imbue(std::locale::classic());
    ss << '[';
    bool first = true;
    for (uint32_t i = 0; i < JSE_MAX_PARAMS; ++i) {
        const auto &d = decls[i];
        if (!d.used) continue;
        if (!first) ss << ',';
        first = false;
        ss << "{\"i\":" << i
           << ",\"name\":" << UPStore::jsonEscape(d.name)
           << ",\"min\":" << safeNum(d.min)
           << ",\"max\":" << safeNum(d.max)
           << ",\"def\":" << safeNum(d.def)
           << ",\"step\":" << safeNum(d.step)
           << ",\"curve\":" << (d.curve == 1 ? "\"log\"" : "\"linear\"")
           << ",\"unit\":" << UPStore::jsonEscape(d.unit);
        if (d.choices[0]) {
            ss << ",\"choices\":[";
            const char *s = d.choices;
            bool firstChoice = true;
            while (*s) {
                const char *sep = std::strchr(s, '\x1f');
                size_t len = sep ? static_cast<size_t>(sep - s) : std::strlen(s);
                if (!firstChoice) ss << ',';
                firstChoice = false;
                ss << UPStore::jsonEscape(std::string(s, len));
                if (!sep) break;
                s = sep + 1;
            }
            ss << ']';
        }
        ss << '}';
    }
    ss << ']';
    return ss.str();
}

// ── GUI Forwarding ────────────────────────────────────────────────────

bool UPPlugin::guiCreate(const char *api, bool isFloating) {
    if (!guiIsApiSupported(&plugin_, api, isFloating)) return false;
    editor_ = std::make_unique<UPEditor>(*this);
    return editor_->create(api, isFloating);
}

void UPPlugin::guiDestroy() {
    if (editor_) {
        editor_->destroy();
        editor_.reset();
    }
}

bool UPPlugin::guiGetSize(uint32_t *w, uint32_t *h) const {
    if (w) *w = guiWidth_;
    if (h) *h = guiHeight_;
    return true;
}

bool UPPlugin::guiSetSize(uint32_t w, uint32_t h) {
    guiWidth_ = w;
    guiHeight_ = h;
    return editor_ ? editor_->setSize(w, h) : true;
}

bool UPPlugin::guiSetParent(const clap_window_t *win) {
    return editor_ ? editor_->setParent(win) : false;
}

bool UPPlugin::guiShow() { return editor_ ? editor_->show() : false; }
bool UPPlugin::guiHide() { return editor_ ? editor_->hide() : false; }

// ── CLAP Entry Point & Factory ────────────────────────────────────────

static uint32_t factoryGetPluginCount(const clap_plugin_factory_t *) { return 1; }

static const clap_plugin_descriptor_t *factoryGetDescriptor(const clap_plugin_factory_t *, uint32_t index) {
    return index == 0 ? &kDescriptor : nullptr;
}

static const clap_plugin_t *factoryCreatePlugin(const clap_plugin_factory_t *,
                                                const clap_host_t *host,
                                                const char *pluginId) {
    if (!host || !pluginId || std::strcmp(pluginId, kDescriptor.id) != 0) return nullptr;
    auto resDir = UPStore::locateResourcesDir(currentModulePath());
    auto store = std::make_unique<UPStore>(resDir);
    auto *plugin = new UPPlugin(host, std::move(store));
    return plugin->clapPlugin();
}

static const clap_plugin_factory_t kFactory = {
    factoryGetPluginCount,
    factoryGetDescriptor,
    factoryCreatePlugin
};

} // namespace up

extern "C" CLAP_EXPORT const clap_plugin_entry_t clap_entry = {
    CLAP_VERSION,
    [](const char *) { return true; },
    []() {},
    [](const char *factoryId) -> const void * {
        if (std::strcmp(factoryId, CLAP_PLUGIN_FACTORY_ID) == 0) return &up::kFactory;
        return nullptr;
    }
};
