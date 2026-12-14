#pragma once

// Native C++17 acoustic physical-modeling DSP engine for Universal Plug-In.
// Adapted from wustep/instruments (MIT License, Copyright (c) 2026 Stephen Wu)
// Source: https://github.com/wustep/instruments

#include <cstdint>
#include <memory>

namespace up {

enum class NativeInstrument : int {
    ConcertPiano = 0,
    ConcertHarp = 1,
    Glockenspiel = 2,
    Timpani = 3,
    BowedStrings = 4,
    ConcertFlute = 5,
    Clarinet = 6,
    OrchestralBrass = 7,
};

class NativeDSP {
public:
    NativeDSP();
    ~NativeDSP();

    NativeDSP(const NativeDSP &) = delete;
    NativeDSP &operator=(const NativeDSP &) = delete;

    void reset();
    void process(int instrumentId,
                 float *outL,
                 float *outR,
                 uint32_t frames,
                 const uint8_t *midiBuf,
                 uint32_t midiCount,
                 const double *params,
                 int paramCount,
                 double sampleRate);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace up
