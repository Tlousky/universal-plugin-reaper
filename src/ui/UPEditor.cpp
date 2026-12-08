#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#elif defined(__APPLE__)
#import <Cocoa/Cocoa.h>
#endif

#include "UPEditor.h"
#include "../plugin/UPPlugin.h"

#include <choc/gui/choc_WebView.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <vector>

namespace fs = std::filesystem;

namespace up {

namespace {

std::string mimeTypeForPath(const std::string &path) {
    auto dot = path.rfind('.');
    if (dot == std::string::npos) return "application/octet-stream";
    std::string ext = path.substr(dot);
    if (ext == ".html" || ext == ".htm") return "text/html; charset=utf-8";
    if (ext == ".js") return "application/javascript; charset=utf-8";
    if (ext == ".css") return "text/css; charset=utf-8";
    if (ext == ".json") return "application/json; charset=utf-8";
    if (ext == ".svg") return "image/svg+xml";
    if (ext == ".png") return "image/png";
    if (ext == ".md" || ext == ".txt") return "text/plain; charset=utf-8";
    return "application/octet-stream";
}

// Minimal JSON field extractors for bridge messages
bool jsonGetString(const std::string &json, const std::string &key, std::string &out) {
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
                default: res.push_back(esc); break;
            }
        } else {
            res.push_back(c);
        }
    }
    return false;
}

bool jsonGetBool(const std::string &json, const std::string &key, bool &out) {
    std::string needle = "\"" + key + "\"";
    auto pos = json.find(needle);
    if (pos == std::string::npos) return false;
    pos = json.find(':', pos + needle.size());
    if (pos == std::string::npos) return false;
    ++pos;
    while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t')) ++pos;
    if (json.compare(pos, 4, "true") == 0) { out = true; return true; }
    if (json.compare(pos, 5, "false") == 0) { out = false; return true; }
    return false;
}

bool jsonGetDouble(const std::string &json, const std::string &key, double &out) {
    std::string needle = "\"" + key + "\"";
    auto pos = json.find(needle);
    if (pos == std::string::npos) return false;
    pos = json.find(':', pos + needle.size());
    if (pos == std::string::npos) return false;
    ++pos;
    while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t')) ++pos;
    char *end = nullptr;
    double v = std::strtod(json.c_str() + pos, &end);
    if (end == json.c_str() + pos) return false;
    out = v;
    return true;
}

} // namespace

struct UPEditor::Impl {
    explicit Impl(UPPlugin &p) : plugin(p) {}

    UPPlugin &plugin;
    std::unique_ptr<choc::ui::WebView> webView;
    bool pageReady = false;
    bool engineAlive = false;
    bool engineAlivePushed = false;
    bool haveLastValues = false;
    float lastValues[JSE_MAX_PARAMS]{};
    float lastProbes[JSE_MAX_PROBES]{};
    int lastRecentPct = -1;
    int lastPeakPct = -1;
    uint32_t width = 984;
    uint32_t height = 672;
#ifdef _WIN32
    HWND parentHwnd = nullptr;
#endif

    void callJS(const std::string &script) {
        if (webView) webView->evaluateJavascript(script);
    }

    void callPageStr(const std::string &fn, const std::string &arg) {
        callJS("if(window." + fn + ")window." + fn + "(" + UPStore::jsonEscape(arg) + ");");
    }

    void callPageStrBool(const std::string &fn, const std::string &arg, bool flag) {
        callJS("if(window." + fn + ")window." + fn + "(" + UPStore::jsonEscape(arg) + "," + (flag ? "true" : "false") + ");");
    }

