// Cross-platform CLAP validation smoke test host.
// Dynamically loads UniversalPlugin.clap, exercises audio/MIDI/params/state/GUI,
// and exits 0 only when every predicate passes on the real plugin binary.

#include <clap/clap.h>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

struct MemStream {
    std::vector<uint8_t> data;
    size_t readPos = 0;
};

static int64_t memWrite(const clap_ostream_t *s, const void *buf, uint64_t size) {
    auto *m = static_cast<MemStream *>(s->ctx);
    const auto *p = static_cast<const uint8_t *>(buf);
    m->data.insert(m->data.end(), p, p + size);
    return static_cast<int64_t>(size);
}

static int64_t memRead(const clap_istream_t *s, void *buf, uint64_t size) {
    auto *m = static_cast<MemStream *>(s->ctx);
    if (m->readPos >= m->data.size()) return 0;
    size_t avail = m->data.size() - m->readPos;
    size_t n = size < avail ? static_cast<size_t>(size) : avail;
    std::memcpy(buf, m->data.data() + m->readPos, n);
    m->readPos += n;
    return static_cast<int64_t>(n);
}

struct SimpleEvents {
    std::vector<clap_event_midi_t> midi;
};

static uint32_t inEventsSize(const clap_input_events_t *list) {
    return static_cast<uint32_t>(static_cast<const SimpleEvents *>(list->ctx)->midi.size());
}

static const clap_event_header_t *inEventsGet(const clap_input_events_t *list, uint32_t idx) {
    return &static_cast<const SimpleEvents *>(list->ctx)->midi[idx].header;
}

static bool outEventsTryPush(const clap_output_events_t *, const clap_event_header_t *) {
    return true;
}

static const clap_host_params_t kHostParams = {
    [](const clap_host_t *, clap_param_rescan_flags) {},
    [](const clap_host_t *, clap_id, clap_param_clear_flags) {},
    [](const clap_host_t *) {}
};

static const clap_host_timer_support_t kHostTimer = {
    [](const clap_host_t *, uint32_t, clap_id *id) { if (id) *id = 1; return true; },
    [](const clap_host_t *, clap_id) { return true; }
};

static const clap_host_t kHost = {
    CLAP_VERSION,
    nullptr,
    "UP Smoke Host",
    "Test",
    "",
    "1.0",
    [](const clap_host_t *, const char *ext) -> const void * {
        if (std::strcmp(ext, CLAP_EXT_PARAMS) == 0) return &kHostParams;
        if (std::strcmp(ext, CLAP_EXT_TIMER_SUPPORT) == 0) return &kHostTimer;
        return nullptr;
    },
    [](const clap_host_t *) {},
    [](const clap_host_t *) {},
    [](const clap_host_t *) {}
};

static bool fail(const char *msg) {
    std::fprintf(stderr, "FAIL: %s\n", msg);
    return false;
}

static double renderBlocks(const clap_plugin_t *plug, int blocks, bool sendMidi) {
    constexpr uint32_t kFrames = 512;
    float inL[kFrames]{}, inR[kFrames]{}, outL[kFrames]{}, outR[kFrames]{};
    float *inPtrs[2] = { inL, inR };
    float *outPtrs[2] = { outL, outR };

    clap_audio_buffer_t inBuf{};
    inBuf.data32 = inPtrs;
    inBuf.channel_count = 2;
    clap_audio_buffer_t outBuf{};
    outBuf.data32 = outPtrs;
    outBuf.channel_count = 2;

    double sumSq = 0.0;
    uint64_t total = 0;

    for (int b = 0; b < blocks; ++b) {
        SimpleEvents evs;
        if (sendMidi && b == 0) {
            clap_event_midi_t m{};
            m.header.size = sizeof(m);
            m.header.time = 0;
            m.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
            m.header.type = CLAP_EVENT_MIDI;
            m.data[0] = 0x90; m.data[1] = 60; m.data[2] = 100;
            evs.midi.push_back(m);
        }
        clap_input_events_t inEv{ &evs, inEventsSize, inEventsGet };
        clap_output_events_t outEv{ nullptr, outEventsTryPush };

        clap_process_t proc{};
        proc.steady_time = b * kFrames;
        proc.frames_count = kFrames;
        proc.audio_inputs = &inBuf;
        proc.audio_inputs_count = 1;
        proc.audio_outputs = &outBuf;
        proc.audio_outputs_count = 1;
        proc.in_events = &inEv;
        proc.out_events = &outEv;

        std::memset(outL, 0, sizeof(outL));
        std::memset(outR, 0, sizeof(outR));
        plug->process(plug, &proc);

        for (uint32_t i = 0; i < kFrames; ++i) {
            if (!std::isfinite(outL[i]) || !std::isfinite(outR[i])) return -1.0;
            sumSq += static_cast<double>(outL[i]) * outL[i];
        }
        total += kFrames;
    }
    return std::sqrt(sumSq / static_cast<double>(total));
}

