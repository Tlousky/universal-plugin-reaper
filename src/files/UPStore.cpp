#include "UPStore.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>

namespace fs = std::filesystem;

namespace up {

UPStore::UPStore(fs::path resourceDir)
    : resourceDir_(std::move(resourceDir)), userRoot_(defaultUserRoot()) {
    std::error_code ec;
    fs::create_directories(userRoot_ / "patches", ec);
    fs::create_directories(userRoot_ / "libraries", ec);
    fs::create_directories(userRoot_ / "media", ec);
}

fs::path UPStore::defaultUserRoot() {
    fs::path home;
#ifdef _WIN32
    if (const char *p = std::getenv("USERPROFILE")) home = fs::u8path(p);
#else
    if (const char *p = std::getenv("HOME")) home = fs::u8path(p);
#endif
    if (home.empty()) home = fs::temp_directory_path();
    return home / "Music" / "Universal Plug-In";
}

fs::path UPStore::locateResourcesDir(const fs::path &modulePath) {
    std::error_code ec;
    fs::path base = modulePath.parent_path();
    const fs::path candidates[] = {
        base / "resources",
        base / "UniversalPlugin-resources",
        base.parent_path() / "Resources",
        base.parent_path() / "resources",
        fs::current_path(ec) / "resources",
    };
    for (const auto &c : candidates) {
        if (!c.empty() && fs::exists(c / "runtime.js", ec)) return c;
    }
    return base / "resources";
}

bool UPStore::isSafeFilename(const std::string &name) {
    if (name.empty() || name.size() > 120) return false;
    if (name[0] == '.' || name.find('/') != std::string::npos ||
        name.find('\\') != std::string::npos || name.find("..") != std::string::npos) {
        return false;
    }
    return true;
}

std::string UPStore::readFileText(const fs::path &p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return {};
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

bool UPStore::writeFileText(const fs::path &p, const std::string &text) {
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    f.write(text.data(), static_cast<std::streamsize>(text.size()));
    return f.good();
}

std::string UPStore::jsonEscape(const std::string &s) {
    std::string out;
    out.reserve(s.size() + 8);
    out.push_back('"');
    for (unsigned char c : s) {
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
        }
    }
    out.push_back('"');
    return out;
}

std::string UPStore::loadRuntimeSource() const {
    return readFileText(resourceDir_ / "runtime.js");
}

std::string UPStore::loadUIRuntimeSource() const {
    return readFileText(resourceDir_ / "ui-runtime.js");
}

std::string UPStore::loadDefaultLibrarySource() const {
    return readFileText(resourceDir_ / "default-library" / "library.js");
}

std::string UPStore::loadDefaultPatchSource() const {
    std::string s = readFileText(resourceDir_ / "default-library" / "examples" / "01-sine-v1.js");
    if (!s.empty()) return s;
    return "// Universal Plug-In (REAPER)\n"
           "const freq = param(\"Frequency\", { min: 60, max: 1200, default: 220, unit: \"Hz\", curve: \"log\" });\n"
           "const amp = param(\"Level\", { min: 0, max: 0.5, default: 0.15 });\n"
           "let phase = 0;\n"
           "function process(inputs, outputs) {\n"
           "  const s = Math.sin(phase * 2 * Math.PI) * amp.value;\n"
           "  phase = (phase + freq.value / sampleRate) % 1;\n"
           "  outputs[0] = outputs[1] = s;\n"
           "}\n";
}

std::vector<std::string> UPStore::listPatches() const {
    std::vector<std::string> out;
    std::error_code ec;
    for (const auto &ent : fs::directory_iterator(userRoot_ / "patches", ec)) {
        if (!ent.is_regular_file(ec)) continue;
        std::string name = ent.path().filename().u8string();
        if (name.size() > 3 && name.substr(name.size() - 3) == ".js" && name[0] != '.') {
            out.push_back(name);
        }
    }
    std::sort(out.begin(), out.end());
    return out;
}

std::vector<ExampleInfo> UPStore::listExamples() const {
    std::vector<ExampleInfo> out;
    std::error_code ec;
    fs::path dir = resourceDir_ / "default-library" / "examples";
    for (const auto &ent : fs::directory_iterator(dir, ec)) {
        if (!ent.is_regular_file(ec)) continue;
        std::string name = ent.path().filename().u8string();
        if (name.size() <= 3 || name.substr(name.size() - 3) != ".js" || name[0] == '.') continue;
        std::string title = name;
        std::ifstream f(ent.path());
        std::string firstLine;
        if (std::getline(f, firstLine)) {
            if (firstLine.rfind("//", 0) == 0) {
                firstLine = firstLine.substr(2);
                while (!firstLine.empty() && (firstLine.front() == ' ' || firstLine.front() == '\t')) firstLine.erase(firstLine.begin());
                while (!firstLine.empty() && (firstLine.back() == '\r' || firstLine.back() == ' ')) firstLine.pop_back();
                auto dash = firstLine.find(" \xE2\x80\x94 ");
                if (dash != std::string::npos) firstLine = firstLine.substr(0, dash);
                if (!firstLine.empty()) title = firstLine;
            }
        }
        out.push_back({name, title});
    }
    std::sort(out.begin(), out.end(), [](const ExampleInfo &a, const ExampleInfo &b) {
        return a.file < b.file;
    });
    return out;
}

std::vector<std::string> UPStore::listMedia() const {
    std::vector<std::string> out;
    std::error_code ec;
    for (const auto &ent : fs::directory_iterator(userRoot_ / "media", ec)) {
        if (!ent.is_regular_file(ec)) continue;
        std::string name = ent.path().filename().u8string();
        if (!name.empty() && name[0] != '.') out.push_back(name);
    }
    std::sort(out.begin(), out.end());
    return out;
}

std::string UPStore::mediaFilesJSON() const {
    auto files = listMedia();
    std::string out = "[";
    for (size_t i = 0; i < files.size(); ++i) {
        if (i > 0) out.push_back(',');
        out += jsonEscape(files[i]);
    }
    out.push_back(']');
    return out;
}

bool UPStore::readPatch(const std::string &name, std::string &out) const {
    if (!isSafeFilename(name)) return false;
    fs::path p = userRoot_ / "patches" / fs::u8path(name);
    std::error_code ec;
    if (!fs::is_regular_file(p, ec)) return false;
    out = readFileText(p);
    return true;
}

bool UPStore::writePatch(const std::string &name, const std::string &code) const {
    if (!isSafeFilename(name)) return false;
    return writeFileText(userRoot_ / "patches" / fs::u8path(name), code);
}

bool UPStore::deletePatch(const std::string &name) const {
    if (!isSafeFilename(name)) return false;
    std::error_code ec;
    return fs::remove(userRoot_ / "patches" / fs::u8path(name), ec);
}

bool UPStore::readExample(const std::string &name, std::string &out) const {
    if (!isSafeFilename(name)) return false;
    fs::path p = resourceDir_ / "default-library" / "examples" / fs::u8path(name);
    std::error_code ec;
    if (!fs::is_regular_file(p, ec)) return false;
    out = readFileText(p);
    return true;
}

bool UPStore::readStarter(const std::string &kind, std::string &out) const {
    std::string fname = "new-" + kind + ".js";
    if (!isSafeFilename(fname)) return false;
    fs::path p = resourceDir_ / "default-library" / fs::u8path(fname);
    std::error_code ec;
    if (!fs::is_regular_file(p, ec)) return false;
    out = readFileText(p);
    return true;
}

std::string UPStore::loadPresetsCatalogJSON() const {
    std::string s = readFileText(resourceDir_ / "presets" / "catalog.json");
    return s.empty() ? "[]" : s;
}

bool UPStore::readPreset(const std::string &file, std::string &out) const {
    if (!isSafeFilename(file)) return false;
    fs::path p = resourceDir_ / "presets" / fs::u8path(file);
    std::error_code ec;
    if (!fs::is_regular_file(p, ec)) return false;
    out = readFileText(p);
    return true;
}

std::string UPStore::loadAISettingsJSON() const {
    std::string s = readFileText(userRoot_ / "ai-settings.json");
    return s.empty() ? "{}" : s;
}

bool UPStore::saveAISettingsJSON(const std::string &json) const {
    return writeFileText(userRoot_ / "ai-settings.json", json);
}

bool UPStore::readMediaWav(const std::string &name, WavBuffer &out) const {
    if (!isSafeFilename(name)) return false;
    fs::path p = userRoot_ / "media" / fs::u8path(name);
    FILE *f = std::fopen(p.string().c_str(), "rb");
    if (!f) return false;
    char id[4]; uint32_t sz = 0; uint16_t fmt = 0, nch = 0, bits = 0; uint32_t rate = 0;
    bool ok = false;
    if (std::fread(id, 1, 4, f) != 4 || std::memcmp(id, "RIFF", 4) ||
        std::fread(&sz, 4, 1, f) != 1 || std::fread(id, 1, 4, f) != 4 || std::memcmp(id, "WAVE", 4)) {
        std::fclose(f);
        return false;
    }
    while (std::fread(id, 1, 4, f) == 4 && std::fread(&sz, 4, 1, f) == 1) {
        if (!std::memcmp(id, "fmt ", 4)) {
            long at = std::ftell(f);
            std::fread(&fmt, 2, 1, f); std::fread(&nch, 2, 1, f); std::fread(&rate, 4, 1, f);
            std::fseek(f, 6, SEEK_CUR); std::fread(&bits, 2, 1, f);
            std::fseek(f, at + static_cast<long>(sz + (sz & 1)), SEEK_SET);
        } else if (!std::memcmp(id, "data", 4)) {
            if (!nch || nch > 8 || bits < 8) break;
            uint32_t bps = bits / 8;
            uint32_t frames = sz / (bps * nch);
            out.channels = nch;
            out.frames = frames;
            out.sampleRate = rate;
            out.data.assign(nch, std::vector<float>(frames, 0.0f));
            for (uint32_t i = 0; i < frames; ++i) {
                for (uint32_t c = 0; c < nch; ++c) {
                    if (fmt == 3 && bits == 32) {
                        float v = 0; std::fread(&v, 4, 1, f); out.data[c][i] = v;
                    } else if (fmt == 1 && bits == 16) {
                        int16_t v = 0; std::fread(&v, 2, 1, f); out.data[c][i] = v / 32768.0f;
                    } else {
                        std::fseek(f, static_cast<long>(bps), SEEK_CUR);
                    }
                }
            }
            ok = true;
            break;
        } else {
            std::fseek(f, static_cast<long>(sz + (sz & 1)), SEEK_CUR);
        }
    }
    std::fclose(f);
    return ok;
}

bool UPStore::writeMediaWav(const std::string &name, uint32_t channels, uint32_t frames,
                            double sampleRate, const float *const *data) const {
    if (!isSafeFilename(name) || channels == 0 || channels > 8 || frames == 0) return false;
    fs::path p = userRoot_ / "media" / fs::u8path(name);
    FILE *f = std::fopen(p.string().c_str(), "wb");
    if (!f) return false;
    auto writeU32 = [&](uint32_t v) { std::fwrite(&v, 4, 1, f); };
    auto writeU16 = [&](uint16_t v) { std::fwrite(&v, 2, 1, f); };
    uint32_t sr = static_cast<uint32_t>(sampleRate > 0 ? sampleRate : 48000.0);
    uint32_t dataBytes = frames * channels * 4;
    std::fwrite("RIFF", 1, 4, f); writeU32(36 + dataBytes); std::fwrite("WAVE", 1, 4, f);
    std::fwrite("fmt ", 1, 4, f); writeU32(16);
    writeU16(3); writeU16(static_cast<uint16_t>(channels));
    writeU32(sr); writeU32(sr * channels * 4);
    writeU16(static_cast<uint16_t>(channels * 4)); writeU16(32);
    std::fwrite("data", 1, 4, f); writeU32(dataBytes);
    std::vector<float> inter(static_cast<size_t>(frames) * channels);
    for (uint32_t i = 0; i < frames; ++i)
        for (uint32_t c = 0; c < channels; ++c)
            inter[static_cast<size_t>(i) * channels + c] = data[c][i];
    std::fwrite(inter.data(), 4, inter.size(), f);
    std::fclose(f);
    return true;
}

} // namespace up