    void handleMessage(const std::string &json) {
        std::string type;
        if (!jsonGetString(json, "type", type)) return;

        if (type == "ready") {
            pageReady = true;
            engineAlivePushed = false;
            haveLastValues = false;
            std::memset(lastProbes, 0, sizeof(lastProbes));

            callPageStr("__setCode", plugin.sourceCode());
            callPageStr("__setLibraryCode", plugin.libraryCode());
            callPageStr("__setParamDecls", plugin.paramDeclsJSON());
            pushPatchFiles();
            pushLibraryFiles();
            pushMediaFiles();
            pushUISources();
            callPageStr("__setVersion", "0.1.0-reaper");
            callPageStr("__setThemePref", "auto");
            callJS("if(window.__setListedParameters)window.__setListedParameters(64,64);");
            JSEngineRepublishStatus(plugin.engine());
        } else if (type == "save") {
            std::string code;
            if (jsonGetString(json, "code", code)) {
                bool reset = false, reload = false;
                jsonGetBool(json, "reset", reset);
                jsonGetBool(json, "reload", reload);
                plugin.setSourceCode(code, reset, reload);
            }
        } else if (type == "saveLibrary") {
            std::string code;
            if (jsonGetString(json, "code", code)) {
                plugin.setLibraryCode(code, "library.js");
            }
        } else if (type == "setParam") {
            double idx = 0, val = 0;
            if (jsonGetDouble(json, "index", idx) && jsonGetDouble(json, "value", val)) {
                std::string gesture;
                jsonGetString(json, "gesture", gesture);
                plugin.setParamFromUI(static_cast<uint32_t>(idx), static_cast<float>(val), gesture);
            }
        } else if (type == "midi") {
            double s = 0, d1 = 0, d2 = 0;
            if (jsonGetDouble(json, "status", s) && jsonGetDouble(json, "d1", d1) && jsonGetDouble(json, "d2", d2)) {
                int st = static_cast<int>(s);
                if (st >= 0x80 && st <= 0xEF) {
                    plugin.queueMidiFromUI(
                        static_cast<uint8_t>(st),
                        static_cast<uint8_t>(std::max(0, std::min(127, static_cast<int>(d1)))),
                        static_cast<uint8_t>(std::max(0, std::min(127, static_cast<int>(d2)))));
                }
            }
        } else if (type == "loadExample") {
            std::string name;
            if (jsonGetString(json, "name", name)) {
                plugin.loadExample(name);
            }
        } else if (type == "linkPatch") {
            std::string name;
            if (jsonGetString(json, "name", name)) {
                plugin.linkPatch(name);
            }
        } else if (type == "unlinkPatch") {
            plugin.unlinkPatch();
        } else if (type == "newPatch") {
            std::string name, kind;
            if (jsonGetString(json, "name", name)) {
                if (name.size() < 3 || name.substr(name.size() - 3) != ".js") name += ".js";
                jsonGetString(json, "kind", kind);
                if (kind.empty()) kind = "synth";
                std::string code;
                if (plugin.store().readStarter(kind, code)) {
                    plugin.createPatch(name, code);
                }
            }
        } else if (type == "savePatchToFile") {
            std::string name, code;
            if (jsonGetString(json, "name", name) && jsonGetString(json, "code", code)) {
                if (name.size() < 3 || name.substr(name.size() - 3) != ".js") name += ".js";
                plugin.createPatch(name, code);
            }
        } else if (type == "deletePatch") {
            std::string name;
            if (jsonGetString(json, "name", name)) {
                plugin.deletePatch(name);
            }
        } else if (type == "openURL") {
            std::string url;
            if (jsonGetString(json, "url", url) && url.rfind("https://", 0) == 0) {
#ifdef _WIN32
                ShellExecuteA(nullptr, "open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
#endif
            }
        }
    }

    void pushPatchFiles() {
        if (!pageReady) return;
        auto patches = plugin.store().listPatches();
        auto examples = plugin.store().listExamples();
        std::string linked = plugin.linkedPatch();

        std::ostringstream ss;
        ss << "{\"files\":[";
        for (size_t i = 0; i < patches.size(); ++i) {
            if (i > 0) ss << ',';
            ss << UPStore::jsonEscape(patches[i]);
        }
        ss << "],\"examples\":[";
        for (size_t i = 0; i < examples.size(); ++i) {
            if (i > 0) ss << ',';
            ss << "{\"file\":" << UPStore::jsonEscape(examples[i].file)
               << ",\"title\":" << UPStore::jsonEscape(examples[i].title) << "}";
        }
        ss << "],\"otherExamples\":[],\"examplesLinked\":false,\"component\":\"aumf\""
           << ",\"starters\":[\"synth\",\"sound\",\"effect\"]"
           << ",\"linked\":" << (linked.empty() ? "null" : UPStore::jsonEscape(linked))
           << ",\"folder\":" << UPStore::jsonEscape(plugin.store().userRoot().u8string())
           << "}";
        callPageStr("__setPatchFiles", ss.str());
    }

    void pushLibraryFiles() {
        if (!pageReady) return;
        std::ostringstream ss;
        ss << "{\"libraries\":[{\"id\":\"default\",\"name\":\"Default\",\"yours\":false,\"editable\":true}]"
           << ",\"current\":{\"id\":\"default\",\"fp\":null,\"name\":\"Default\",\"yours\":false,\"editable\":true,\"origin\":null,\"note\":null}"
           << ",\"stamp\":\"// @library: default (Default)\""
           << ",\"folder\":" << UPStore::jsonEscape(plugin.store().userRoot().u8string())
           << "}";
        callPageStr("__setLibraryFiles", ss.str());
    }

    void pushMediaFiles() {
        if (!pageReady) return;
        callPageStr("__setMediaFiles", plugin.store().mediaFilesJSON());
    }

    void pushUISources() {
        if (!pageReady) return;
        std::ostringstream ss;
        ss << "{\"runtime\":" << UPStore::jsonEscape(plugin.store().loadRuntimeSource())
           << ",\"uiRuntime\":" << UPStore::jsonEscape(plugin.store().loadUIRuntimeSource())
           << ",\"sampleRate\":" << plugin.sampleRate()
           << ",\"numInputs\":" << plugin.inputChannels()
           << ",\"numOutputs\":" << plugin.outputChannels()
           << "}";
        callPageStr("__setUISources", ss.str());
    }
};

UPEditor::UPEditor(UPPlugin &plugin) : impl_(std::make_unique<Impl>(plugin)) {}
UPEditor::~UPEditor() { destroy(); }

bool UPEditor::create(const char *, bool) {
    choc::ui::WebView::Options opts;
    opts.enableDebugMode = false;
    opts.acceptsFirstMouseClick = true;

    fs::path resDir = impl_->plugin.store().resourceDir();
    opts.fetchResource = [resDir](const std::string &path) -> std::optional<choc::ui::WebView::Options::Resource> {
        std::string rel = path;
        if (rel.empty() || rel == "/") rel = "index.html";
        else if (rel[0] == '/') rel = rel.substr(1);
        auto q = rel.find('?');
        if (q != std::string::npos) rel = rel.substr(0, q);
        if (rel.find("..") != std::string::npos) return std::nullopt;

        fs::path full = resDir / fs::u8path(rel);
        std::ifstream f(full, std::ios::binary | std::ios::ate);
        if (!f) return std::nullopt;
        auto sz = f.tellg();
        if (sz < 0) return std::nullopt;
        f.seekg(0, std::ios::beg);
        choc::ui::WebView::Options::Resource res;
        res.data.resize(static_cast<size_t>(sz));
        if (sz > 0) f.read(reinterpret_cast<char *>(res.data.data()), sz);
        res.mimeType = mimeTypeForPath(rel);
        return res;
    };

    impl_->webView = std::make_unique<choc::ui::WebView>(opts);
    if (!impl_->webView || !impl_->webView->loadedOK()) {
        impl_->webView.reset();
        return false;
    }

    // Shim upstream's WKWebView message handler onto choc's native binding
    impl_->webView->addInitScript(
        "window.webkit = window.webkit || {};"
        "window.webkit.messageHandlers = window.webkit.messageHandlers || {};"
        "window.webkit.messageHandlers.bridge = {"
        "  postMessage: function(msg) {"
        "    if (typeof window.__upNativePost === 'function') {"
        "      window.__upNativePost(JSON.stringify(msg));"
        "    }"
        "  }"
        "};"
    );

    impl_->webView->bind("__upNativePost", [this](const choc::value::ValueView &args) -> choc::value::Value {
        if (args.isArray() && args.size() > 0 && args[0].isString()) {
            impl_->handleMessage(std::string(args[0].getString()));
        }
        return {};
    });

    impl_->webView->navigate({});
    return true;
}

void UPEditor::destroy() {
    if (!impl_) return;
    impl_->pageReady = false;
    impl_->webView.reset();
#ifdef _WIN32
    impl_->parentHwnd = nullptr;
#endif
}

bool UPEditor::setParent(const clap_window_t *window) {
    if (!impl_->webView || !window) return false;
#ifdef _WIN32
    HWND parent = static_cast<HWND>(window->win32);
    HWND child = static_cast<HWND>(impl_->webView->getViewHandle());
    if (!parent || !child) return false;
    impl_->parentHwnd = parent;
    LONG_PTR style = GetWindowLongPtrW(child, GWL_STYLE);
    style = (style & ~WS_POPUP) | WS_CHILD | WS_VISIBLE;
    SetWindowLongPtrW(child, GWL_STYLE, style);
    SetParent(child, parent);
    RECT rc{};
    if (GetClientRect(parent, &rc) && (rc.right - rc.left) > 0 && (rc.bottom - rc.top) > 0) {
        impl_->width = static_cast<uint32_t>(rc.right - rc.left);
        impl_->height = static_cast<uint32_t>(rc.bottom - rc.top);
    }
    MoveWindow(child, 0, 0, static_cast<int>(impl_->width), static_cast<int>(impl_->height), TRUE);
    return true;
#elif defined(__APPLE__)
    NSView *parent = (__bridge NSView *)window->cocoa;
    NSView *child = (__bridge NSView *)impl_->webView->getViewHandle();
    if (!parent || !child) return false;
    child.frame = parent.bounds;
    child.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    [parent addSubview:child];
    return true;
#else
    return true;
#endif
}

bool UPEditor::setSize(uint32_t width, uint32_t height) {
    impl_->width = width;
    impl_->height = height;
#ifdef _WIN32
    if (impl_->webView) {
        HWND child = static_cast<HWND>(impl_->webView->getViewHandle());
        if (child) MoveWindow(child, 0, 0, static_cast<int>(width), static_cast<int>(height), TRUE);
    }
#elif defined(__APPLE__)
    if (impl_->webView) {
        NSView *child = (__bridge NSView *)impl_->webView->getViewHandle();
        if (child) child.frame = NSMakeRect(0, 0, width, height);
    }
#endif
    return true;
}

bool UPEditor::show() {
#ifdef _WIN32
    if (impl_->webView) {
        HWND child = static_cast<HWND>(impl_->webView->getViewHandle());
        if (child) ShowWindow(child, SW_SHOW);
    }
#elif defined(__APPLE__)
    if (impl_->webView) {
        NSView *child = (__bridge NSView *)impl_->webView->getViewHandle();
        if (child) child.hidden = NO;
    }
#endif
    return true;
}

bool UPEditor::hide() {
#ifdef _WIN32
    if (impl_->webView) {
        HWND child = static_cast<HWND>(impl_->webView->getViewHandle());
        if (child) ShowWindow(child, SW_HIDE);
    }
#elif defined(__APPLE__)
    if (impl_->webView) {
        NSView *child = (__bridge NSView *)impl_->webView->getViewHandle();
        if (child) child.hidden = YES;
    }
#endif
    return true;
}

void UPEditor::poll() {
    if (!impl_->pageReady) return;

    char status[JSE_STATUS_CAP]{}, libErr[JSE_STATUS_CAP]{}, logBuf[JSE_LOG_CAP]{};
    bool isError = false;
    if (JSEngineCopyStatus(impl_->plugin.engine(), status, sizeof(status), &isError,
                           libErr, sizeof(libErr), logBuf, sizeof(logBuf))) {
        if (status[0] || libErr[0]) {
            pushStatus(status, isError, libErr);
        }
        if (logBuf[0]) {
            appendLog(logBuf);
        }
    }

    bool alive = impl_->plugin.isEngineAlive();
    if (alive != impl_->engineAlive || !impl_->engineAlivePushed) {
        impl_->engineAlive = alive;
        impl_->engineAlivePushed = true;
        impl_->callJS(std::string("if(window.__setEngineAlive)window.__setEngineAlive(") + (alive ? "true" : "false") + ");");
    }

    float recent = 0.0f, peak = 0.0f;
    JSEngineGetLoad(impl_->plugin.engine(), &recent, &peak);
    int r = static_cast<int>(std::lround(recent * 100.0f));
    int p = static_cast<int>(std::lround(peak * 100.0f));
    if (r != impl_->lastRecentPct || p != impl_->lastPeakPct) {
        impl_->lastRecentPct = r;
        impl_->lastPeakPct = p;
        impl_->callPageStr("__setLoad", std::to_string(r) + " " + std::to_string(p));
    }

    float vals[JSE_MAX_PARAMS];
    JSEngineCopyParamValues(impl_->plugin.engine(), vals);
    if (!impl_->haveLastValues || std::memcmp(vals, impl_->lastValues, sizeof(vals)) != 0) {
        std::memcpy(impl_->lastValues, vals, sizeof(vals));
        impl_->haveLastValues = true;
        std::ostringstream ss;
        ss << '[';
        for (uint32_t i = 0; i < JSE_MAX_PARAMS; ++i) {
            if (i > 0) ss << ',';
            ss << (std::isfinite(vals[i]) ? vals[i] : 0.0f);
        }
        ss << ']';
        impl_->callPageStr("__setParamValues", ss.str());
    }

    static float curProbes[JSE_MAX_PROBES];
    JSEngineCopyProbeValues(impl_->plugin.engine(), curProbes);
    for (uint32_t i = 0; i < JSE_MAX_PROBES; ++i) {
        if (!std::isfinite(curProbes[i])) curProbes[i] = 0.0f;
    }
    if (std::memcmp(curProbes, impl_->lastProbes, sizeof(curProbes)) != 0) {
        std::ostringstream ss;
        ss << '[';
        bool firstRun = true;
        uint32_t i = 0;
        while (i < JSE_MAX_PROBES) {
            if (curProbes[i] == impl_->lastProbes[i]) { ++i; continue; }
            uint32_t start = i, end = i + 1;
            for (uint32_t j = i + 1; j < JSE_MAX_PROBES && j - end < 32; ++j) {
                if (curProbes[j] != impl_->lastProbes[j]) end = j + 1;
            }
            if (!firstRun) ss << ',';
            firstRun = false;
            ss << '[' << start << ",[";
            for (uint32_t k = start; k < end; ++k) {
                if (k > start) ss << ',';
                ss << curProbes[k];
            }
            ss << "]]";
            i = end;
        }
        ss << ']';
        std::memcpy(impl_->lastProbes, curProbes, sizeof(curProbes));
        impl_->callPageStr("__setProbes", ss.str());
    }
}

void UPEditor::pushParamDecls(const std::string &json) {
    if (!impl_->pageReady) return;
    impl_->callPageStr("__setParamDecls", json);
    impl_->haveLastValues = false;
}

void UPEditor::pushCode(const std::string &code, bool fromFile) {
    if (!impl_->pageReady) return;
    impl_->callPageStrBool("__setCode", code, fromFile);
}

void UPEditor::pushLibraryCode(const std::string &code, bool fromFile) {
    if (!impl_->pageReady) return;
    impl_->callPageStrBool("__setLibraryCode", code, fromFile);
}

void UPEditor::pushPatchFiles() { impl_->pushPatchFiles(); }
void UPEditor::pushLibraryFiles() { impl_->pushLibraryFiles(); }
void UPEditor::pushMediaFiles() { impl_->pushMediaFiles(); }

void UPEditor::pushStatus(const std::string &status, bool isError, const std::string &libraryError) {
    if (!impl_->pageReady) return;
    impl_->callJS("if(window.__setStatus)window.__setStatus(" +
                  UPStore::jsonEscape(status) + "," +
                  (isError ? "true" : "false") + "," +
                  UPStore::jsonEscape(libraryError) + ");");
}

void UPEditor::appendLog(const std::string &log) {
    if (!impl_->pageReady) return;
    impl_->callPageStr("__appendLog", log);
}

} // namespace up