int main(int argc, char **argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: clap_smoke_test <path-to-UniversalPlugin.clap>\n");
        return 2;
    }
    const char *path = argv[1];

#ifdef _WIN32
    HMODULE mod = LoadLibraryA(path);
    if (!mod) { std::fprintf(stderr, "LoadLibrary failed (%lu): %s\n", GetLastError(), path); return 1; }
    auto *entry = reinterpret_cast<const clap_plugin_entry_t *>(GetProcAddress(mod, "clap_entry"));
#else
    void *mod = dlopen(path, RTLD_NOW);
    if (!mod) { std::fprintf(stderr, "dlopen failed: %s\n", dlerror()); return 1; }
    auto *entry = reinterpret_cast<const clap_plugin_entry_t *>(dlsym(mod, "clap_entry"));
#endif
    if (!entry) return fail("clap_entry symbol not found"), 1;
    if (!entry->init(path)) return fail("clap_entry.init failed"), 1;

    auto *factory = static_cast<const clap_plugin_factory_t *>(entry->get_factory(CLAP_PLUGIN_FACTORY_ID));
    if (!factory || factory->get_plugin_count(factory) != 1) return fail("plugin factory count != 1"), 1;

    const clap_plugin_descriptor_t *desc = factory->get_plugin_descriptor(factory, 0);
    if (!desc || std::strcmp(desc->id, "com.inkandswitch.universal-plugin.reaper") != 0)
        return fail("unexpected plugin descriptor"), 1;
    std::printf("PASS  loaded CLAP plugin: %s (%s)\n", desc->name, desc->id);

    const clap_plugin_t *plug = factory->create_plugin(factory, &kHost, desc->id);
    if (!plug || !plug->init(plug)) return fail("create_plugin / init failed"), 1;

    auto *audioPorts = static_cast<const clap_plugin_audio_ports_t *>(plug->get_extension(plug, CLAP_EXT_AUDIO_PORTS));
    auto *notePorts  = static_cast<const clap_plugin_note_ports_t *>(plug->get_extension(plug, CLAP_EXT_NOTE_PORTS));
    auto *params     = static_cast<const clap_plugin_params_t *>(plug->get_extension(plug, CLAP_EXT_PARAMS));
    auto *state      = static_cast<const clap_plugin_state_t *>(plug->get_extension(plug, CLAP_EXT_STATE));
    auto *gui        = static_cast<const clap_plugin_gui_t *>(plug->get_extension(plug, CLAP_EXT_GUI));
    if (!audioPorts || !notePorts || !params || !state || !gui)
        return fail("missing required CLAP extensions"), 1;

    if (audioPorts->count(plug, true) != 1 || audioPorts->count(plug, false) != 1)
        return fail("expected 1 stereo audio in and 1 stereo audio out"), 1;
    if (notePorts->count(plug, true) != 1 || notePorts->count(plug, false) != 1)
        return fail("expected 1 note in and 1 note out"), 1;
    if (params->count(plug) != 64)
        return fail("expected 64 parameter slots"), 1;
    std::printf("PASS  extensions verified (audio/note/params/state/gui)\n");

    if (!plug->activate(plug, 48000.0, 1, 512) || !plug->start_processing(plug))
        return fail("activate / start_processing failed"), 1;

    // Multi-thread audio worker pool test (REAPER runs process() on different worker threads):
    // Run block 0 on a fresh worker thread (typically higher stack address on Windows),
    // then run subsequent blocks on the main thread (lower stack address) and other workers.
    double firstRms = 0.0;
    {
        std::thread t0([&]() { firstRms = renderBlocks(plug, 10, true); });
        t0.join();
    }
    if (firstRms < 0.01 || firstRms > 2.0) {
        std::fprintf(stderr, "FAIL: initial worker thread audio RMS %.6f\n", firstRms);
        return 1;
    }
    double rms = renderBlocks(plug, 20, false);
    if (rms < 0.01 || rms > 2.0) {
        std::fprintf(stderr, "FAIL: main thread after worker audio RMS %.6f (QuickJS stack_top mismatch)\n", rms);
        return 1;
    }
    plug->on_main_thread(plug);
    std::printf("PASS  rendered audio across worker -> main thread (rms=%.6f)\n", rms);

    double workerRms = 0.0;
    for (int t = 0; t < 4; ++t) {
        std::thread worker([&]() {
            volatile char stackPad[64 * 1024];
            stackPad[0] = static_cast<char>(t);
            (void)stackPad[0];
            workerRms = renderBlocks(plug, 10, false);
        });
        worker.join();
        if (workerRms < 0.01 || workerRms > 2.0) {
            std::fprintf(stderr, "FAIL: worker thread %d audio RMS %.6f (stack top mismatch / muted)\n", t, workerRms);
            return 1;
        }
    }
    std::printf("PASS  multi-thread audio worker pool (4 threads, rms=%.6f)\n", workerRms);

    // State save + load round-trip on a fresh instance
    MemStream mem;
    clap_ostream_t os{ &mem, memWrite };
    if (!state->save(plug, &os) || mem.data.empty()) return fail("state->save failed"), 1;

    const clap_plugin_t *plug2 = factory->create_plugin(factory, &kHost, desc->id);
    if (!plug2 || !plug2->init(plug2)) return fail("second instance init failed"), 1;
    clap_istream_t is{ &mem, memRead };
    if (!state->load(plug2, &is)) return fail("state->load failed"), 1;
    if (!plug2->activate(plug2, 48000.0, 1, 512) || !plug2->start_processing(plug2))
        return fail("second instance activate failed"), 1;
    double rms2 = renderBlocks(plug2, 30, true);
    if (rms2 < 0.01 || rms2 > 2.0) return fail("restored instance audio RMS out of range"), 1;
    plug2->stop_processing(plug2);
    plug2->deactivate(plug2);
    plug2->destroy(plug2);
    std::printf("PASS  state save/load round-trip (%zu bytes, rms=%.6f)\n", mem.data.size(), rms2);

    // Verify GUI extension API metadata
    const char *prefApi = nullptr;
    bool isFloating = true;
    if (!gui->get_preferred_api(plug, &prefApi, &isFloating) || !prefApi || isFloating)
        return fail("gui->get_preferred_api failed"), 1;
    if (!gui->is_api_supported(plug, prefApi, false))
        return fail("gui->is_api_supported returned false for preferred API"), 1;
    uint32_t w = 0, h = 0;
    if (!gui->get_size(plug, &w, &h) || w < 480 || h < 320)
        return fail("gui->get_size invalid"), 1;
    std::printf("PASS  GUI metadata verified (%s, %ux%u)\n", prefApi, w, h);

    plug->stop_processing(plug);
    plug->deactivate(plug);
    plug->destroy(plug);
    entry->deinit();
#ifdef _WIN32
    FreeLibrary(mod);
#else
    dlclose(mod);
#endif
    std::printf("ALL CLAP SMOKE CHECKS PASSED\n");
    return 0;
}
