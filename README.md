# Universal Plug-In for REAPER

Cross-platform CLAP port of [Ink & Switch's Universal Plug-In](https://github.com/inkandswitch/universal-plugin). Write JavaScript inside a REAPER track FX window, save, and hear audio and MIDI changes while the transport plays.

## What changed from upstream

Upstream targets macOS AUv3 with Objective-C, JavaScriptCore, and WKWebView. This port keeps the upstream JavaScript runtime (`resources/runtime.js`), default library (`resources/default-library/`), examples, CodeMirror 5 editor (`resources/index.html`), and test suites, and replaces the macOS-only native layers:

| Layer | Upstream (macOS AUv3) | This port (Cross-platform REAPER) |
|---|---|---|
| Plugin format | Three AUv3 components (instrument, MIDI+audio, audio effect) | One CLAP 1.2 plugin (`UniversalPlugin.clap`) plus a VST3 bundle (`UniversalPlugin.vst3` via `clap-wrapper`) with stereo audio I/O and MIDI I/O |
| JS & native DSP engine | Apple JavaScriptCore (`JSEngine.c`) | QuickJS-ng (`src/engine/JSEngine.cpp`) with interrupt watchdog plus a native C++17 acoustic physical-modeling engine and 16-line Hadamard FDN Room (`src/engine/UPNativeDSP.cpp`) |
| Editor web view | Apple WKWebView (`UPAudioUnitViewController.m`) | `choc::ui::WebView` (`src/ui/UPEditor.cpp`) wrapping WebView2 on Windows, WKWebView on macOS, and WebKitGTK on Linux |
| File storage and hashing | Foundation + CommonCrypto | C++17 `std::filesystem` + built-in SHA-256 (`src/files/UPStore.cpp`, `src/engine/UPFingerprint.cpp`) |

REAPER supports CLAP natively on Windows, macOS, and Linux, and routes both MIDI and stereo audio through a single track FX slot.

## Added features

- **Multi-provider AI Help tab:** choose Anthropic, OpenAI, or Google Gemini in the Help tab settings, store a separate API key per provider in `~/Music/Universal Plug-In/ai-settings.json` (never saved into REAPER project files), and apply or revert generated patch code in one click.
- **Extended Presets tab:** 23 MIT-licensed synths, physical-modeling acoustic instruments, and effects organized into 6 categories (`Analog & Bass`, `FM & Digital`, `Physical Modeling & Keys`, `Drums & Percussion`, `Effects & Textures`, and `Orchestral & Acoustic`) with search, category filters, and one-click loading.
- **Worker-thread stack safety and logging:** refreshes QuickJS's stack top on every audio block for REAPER's worker thread pool and logs engine status/errors to `~/Music/Universal Plug-In/plugin.log`.

## Build from source

Requirements: CMake 3.20 or later, a C++17 compiler (MSVC, Clang/llvm-mingw, or GCC), and Git. On Linux, install `libgtk-3-dev`, `libwebkit2gtk-4.1-dev`, and `libx11-dev`.

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --parallel
```

Build outputs in `build/`:

- `UniversalPlugin.clap` (the REAPER CLAP plugin)
- `UniversalPlugin.vst3/` (VST3 bundle for REAPER, Ableton, Cubase, FL Studio, etc., built via `free-audio/clap-wrapper`)
- `uprender` / `uprender.exe` (headless DSP renderer for tests)
- `clap_smoke_test` / `clap_smoke_test.exe` (host validation binary)

## Install in REAPER (or any VST3 DAW)

**CLAP:** Copy `build/UniversalPlugin.clap` and the `resources/` folder next to it into your CLAP plugin directory:

- Windows: `%COMMONPROGRAMFILES%\CLAP\UniversalPlugin\` (or any folder added in REAPER Preferences, Plug-ins, CLAP)
- macOS: `~/Library/Audio/Plug-Ins/CLAP/`
- Linux: `~/.clap/`

**VST3:** Copy the entire `build/UniversalPlugin.vst3` folder (which already includes `Contents/Resources/`) into your VST3 directory:

- Windows: `%COMMONPROGRAMFILES%\VST3\UniversalPlugin.vst3`
- macOS: `~/Library/Audio/Plug-Ins/VST3/UniversalPlugin.vst3`
- Linux: `~/.vst3/UniversalPlugin.vst3`

Restart REAPER or click **Re-scan** in Preferences, Plug-ins, CLAP. Insert **Universal Plug-In** on any track. User patches, libraries, and media live in `~/Music/Universal Plug-In/` (`%USERPROFILE%\Music\Universal Plug-In\` on Windows).

## Run tests

```bash
# Headless DSP tests (all upstream tests/dsp/*.js, examples, and starters)
python3 tests/run_dsp_tests.py

# JavaScript runtime and library unit tests (including C vs Node fingerprint parity)
node --test "tests/js/*.test.js"

# Dynamic CLAP binary smoke test (audio, MIDI, params, state round-trip, GUI metadata)
./build/clap_smoke_test ./build/UniversalPlugin.clap
```

## Attribution

- **Universal Plug-In** by Alex Warth at Ink & Switch (MIT): [inkandswitch/universal-plugin](https://github.com/inkandswitch/universal-plugin)
- **Orchestral & Acoustic presets** (`resources/presets/wustep-*.js`) adapted from **Instruments** by Stephen Wu (MIT): [wustep/instruments](https://github.com/wustep/instruments)
- Additional preset DSP inspirations: Robin Schmidt's **Open303** (MIT), Émilie Gillet's **Mutable Instruments Plaits** (MIT), and Perry R. Cook & Gary P. Scavone's **STK** (MIT). Every reproduced or adapted preset includes source attribution in its file header and in [THIRD_PARTY_LICENSES.md](THIRD_PARTY_LICENSES.md).

## License

MIT. See [LICENSE](LICENSE) and [THIRD_PARTY_LICENSES.md](THIRD_PARTY_LICENSES.md). Original project by Alex Warth at Ink & Switch.
