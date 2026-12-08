#pragma once

#include "JSEngine.h"
#include "../files/UPStore.h"

#include <clap/clap.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace up {

class UPEditor;

struct ParamUiChange {
    uint32_t index = 0;
    float value = 0.0f;
    int gesture = 0; // 0 = value only, 1 = begin, 2 = end
};

class UPPlugin {
public:
    UPPlugin(const clap_host_t *host, std::unique_ptr<UPStore> store);
    ~UPPlugin();

    clap_plugin_t *clapPlugin() { return &plugin_; }

    // Main-thread API used by UPEditor and CLAP callbacks
    void setSourceCode(const std::string &code, bool resetState, bool resetParams);
    void setLibraryCode(const std::string &code, const std::string &name);
    void linkPatch(const std::string &name);
    void unlinkPatch();
    bool loadExample(const std::string &name);
    bool loadPreset(const std::string &file);
    bool createPatch(const std::string &name, const std::string &code);
    bool deletePatch(const std::string &name);
    void queueMidiFromUI(uint8_t status, uint8_t d1, uint8_t d2);
    void setParamFromUI(uint32_t index, float scaledValue, const std::string &gesture);

    std::string sourceCode() const;
    std::string libraryCode() const;
    std::string linkedPatch() const;
    UPStore &store() { return *store_; }
    JSEngine *engine() { return engine_; }
    double sampleRate() const { return sampleRate_; }
    uint32_t inputChannels() const { return inChannels_; }
    uint32_t outputChannels() const { return outChannels_; }
    bool isEngineAlive() const;

    std::string paramDeclsJSON() const;
    void copyParamDecls(JSEParamDecl out[JSE_MAX_PARAMS]) const;

    // Periodic main-thread tick (called by CLAP timer or UI timer)
    void pollMainThread();

    // CLAP lifecycle
    bool init();
    bool activate(double sampleRate, uint32_t minFrames, uint32_t maxFrames);
    void deactivate();
    bool startProcessing();
    void stopProcessing();
    void reset();
    clap_process_status process(const clap_process_t *process);
    void flushParams(const clap_input_events_t *in, const clap_output_events_t *out);

    bool saveState(const clap_ostream_t *stream) const;
    bool loadState(const clap_istream_t *stream);

    // GUI callbacks
    bool guiCreate(const char *api, bool isFloating);
    void guiDestroy();
    bool guiGetSize(uint32_t *width, uint32_t *height) const;
    bool guiSetSize(uint32_t width, uint32_t height);
    bool guiSetParent(const clap_window_t *window);
    bool guiShow();
    bool guiHide();

private:
    void handleIncomingEvents(const clap_input_events_t *in);
    void emitPendingUiParamEvents(const clap_output_events_t *out);
    void serviceMedia();

    clap_plugin_t plugin_{};
    const clap_host_t *host_ = nullptr;
    const clap_host_params_t *hostParams_ = nullptr;
    const clap_host_timer_support_t *hostTimer_ = nullptr;
    clap_id timerId_ = CLAP_INVALID_ID;

    std::unique_ptr<UPStore> store_;
    JSEngine *engine_ = nullptr;
    std::unique_ptr<UPEditor> editor_;

    double sampleRate_ = 48000.0;
    uint32_t maxFrames_ = 512;
    uint32_t inChannels_ = 2;
    uint32_t outChannels_ = 2;

    mutable std::mutex stateLock_;
    std::string sourceCode_;
    std::string libraryCode_;
    std::string libraryName_ = "default-library/library.js";
    std::string linkedPatch_;
    JSEParamDecl paramDecls_[JSE_MAX_PARAMS]{};
    uint64_t paramDeclsGen_ = 0;

    std::mutex uiParamMutex_;
    std::vector<ParamUiChange> uiParamQueue_;

    std::atomic<int64_t> lastRenderMs_{0};
    uint32_t guiWidth_ = 984;
    uint32_t guiHeight_ = 672;
};

} // namespace up
