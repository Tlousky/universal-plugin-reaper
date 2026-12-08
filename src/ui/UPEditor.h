#pragma once

#include "JSEngine.h"

#include <clap/clap.h>

#include <cstdint>
#include <memory>
#include <string>

namespace up {

class UPPlugin;

class UPEditor {
public:
    explicit UPEditor(UPPlugin &plugin);
    ~UPEditor();

    bool create(const char *api, bool isFloating);
    void destroy();
    bool setParent(const clap_window_t *window);
    bool setSize(uint32_t width, uint32_t height);
    bool show();
    bool hide();

    // Called from UPPlugin::pollMainThread() on the main thread
    void poll();
    void pushParamDecls(const std::string &json);
    void pushCode(const std::string &code, bool fromFile);
    void pushLibraryCode(const std::string &code, bool fromFile);
    void pushPatchFiles();
    void pushLibraryFiles();
    void pushMediaFiles();
    void pushStatus(const std::string &status, bool isError, const std::string &libraryError);
    void appendLog(const std::string &log);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace up
