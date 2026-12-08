#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace up {

struct ExampleInfo {
    std::string file;
    std::string title;
};

struct WavBuffer {
    uint32_t channels = 0;
    uint32_t frames = 0;
    double sampleRate = 48000.0;
    std::vector<std::vector<float>> data;
};

// Cross-platform file store for ~/Music/Universal Plug-In/ and bundled resources.
class UPStore {
public:
    explicit UPStore(std::filesystem::path resourceDir);

    static std::filesystem::path defaultUserRoot();
    static std::filesystem::path locateResourcesDir(const std::filesystem::path &modulePath);

    const std::filesystem::path &userRoot() const { return userRoot_; }
    const std::filesystem::path &resourceDir() const { return resourceDir_; }

    std::string loadRuntimeSource() const;
    std::string loadUIRuntimeSource() const;
    std::string loadDefaultLibrarySource() const;
    std::string loadDefaultPatchSource() const;

    std::vector<std::string> listPatches() const;
    std::vector<ExampleInfo> listExamples() const;
    std::vector<std::string> listMedia() const;
    std::string mediaFilesJSON() const;

    bool readPatch(const std::string &name, std::string &out) const;
    bool writePatch(const std::string &name, const std::string &code) const;
    bool deletePatch(const std::string &name) const;

    bool readExample(const std::string &name, std::string &out) const;
    bool readStarter(const std::string &kind, std::string &out) const;

    std::string loadPresetsCatalogJSON() const;
    bool readPreset(const std::string &file, std::string &out) const;

    std::string loadAISettingsJSON() const;
    bool saveAISettingsJSON(const std::string &json) const;

    bool readMediaWav(const std::string &name, WavBuffer &out) const;
    bool writeMediaWav(const std::string &name, uint32_t channels, uint32_t frames,
                       double sampleRate, const float *const *data) const;

    static std::string readFileText(const std::filesystem::path &p);
    static bool writeFileText(const std::filesystem::path &p, const std::string &text);
    static std::string jsonEscape(const std::string &s);

private:
    static bool isSafeFilename(const std::string &name);

    std::filesystem::path resourceDir_;
    std::filesystem::path userRoot_;
};

} // namespace up
