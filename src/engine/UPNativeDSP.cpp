// Native C++17 acoustic physical-modeling DSP engine + 16-line Hadamard FDN Room.
// Adapted from wustep/instruments (packages/engine/src/core/*)
// Original work Copyright (c) 2026 Stephen Wu — MIT License
// Source: https://github.com/wustep/instruments

#include "UPNativeDSP.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <vector>

namespace up {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kTwoPi = 2.0 * kPi;

inline double clampd(double x, double lo, double hi) {
    return x < lo ? lo : (x > hi ? hi : x);
}

inline double mtof(double note) {
    return 440.0 * std::pow(2.0, (note - 69.0) / 12.0);
}

inline double dbToLin(double db) {
    return std::pow(10.0, db / 20.0);
}

// Fast deterministic PRNG (xorshift32) for breath/rosin/mallet noise
struct FastRng {
    uint32_t s = 0x12345678u;
    inline double next() {
        uint32_t x = s;
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        s = x;
        return (static_cast<double>(x) * (2.0 / 4294967296.0)) - 1.0;
    }
};

// ── 16-line Hadamard FDN Concert-Hall Room (adapted from post.ts) ─────

struct ConcertRoom {
    static constexpr int N = 16;
    static constexpr int kErLen = 4096;
    // 16 mutually-prime lengths at 48 kHz (23 ms .. 75 ms)
    static constexpr int kBaseLens[N] = {
        1097, 1217, 1361, 1499, 1627, 1783, 1931, 2089,
        2251, 2423, 2609, 2797, 2999, 3203, 3413, 3617
    };
    // 6 early reflection taps (L, R) in samples at 48 kHz
    static constexpr int kErL[6] = { 311, 547, 787, 1031, 1303, 1609 };
    static constexpr int kErR[6] = { 353, 599, 829, 1087, 1367, 1669 };
    static constexpr double kErG[6] = { 0.28, -0.22, 0.18, -0.15, 0.12, -0.09 };

    double sr = 48000.0;
    std::array<std::vector<float>, N> lines;
    std::array<int, N> len{};
    std::array<int, N> idx{};
    std::array<double, N> lp{};
    std::array<double, N> gain{};
    std::vector<float> erBuf;
    int erIdx = 0;
    double erLpL = 0.0, erLpR = 0.0;
    double modPh = 0.0;

    void prepare(double sampleRate) {
        if (std::abs(sr - sampleRate) < 1.0 && !erBuf.empty()) return;
        sr = sampleRate > 8000.0 ? sampleRate : 48000.0;
        const double scale = sr / 48000.0;
        erBuf.assign(static_cast<size_t>(kErLen * std::max(1.0, scale)) + 16, 0.0f);
        erIdx = 0;
        erLpL = erLpR = 0.0;
        for (int i = 0; i < N; ++i) {
            len[i] = std::max(32, static_cast<int>(kBaseLens[i] * scale));
            lines[i].assign(static_cast<size_t>(len[i]), 0.0f);
            idx[i] = 0;
            lp[i] = 0.0;
            // RT60 ~ 1.75 s at mid frequencies
            const double tSec = static_cast<double>(len[i]) / sr;
            gain[i] = std::pow(10.0, -3.0 * tSec / 1.75);
        }
    }

    void reset() {
        for (auto &v : lines) std::fill(v.begin(), v.end(), 0.0f);
        idx.fill(0);
        lp.fill(0.0);
        std::fill(erBuf.begin(), erBuf.end(), 0.0f);
        erIdx = 0;
        erLpL = erLpR = 0.0;
    }

    inline void tick(double inL, double inR, double mix, double &outL, double &outR) {
        if (mix <= 0.001) {
            outL = inL;
            outR = inR;
            return;
        }
        const int erCap = static_cast<int>(erBuf.size());
        const double mono = 0.5 * (inL + inR);
        erBuf[erIdx] = static_cast<float>(mono);

        double erL = 0.0, erR = 0.0;
        const double scale = sr / 48000.0;
        for (int t = 0; t < 6; ++t) {
            int dL = std::min(erCap - 2, static_cast<int>(kErL[t] * scale));
            int dR = std::min(erCap - 2, static_cast<int>(kErR[t] * scale));
            erL += erBuf[(erIdx - dL + erCap) % erCap] * kErG[t];
            erR += erBuf[(erIdx - dR + erCap) % erCap] * kErG[t];
        }
        erIdx = (erIdx + 1) % erCap;
        erLpL += 0.35 * (erL - erLpL);
        erLpR += 0.35 * (erR - erLpR);

        double x[N];
        for (int i = 0; i < N; ++i) x[i] = lines[i][idx[i]];

        // 16-point Fast Walsh-Hadamard Transform (orthogonal, norm = 1/4)
        for (int step = 1; step < N; step <<= 1) {
            for (int i = 0; i < N; i += (step << 1)) {
                for (int j = 0; j < step; ++j) {
                    double a = x[i + j];
                    double b = x[i + j + step];
                    x[i + j] = a + b;
                    x[i + j + step] = a - b;
                }
            }
        }

        const double feed = mono * 0.22;
        double lateL = 0.0, lateR = 0.0;
        for (int i = 0; i < N; ++i) {
            const double h = x[i] * 0.25;
            // Per-line HF air absorption (treble decays faster than bass)
            lp[i] += 0.42 * (h - lp[i]);
            const double val = feed + lp[i] * gain[i];
            lines[i][idx[i]] = static_cast<float>(std::abs(val) < 1e-24 ? 0.0 : val);
            idx[i] = (idx[i] + 1 == len[i]) ? 0 : (idx[i] + 1);
            if (i & 1) lateR += h;
            else       lateL += h;
        }
        lateL *= 0.28;
        lateR *= 0.28;

        const double wetL = erLpL * 0.45 + lateL;
        const double wetR = erLpR * 0.45 + lateR;
        const double dryScale = 1.0 - 0.22 * mix;
        outL = inL * dryScale + wetL * mix;
        outR = inR * dryScale + wetR * mix;
    }
};

// ── 0: Concert Grand Piano (12-voice unison waveguides + 6-mode soundboard) ──

struct PianoEngine {
    static constexpr int kMaxVoices = 12;
    static constexpr int kMaxDelay = 2048;
    struct Voice {
        bool active = false, gate = false;
        int note = 0;
        uint32_t age = 0;
        std::array<float, kMaxDelay> bufA{}, bufB{};
        int idxA = 0, idxB = 0, lenA = 100, lenB = 100;
        double fracA = 0.0, fracB = 0.0;
        double lpA = 0.0, lpB = 0.0;
        double dcXa = 0.0, dcYa = 0.0, dcXb = 0.0, dcYb = 0.0;
        double env = 0.0, panL = 0.5, panR = 0.5, energy = 0.0;
    };
    std::array<Voice, kMaxVoices> voices;
    uint32_t serial = 0;
    // 6 modal soundboard resonances
    static constexpr double kSbFreq[6] = { 98.0, 148.0, 232.0, 345.0, 515.0, 760.0 };
    static constexpr double kSbBw[6]   = { 14.0,  20.0,  28.0,  38.0,  52.0,  75.0 };
    std::array<double, 6> sbY1{}, sbY2{};
    FastRng rng;

    void reset() {
        for (auto &v : voices) { v.active = false; v.gate = false; }
        sbY1.fill(0.0); sbY2.fill(0.0);
    }

    void noteOn(int note, double vel, double detCt, double hard, double lpCoef, double sr) {
        Voice *v = nullptr;
        for (auto &cand : voices) { if (!cand.active) { v = &cand; break; } }
        if (!v) {
            v = &voices[0];
            for (auto &cand : voices) if (cand.age < v->age) v = &cand;
        }
        v->active = true; v->gate = true; v->note = note; v->age = ++serial;
        const double f0 = mtof(note);
        const double f1 = f0 * std::pow(2.0, detCt / 1200.0);
        const double lpDelay = (1.0 - lpCoef) / lpCoef;
        const double dA = clampd(sr / f0 - lpDelay + 1.0, 4.0, kMaxDelay - 4.0);
        const double dB = clampd(sr / f1 - lpDelay + 1.0, 4.0, kMaxDelay - 4.0);
        v->lenA = static_cast<int>(dA); v->fracA = dA - v->lenA;
        v->lenB = static_cast<int>(dB); v->fracB = dB - v->lenB;
        v->idxA = 0; v->idxB = 0;
        v->lpA = v->lpB = 0.0;
        v->dcXa = v->dcYa = v->dcXb = v->dcYb = 0.0;

        const double amp = 0.25 + 0.75 * std::pow(vel, 1.3);
        const double bright = 0.22 + 0.78 * hard * (0.35 + 0.65 * vel);
        const int maxHarm = std::min(24, std::max(1, static_cast<int>((sr * 0.43) / f0)));
        const double beta = 0.142; // 1/7 strike point

        double meanA = 0.0;
        for (int i = 0; i < v->lenA; ++i) {
            const double ph = static_cast<double>(i) / v->lenA;
            double s = 0.0;
            for (int h = 1; h <= maxHarm; ++h) {
                // Felt hammer rolloff + strike-point comb sin(h*pi*beta)
                const double w = std::sin(h * kPi * beta) / std::pow(static_cast<double>(h), 1.18 - 0.38 * bright);
                s += w * std::sin(kTwoPi * h * ph);
            }
            const double imp = (i < 14) ? (rng.next() * 0.15 * bright) : 0.0;
            const double val = (s * 0.56 + imp) * amp;
            v->bufA[(kMaxDelay - v->lenA + i) & (kMaxDelay - 1)] = static_cast<float>(val);
            meanA += val;
        }
        meanA /= v->lenA;
        for (int i = 0; i < v->lenA; ++i)
            v->bufA[(kMaxDelay - v->lenA + i) & (kMaxDelay - 1)] -= static_cast<float>(meanA);

        double meanB = 0.0;
        for (int i = 0; i < v->lenB; ++i) {
            const double ph = static_cast<double>(i) / v->lenB;
            double s = 0.0;
            for (int h = 1; h <= maxHarm; ++h) {
                const double w = std::sin(h * kPi * (beta + 0.008)) / std::pow(static_cast<double>(h), 1.2 - 0.38 * bright);
                s += w * std::sin(kTwoPi * h * ph + 0.35);
            }
            const double val = s * 0.53 * amp;
            v->bufB[(kMaxDelay - v->lenB + i) & (kMaxDelay - 1)] = static_cast<float>(val);
            meanB += val;
        }
        meanB /= v->lenB;
        for (int i = 0; i < v->lenB; ++i)
            v->bufB[(kMaxDelay - v->lenB + i) & (kMaxDelay - 1)] -= static_cast<float>(meanB);

        v->env = 1.0; v->energy = 1.0;
        const double pan = clampd((note - 36.0) / 60.0, 0.15, 0.85);
        v->panL = std::cos(pan * kPi * 0.5);
        v->panR = std::sin(pan * kPi * 0.5);
    }

    void process(float *outL, float *outR, uint32_t frames,
                 const uint8_t *midi, uint32_t midiCount,
                 const double *p, int np, double sr, ConcertRoom &room) {
        const double hard = np > 0 ? p[0] : 0.65;
        const double det = np > 1 ? p[1] : 1.4;
        const double bright = np > 2 ? p[2] : 0.78;
        const double sus = np > 3 ? p[3] : 2.6;
        const double damp = np > 4 ? p[4] : 0.15;
        const double rMix = np > 5 ? p[5] : 0.35;
        const double lvl = np > 6 ? p[6] : 0.55;

        const double invSr = 1.0 / sr;
        const double lpCoef = clampd(0.24 + 0.70 * bright, 0.2, 0.94);
        const double baseDecay = std::exp(-invSr / std::max(0.2, sus));
        const double dampDecay = std::exp(-invSr / std::max(0.015, damp));

        double sbC[6], sbR2[6];
        for (int m = 0; m < 6; ++m) {
            const double r = std::exp(-kPi * kSbBw[m] * invSr);
            sbC[m] = 2.0 * r * std::cos(kTwoPi * kSbFreq[m] * invSr);
            sbR2[m] = r * r;
        }

        uint32_t mi = 0;
        for (uint32_t i = 0; i < frames; ++i) {
            while (mi < midiCount) {
                const uint32_t o = mi * 8;
                const uint32_t off = static_cast<uint32_t>(midi[o]) | (static_cast<uint32_t>(midi[o + 1]) << 8);
                if (off > i) break;
                const uint8_t st = midi[o + 3] & 0xF0;
                const int n = midi[o + 4], vel = midi[o + 5];
                if (st == 0x90 && vel > 0) noteOn(n, vel / 127.0, det, hard, lpCoef, sr);
                else if (st == 0x80 || (st == 0x90 && vel == 0)) {
                    for (auto &v : voices) if (v.active && v.note == n) v.gate = false;
                }
                ++mi;
            }

            double mixL = 0.0, mixR = 0.0, bridge = 0.0;
            for (auto &v : voices) {
                if (!v.active) continue;
                const int rA0 = (v.idxA - v.lenA + kMaxDelay) & (kMaxDelay - 1);
                const int rA1 = (rA0 - 1 + kMaxDelay) & (kMaxDelay - 1);
                const double sA = v.bufA[rA0] + v.fracA * (v.bufA[rA1] - v.bufA[rA0]);

                const int rB0 = (v.idxB - v.lenB + kMaxDelay) & (kMaxDelay - 1);
                const int rB1 = (rB0 - 1 + kMaxDelay) & (kMaxDelay - 1);
                const double sB = v.bufB[rB0] + v.fracB * (v.bufB[rB1] - v.bufB[rB0]);

                const double noteFac = 1.0 - clampd((v.note - 21.0) / 88.0, 0.0, 1.0) * 0.002;
                const double loss = (v.gate ? 0.9992 : 0.965) * noteFac;

                v.lpA += lpCoef * (sA - v.lpA);
                v.lpB += lpCoef * (sB - v.lpB);

                const double dA = v.lpA - v.dcXa + 0.997 * v.dcYa; v.dcXa = v.lpA; v.dcYa = dA;
                const double dB = v.lpB - v.dcXb + 0.997 * v.dcYb; v.dcXb = v.lpB; v.dcYb = dB;

                const double wA = dA * loss, wB = dB * loss;
                v.bufA[v.idxA] = static_cast<float>(wA);
                v.bufB[v.idxB] = static_cast<float>(wB);
                v.idxA = (v.idxA + 1) & (kMaxDelay - 1);
                v.idxB = (v.idxB + 1) & (kMaxDelay - 1);

                v.env *= v.gate ? baseDecay : dampDecay;
                const double out = (wA + wB) * 0.5 * v.env;
                v.energy = v.energy * 0.9985 + std::abs(out) * 0.0015;
                if (v.env < 1e-4 || v.energy < 1e-5) { v.active = false; continue; }

                mixL += out * v.panL;
                mixR += out * v.panR;
                bridge += out;
            }

            double board = 0.0;
            for (int m = 0; m < 6; ++m) {
                const double yn = sbC[m] * sbY1[m] - sbR2[m] * sbY2[m] + bridge * 0.00045;
                sbY2[m] = sbY1[m]; sbY1[m] = yn;
                board += yn;
            }

            double rL = 0.0, rR = 0.0;
            room.tick(mixL * 0.55 + board * 0.25, mixR * 0.55 + board * 0.28, rMix, rL, rR);
            outL[i] = static_cast<float>(std::tanh(rL * lvl));
            outR[i] = static_cast<float>(std::tanh(rR * lvl));
        }
    }
};

// ── 1: Concert Pedal Harp (12-voice, 14-partial stiff-string modal bank) ──

struct HarpEngine {
    static constexpr int kMaxVoices = 12;
    static constexpr int kModes = 14;
    struct Voice {
        bool active = false, gate = false;
        int note = 0;
        uint32_t age = 0;
        std::array<double, kModes> c{}, r2{}, y1{}, y2{};
        double dampScale = 1.0, panL = 0.5, panR = 0.5, energy = 0.0;
    };
    std::array<Voice, kMaxVoices> voices;
    uint32_t serial = 0;
    double sb1 = 0.0, sb2 = 0.0;

    void reset() {
        for (auto &v : voices) { v.active = false; v.gate = false; }
        sb1 = sb2 = 0.0;
    }

    void noteOn(int note, double vel, double beta, double finger, double B, double sr) {
        Voice *v = nullptr;
        for (auto &cand : voices) if (!cand.active) { v = &cand; break; }
        if (!v) {
            v = &voices[0];
            for (auto &cand : voices) if (cand.age < v->age) v = &cand;
        }
        v->active = true; v->gate = true; v->note = note; v->age = ++serial;
        v->dampScale = 1.0;

        const double invSr = 1.0 / sr;
        const double f0 = mtof(note);
        const double oct = (note - 60.0) / 12.0;
        const double baseTau = clampd(2.8 * std::pow(0.68, oct), 0.35, 5.5);

        for (int m = 0; m < kModes; ++m) {
            const int n = m + 1;
            const double stretch = std::sqrt((1.0 + B * n * n) / (1.0 + B));
            const double fn = f0 * n * stretch;
            if (fn >= sr * 0.44) {
                v->c[m] = v->r2[m] = v->y1[m] = v->y2[m] = 0.0;
                continue;
            }
            const double tau = baseTau / (1.0 + 0.28 * (n - 1) * (n - 1));
            const double r = std::exp(-invSr / tau);
            const double w = kTwoPi * fn * invSr;
            v->c[m] = 2.0 * r * std::cos(w);
            v->r2[m] = r * r;

            const double pluckShape = std::sin(n * kPi * beta) / n;
            const double fingerRoll = 1.0 / (1.0 + std::pow(n / (2.5 + 5.5 * finger * (0.4 + 0.6 * vel)), 2.0));
            const double amp = pluckShape * fingerRoll * (0.35 + 0.65 * vel) * 0.25;
            v->y1[m] = amp * std::sin(w);
            v->y2[m] = 0.0;
        }
        v->energy = 1.0;
        const double pan = clampd((note - 36.0) / 60.0, 0.15, 0.85);
        v->panL = std::cos(pan * kPi * 0.5);
        v->panR = std::sin(pan * kPi * 0.5);
    }

    void process(float *outL, float *outR, uint32_t frames,
                 const uint8_t *midi, uint32_t midiCount,
                 const double *p, int np, double sr, ConcertRoom &room) {
        const double beta = np > 0 ? p[0] : 0.24;
        const double finger = np > 1 ? p[1] : 0.85;
        const double B = np > 2 ? p[2] : 0.00018;
        const double damp = np > 3 ? p[3] : 0.15;
        const double warm = np > 4 ? p[4] : 0.35;
        const double rMix = np > 5 ? p[5] : 0.38;
        const double lvl = np > 6 ? p[6] : 0.48;

        const double invSr = 1.0 / sr;
        const double dampMul = std::exp(-invSr * (damp * 18.0));
        const double srR = std::exp(-kPi * 65.0 * invSr);
        const double srC = 2.0 * srR * std::cos(kTwoPi * 260.0 * invSr);
        const double srR2 = srR * srR;

        uint32_t mi = 0;
        for (uint32_t i = 0; i < frames; ++i) {
            while (mi < midiCount) {
                const uint32_t o = mi * 8;
                const uint32_t off = static_cast<uint32_t>(midi[o]) | (static_cast<uint32_t>(midi[o + 1]) << 8);
                if (off > i) break;
                const uint8_t st = midi[o + 3] & 0xF0;
                const int n = midi[o + 4], vel = midi[o + 5];
                if (st == 0x90 && vel > 0) noteOn(n, vel / 127.0, beta, finger, B, sr);
                else if (st == 0x80 || (st == 0x90 && vel == 0)) {
                    for (auto &v : voices) if (v.active && v.note == n) v.gate = false;
                }
                ++mi;
            }

            double mixL = 0.0, mixR = 0.0, sum = 0.0;
            for (auto &v : voices) {
                if (!v.active) continue;
                if (!v.gate && damp > 0.01) v.dampScale *= dampMul;
                double s = 0.0;
                for (int m = 0; m < kModes; ++m) {
                    const double yn = v.c[m] * v.y1[m] - v.r2[m] * v.y2[m];
                    v.y2[m] = v.y1[m]; v.y1[m] = yn;
                    s += yn;
                }
                const double out = s * v.dampScale;
                v.energy = v.energy * 0.9985 + std::abs(out) * 0.0015;
                if (v.energy < 1e-5 || v.dampScale < 1e-4) { v.active = false; continue; }
                mixL += out * v.panL;
                mixR += out * v.panR;
                sum += out;
            }

            const double board = srC * sb1 - srR2 * sb2 + sum * 0.0022;
            sb2 = sb1; sb1 = board;

            double rL = 0.0, rR = 0.0;
            room.tick(mixL * 0.55 + board * warm * 0.92, mixR * 0.55 + board * warm * 1.08, rMix, rL, rR);
            outL[i] = static_cast<float>(std::tanh(rL * lvl));
            outR[i] = static_cast<float>(std::tanh(rR * lvl));
        }
    }
};

// ── 2: Orchestral Glockenspiel (12-voice exact GLOCK_VOICE modal bars) ──

struct GlockEngine {
    static constexpr int kMaxVoices = 12;
    static constexpr int kModes = 6;
    static constexpr double kRatio[kModes]    = { 1.0, 3.1111, 3.8311, 6.2469, 8.0338, 14.0426 };
    static constexpr double kRatioOct[kModes] = { 0.0, 0.0849, 0.2418, 0.1920, 0.5590,  0.1815 };
    static constexpr double kLvlDb[kModes]    = { 0.0, -14.92, -33.43,  -4.01, -20.85,  -28.35 };
    static constexpr double kLvlOct[kModes]   = { 1.94, -2.51,   1.34, -18.27, -11.84,    4.74 };
    static constexpr double kLvlBrass[kModes] = { 0.0,   3.50,    0.0,   7.37,    0.0,   12.00 };
    static constexpr double kDecDb[kModes]    = { 4.83, 92.43,  13.89, 218.28,  44.52,   59.96 };
    static constexpr double kDecOct[kModes]   = { 1.292, 1.117, 4.113,  0.401,  1.172,   1.727 };

    struct Voice {
        bool active = false, gate = false;
        int note = 0;
        uint32_t age = 0;
        std::array<double, kModes> c{}, r2{}, y1{}, y2{};
        double kC = 0.0, kR2 = 0.0, kY1 = 0.0, kY2 = 0.0;
        double dampScale = 1.0, panL = 0.5, panR = 0.5, energy = 0.0;
    };
    std::array<Voice, kMaxVoices> voices;
    uint32_t serial = 0;

    void reset() { for (auto &v : voices) { v.active = false; v.gate = false; } }

    void noteOn(int note, double vel, double mal, double shim, double ringScale, double sr) {
        Voice *v = nullptr;
        for (auto &cand : voices) if (!cand.active) { v = &cand; break; }
        if (!v) {
            v = &voices[0];
            for (auto &cand : voices) if (cand.age < v->age) v = &cand;
        }
        v->active = true; v->gate = true; v->note = note; v->age = ++serial;
        v->dampScale = 1.0;

        const double p = clampd(static_cast<double>(note) + 12.0, 36.0, 114.0);
        const double f0 = mtof(p);
        const double oct = clampd((p - 84.0) / 12.0, -2.0, 2.0);
        const double invSr = 1.0 / sr;
        const double brass = (mal - 0.5) * 2.0;
        const double dynGain = 0.2 + 0.8 * vel * vel;

        for (int m = 0; m < kModes; ++m) {
            const double fn = f0 * kRatio[m] * std::pow(2.0, -kRatioOct[m] * oct);
            if (fn >= sr * 0.46) {
                v->c[m] = v->r2[m] = v->y1[m] = v->y2[m] = 0.0;
                continue;
            }
            const double decDb = (kDecDb[m] * std::pow(kDecOct[m], oct)) / std::max(0.25, ringScale);
            const double tau = 8.6858896 / std::max(1.0, decDb);
            const double r = std::exp(-invSr / tau);
            const double w = kTwoPi * fn * invSr;
            v->c[m] = 2.0 * r * std::cos(w);
            v->r2[m] = r * r;

            double db = kLvlDb[m] + kLvlOct[m] * oct + kLvlBrass[m] * brass;
            if (m > 0 && db > 6.0) db = 6.0;
            const double amp = dbToLin(db) * (m == 0 ? 1.0 : shim) * dynGain * 0.28;
            v->y1[m] = amp * std::sin(w);
            v->y2[m] = 0.0;
        }

        const double kr = std::exp(-invSr / 0.004);
        const double kw = kTwoPi * 3200.0 * invSr;
        v->kC = 2.0 * kr * std::cos(kw);
        v->kR2 = kr * kr;
        v->kY1 = 0.14 * (0.3 + 0.7 * mal) * dynGain * std::sin(kw);
        v->kY2 = 0.0;

        v->energy = 1.0;
        const double pan = clampd((p - 60.0) / 48.0, 0.15, 0.85);
        v->panL = std::cos(pan * kPi * 0.5);
        v->panR = std::sin(pan * kPi * 0.5);
    }

    void process(float *outL, float *outR, uint32_t frames,
                 const uint8_t *midi, uint32_t midiCount,
                 const double *p, int np, double sr, ConcertRoom &room) {
        const double mal = np > 0 ? p[0] : 0.55;
        const double dmp = np > 1 ? p[1] : 0.08;
        const double shim = np > 2 ? p[2] : 1.0;
        const double rng = np > 3 ? p[3] : 1.0;
        const double rMix = np > 4 ? p[4] : 0.36;
        const double lvl = np > 5 ? p[5] : 0.46;

        const double invSr = 1.0 / sr;
        const double dampMul = std::exp(-invSr * (dmp * 28.0));

        uint32_t mi = 0;
        for (uint32_t i = 0; i < frames; ++i) {
            while (mi < midiCount) {
                const uint32_t o = mi * 8;
                const uint32_t off = static_cast<uint32_t>(midi[o]) | (static_cast<uint32_t>(midi[o + 1]) << 8);
                if (off > i) break;
                const uint8_t st = midi[o + 3] & 0xF0;
                const int n = midi[o + 4], vel = midi[o + 5];
                if (st == 0x90 && vel > 0) noteOn(n, vel / 127.0, mal, shim, rng, sr);
                else if (st == 0x80 || (st == 0x90 && vel == 0)) {
                    for (auto &v : voices) if (v.active && v.note == n) v.gate = false;
                }
                ++mi;
            }

            double mixL = 0.0, mixR = 0.0;
            for (auto &v : voices) {
                if (!v.active) continue;
                if (!v.gate && dmp > 0.01) v.dampScale *= dampMul;
                double s = 0.0;
                for (int m = 0; m < kModes; ++m) {
                    const double yn = v.c[m] * v.y1[m] - v.r2[m] * v.y2[m];
                    v.y2[m] = v.y1[m]; v.y1[m] = yn;
                    s += yn;
                }
                const double kn = v.kC * v.kY1 - v.kR2 * v.kY2;
                v.kY2 = v.kY1; v.kY1 = kn;
                s += kn;
                const double out = s * v.dampScale;
                v.energy = v.energy * 0.9985 + std::abs(out) * 0.0015;
                if (v.energy < 1e-5 || v.dampScale < 1e-4) { v.active = false; continue; }
                mixL += out * v.panL;
                mixR += out * v.panR;
            }

            double rL = 0.0, rR = 0.0;
            room.tick(mixL, mixR, rMix, rL, rR);
            outL[i] = static_cast<float>(std::tanh(rL * lvl));
            outR[i] = static_cast<float>(std::tanh(rR * lvl));
        }
    }
};

// ── 3: Orchestral Timpani (6-drum, 8 air-loaded Bessel membrane modes) ──

struct TimpaniEngine {
    static constexpr int kMaxDrums = 6;
    static constexpr int kModes = 8;
    // (0,1) kettle thump, (1,1)..(5,1) principal & overtones, (1,2), (2,2)
    static constexpr double kRatio[kModes] = { 0.84, 1.00, 1.47, 1.94, 2.42, 2.90, 2.29, 2.68 };
    static constexpr double kTau[kModes]   = { 0.20, 2.50, 1.70, 1.15, 0.74, 0.45, 0.38, 0.28 };
    static constexpr double kWt[kModes]    = { 0.36, 1.00, 0.56, 0.34, 0.20, 0.12, 0.10, 0.08 };

    struct Drum {
        bool active = false, gate = false;
        int note = 0;
        uint32_t age = 0;
        double freq = 98.0, glide = 0.0, thump = 0.0, dampScale = 1.0;
        std::array<double, kModes> ph{}, amp{}, dec{};
        double panL = 0.5, panR = 0.5;
    };
    std::array<Drum, kMaxDrums> drums;
    uint32_t serial = 0;
    FastRng rng;

    void reset() { for (auto &d : drums) { d.active = false; d.gate = false; } }

    void noteOn(int note, double vel, double mal, double stSpot, double glideAmt, double decScale, double sr) {
        const double p = clampd(static_cast<double>(note), 24.0, 84.0);
        const double f0 = mtof(p);
        Drum *d = nullptr;
        for (auto &cand : drums) if (cand.active && cand.note == note) { d = &cand; break; }
        if (!d) for (auto &cand : drums) if (!cand.active) { d = &cand; break; }
        if (!d) {
            d = &drums[0];
            for (auto &cand : drums) if (cand.age < d->age) d = &cand;
        }
        d->active = true; d->gate = true; d->note = note; d->age = ++serial;
        d->freq = f0; d->dampScale = 1.0;
        d->glide = 0.012 * glideAmt * vel * vel;
        d->thump = (0.2 + 0.8 * vel) * mal * 0.22;

        const double invSr = 1.0 / sr;
        const double dyn = 0.22 + 0.78 * std::pow(vel, 0.85);
        for (int m = 0; m < kModes; ++m) {
            const double radial = (m == 0)
                ? std::max(0.08, 1.0 - stSpot * 1.15)
                : std::sin(std::min(1.0, stSpot * 1.25) * kPi * 0.85);
            const double bright = std::pow(mal, m * 0.36) * (0.5 + 0.5 * vel);
            d->amp[m] = kWt[m] * radial * bright * dyn * 0.36;
            d->dec[m] = std::exp(-invSr / (kTau[m] * decScale));
        }
        const double pan = clampd((p - 36.0) / 36.0, 0.15, 0.85);
        d->panL = std::cos(pan * kPi * 0.5);
        d->panR = std::sin(pan * kPi * 0.5);
    }

    void process(float *outL, float *outR, uint32_t frames,
                 const uint8_t *midi, uint32_t midiCount,
                 const double *p, int np, double sr, ConcertRoom &room) {
        const double mal = np > 0 ? p[0] : 0.85;
        const double stSpot = np > 1 ? p[1] : 0.63;
        const double glAmt = np > 2 ? p[2] : 0.8;
        const double dmp = np > 3 ? p[3] : 0.12;
        const double decScale = np > 4 ? p[4] : 1.0;
        const double rMix = np > 5 ? p[5] : 0.4;
        const double lvl = np > 6 ? p[6] : 0.52;

        const double invSr = 1.0 / sr;
        const double glideDec = std::exp(-invSr / 0.045);
        const double thumpDec = std::exp(-invSr / 0.012);
        const double dampMul = std::exp(-invSr * (dmp * 18.0));

        uint32_t mi = 0;
        for (uint32_t i = 0; i < frames; ++i) {
            while (mi < midiCount) {
                const uint32_t o = mi * 8;
                const uint32_t off = static_cast<uint32_t>(midi[o]) | (static_cast<uint32_t>(midi[o + 1]) << 8);
                if (off > i) break;
                const uint8_t st = midi[o + 3] & 0xF0;
                const int n = midi[o + 4], vel = midi[o + 5];
                if (st == 0x90 && vel > 0) noteOn(n, vel / 127.0, mal, stSpot, glAmt, decScale, sr);
                else if (st == 0x80 || (st == 0x90 && vel == 0)) {
                    for (auto &d : drums) if (d.active && d.note == n) d.gate = false;
                }
                ++mi;
            }

            double mixL = 0.0, mixR = 0.0;
            for (auto &d : drums) {
                if (!d.active) continue;
                if (!d.gate && dmp > 0.01) d.dampScale *= dampMul;
                const double fNow = d.freq * (1.0 + d.glide);
                d.glide *= glideDec;
                double s = 0.0, maxA = 0.0;
                for (int m = 0; m < kModes; ++m) {
                    const double a = d.amp[m];
                    if (a > 1e-5) {
                        d.ph[m] += fNow * kRatio[m] * invSr;
                        if (d.ph[m] >= 1.0) d.ph[m] -= 1.0;
                        s += std::sin(d.ph[m] * kTwoPi) * a;
                        d.amp[m] = a * d.dec[m];
                        if (a > maxA) maxA = a;
                    }
                }
                if (d.thump > 1e-4) {
                    s += rng.next() * d.thump;
                    d.thump *= thumpDec;
                }
                const double out = s * d.dampScale;
                if (maxA < 1e-4 || d.dampScale < 1e-4) { d.active = false; continue; }
                mixL += out * d.panL;
                mixR += out * d.panR;
            }

            double rL = 0.0, rR = 0.0;
            room.tick(mixL, mixR, rMix, rL, rR);
            outL[i] = static_cast<float>(std::tanh(rL * lvl));
            outR[i] = static_cast<float>(std::tanh(rR * lvl));
        }
    }
};

// ── 4: Bowed Violin & Cello (6-voice stick-slip waveguide + modal body) ──

struct BowedEngine {
    static constexpr int kMaxVoices = 6;
    static constexpr int kMaxDelay = 1024;
    struct Voice {
        bool active = false, gate = false;
        int note = 0;
        uint32_t age = 0;
        double vel = 0.0, freq = 440.0;
        std::array<float, kMaxDelay> nutBuf{}, brgBuf{};
        int nutIdx = 0, brgIdx = 0;
        double lpState = 0.0, dcX = 0.0, dcY = 0.0;
        double bowEnv = 0.0, vibPh = 0.0, noteAge = 0.0;
        double panL = 0.5, panR = 0.5;
    };
    std::array<Voice, kMaxVoices> voices;
    uint32_t serial = 0;
    // 4 signature body modes: A0, CBR, B1-, B1+
    std::array<double, 4> mY1{}, mY2{};
    FastRng rng;

    void reset() {
        for (auto &v : voices) { v.active = false; v.gate = false; v.nutBuf.fill(0.0f); v.brgBuf.fill(0.0f); }
        mY1.fill(0.0); mY2.fill(0.0);
    }

    void noteOn(int note, double vel) {
        Voice *v = nullptr;
        for (auto &cand : voices) if (cand.active && cand.note == note) { v = &cand; break; }
        if (!v) for (auto &cand : voices) if (!cand.active) { v = &cand; break; }
        if (!v) {
            v = &voices[0];
            for (auto &cand : voices) if (cand.age < v->age) v = &cand;
        }
        v->active = true; v->gate = true; v->note = note; v->age = ++serial;
        v->vel = vel; v->freq = mtof(note); v->noteAge = 0.0;
        v->vibPh = std::fmod(serial * 0.23, 1.0);
        const double pan = clampd((note - 43.0) / 42.0, 0.2, 0.8);
        v->panL = std::cos(pan * kPi * 0.5);
        v->panR = std::sin(pan * kPi * 0.5);
    }

    void process(float *outL, float *outR, uint32_t frames,
                 const uint8_t *midi, uint32_t midiCount,
                 const double *p, int np, double sr, ConcertRoom &room) {
        const bool isCello = (np > 0 ? p[0] : 0.0) >= 0.5;
        const double beta = np > 1 ? p[1] : 0.12;
        const double force = np > 2 ? p[2] : 0.58;
        const double vibCents = np > 3 ? p[3] : 12.0;
        const double vibRate = np > 4 ? p[4] : 5.4;
        const double atk = np > 5 ? p[5] : 0.08;
        const double rel = np > 6 ? p[6] : 0.22;
        const double rMix = np > 7 ? p[7] : 0.38;
        const double lvl = np > 8 ? p[8] : 0.44;

        const double invSr = 1.0 / sr;
        const double vibInc = vibRate * invSr;
        const double atkC = 1.0 - std::exp(-invSr / std::max(0.01, atk));
        const double relC = std::exp(-invSr / std::max(0.02, rel));

        const double bFreqs[4] = {
            isCello ? 102.0 : 275.0,
            isCello ? 142.0 : 395.0,
            isCello ? 178.0 : 460.0,
            isCello ? 218.0 : 535.0
        };
        double bC[4], bR2[4];
        for (int m = 0; m < 4; ++m) {
            const double r = std::exp(-kPi * (bFreqs[m] * 0.13) * invSr);
            bC[m] = 2.0 * r * std::cos(kTwoPi * bFreqs[m] * invSr);
            bR2[m] = r * r;
        }

        constexpr double muD = 0.25, muS = 0.82, v0 = 0.12;
        uint32_t mi = 0;
        for (uint32_t i = 0; i < frames; ++i) {
            while (mi < midiCount) {
                const uint32_t o = mi * 8;
                const uint32_t off = static_cast<uint32_t>(midi[o]) | (static_cast<uint32_t>(midi[o + 1]) << 8);
                if (off > i) break;
                const uint8_t st = midi[o + 3] & 0xF0;
                const int n = midi[o + 4], vel = midi[o + 5];
                if (st == 0x90 && vel > 0) noteOn(n, vel / 127.0);
                else if (st == 0x80 || (st == 0x90 && vel == 0)) {
                    for (auto &v : voices) if (v.active && v.note == n) v.gate = false;
                }
                ++mi;
            }

            double brgSumL = 0.0, brgSumR = 0.0, brgTotal = 0.0;
            for (auto &v : voices) {
                if (!v.active) continue;
                if (v.gate) { v.bowEnv += (1.0 - v.bowEnv) * atkC; v.noteAge += invSr; }
                else {
                    v.bowEnv *= relC;
                    if (v.bowEnv < 1e-4) { v.active = false; continue; }
                }
                v.vibPh += vibInc; if (v.vibPh >= 1.0) v.vibPh -= 1.0;
                const double vibOn = clampd((v.noteAge - 0.2) / 0.35, 0.0, 1.0);
                const double fMod = v.freq * std::pow(2.0, (std::sin(v.vibPh * kTwoPi) * vibCents * vibOn) / 1200.0);

                const double totalDelay = clampd(sr / std::max(52.0, fMod) - 1.38, 8.0, kMaxDelay - 8.0);
                const double dBridge = std::max(2.0, totalDelay * beta);
                const double dNut = std::max(2.0, totalDelay - dBridge);

                const int nI = static_cast<int>(dNut); const double nF = dNut - nI;
                const int bI = static_cast<int>(dBridge); const double bF = dBridge - bI;

                const int nr0 = (v.nutIdx - nI + kMaxDelay) & (kMaxDelay - 1);
                const int nr1 = (nr0 - 1 + kMaxDelay) & (kMaxDelay - 1);
                const double vNut = -(v.nutBuf[nr0] + nF * (v.nutBuf[nr1] - v.nutBuf[nr0]));

                const int br0 = (v.brgIdx - bI + kMaxDelay) & (kMaxDelay - 1);
                const int br1 = (br0 - 1 + kMaxDelay) & (kMaxDelay - 1);
                const double vBrgRaw = -(v.brgBuf[br0] + bF * (v.brgBuf[br1] - v.brgBuf[br0]));

                v.lpState += 0.42 * (vBrgRaw - v.lpState);
                const double vBrg = v.lpState * 0.992;

                const double vBow = v.bowEnv * (0.28 + 0.52 * v.vel);
                const double dv = vBow - (vNut + vBrg);
                const double mu = muD + (muS - muD) * v0 / (v0 + std::abs(dv));
                const double bowDrive = std::tanh(dv * (1.8 + 4.2 * force * v.bowEnv)) * mu * force * v.bowEnv * 0.55;
                const double rosin = rng.next() * 0.008 * v.bowEnv;

                v.nutBuf[v.nutIdx] = static_cast<float>(clampd(vBrg + bowDrive + rosin, -2.5, 2.5));
                v.brgBuf[v.brgIdx] = static_cast<float>(clampd(vNut + bowDrive, -2.5, 2.5));
                v.nutIdx = (v.nutIdx + 1) & (kMaxDelay - 1);
                v.brgIdx = (v.brgIdx + 1) & (kMaxDelay - 1);

                const double bf = vBrg - v.dcX + 0.995 * v.dcY;
                v.dcX = vBrg; v.dcY = bf;
                const double out = bf * v.bowEnv;
                brgSumL += out * v.panL;
                brgSumR += out * v.panR;
                brgTotal += out;
            }

            double bodyL = 0.0, bodyR = 0.0;
            static constexpr double bGainL[4] = { 0.52, 0.35, 0.45, 0.35 };
            static constexpr double bGainR[4] = { 0.46, 0.40, 0.40, 0.45 };
            for (int m = 0; m < 4; ++m) {
                const double yn = bC[m] * mY1[m] - bR2[m] * mY2[m] + brgTotal * 0.0032;
                mY2[m] = mY1[m]; mY1[m] = yn;
                bodyL += yn * bGainL[m];
                bodyR += yn * bGainR[m];
            }

            double rL = 0.0, rR = 0.0;
            room.tick(brgSumL * 0.32 + bodyL, brgSumR * 0.32 + bodyR, rMix, rL, rR);
            outL[i] = static_cast<float>(std::tanh(rL * lvl));
            outR[i] = static_cast<float>(std::tanh(rR * lvl));
        }
    }
};

// ── 5: Concert Flute (6-voice air-jet waveguide bore) ─────────────────

struct FluteEngine {
    static constexpr int kMaxVoices = 6;
    static constexpr int kMaxDelay = 1024;
    struct Voice {
        bool active = false, gate = false;
        int note = 0;
        uint32_t age = 0;
        double vel = 0.0, freq = 523.25;
        std::array<float, kMaxDelay> boreBuf{}, jetBuf{};
        int boreIdx = 0, jetIdx = 0;
        double lpBore = 0.0, dcX = 0.0, dcY = 0.0;
        double breathEnv = 0.0, vibPh = 0.0, noteAge = 0.0;
        double panL = 0.5, panR = 0.5;
    };
    std::array<Voice, kMaxVoices> voices;
    uint32_t serial = 0;
    FastRng rng;

    void reset() {
        for (auto &v : voices) { v.active = false; v.gate = false; v.boreBuf.fill(0.0f); v.jetBuf.fill(0.0f); }
    }

    void noteOn(int note, double vel) {
        Voice *v = nullptr;
        for (auto &cand : voices) if (cand.active && cand.note == note) { v = &cand; break; }
        if (!v) for (auto &cand : voices) if (!cand.active) { v = &cand; break; }
        if (!v) {
            v = &voices[0];
            for (auto &cand : voices) if (cand.age < v->age) v = &cand;
        }
        v->active = true; v->gate = true; v->note = note; v->age = ++serial;
        v->vel = vel;
        const double p = clampd(static_cast<double>(note), 36.0, 108.0);
        v->freq = mtof(p);
        v->noteAge = 0.0;
        v->vibPh = std::fmod(serial * 0.31, 1.0);
        const double pan = clampd((p - 60.0) / 36.0, 0.2, 0.8);
        v->panL = std::cos(pan * kPi * 0.5);
        v->panR = std::sin(pan * kPi * 0.5);
    }

    void process(float *outL, float *outR, uint32_t frames,
                 const uint8_t *midi, uint32_t midiCount,
                 const double *p, int np, double sr, ConcertRoom &room) {
        const double brScale = np > 0 ? p[0] : 0.95;
        const double emb = np > 1 ? p[1] : 1.0;
        const double nAmt = np > 2 ? p[2] : 0.06;
        const double vDepth = np > 3 ? p[3] : 0.05;
        const double vRate = np > 4 ? p[4] : 4.9;
        const double rMix = np > 5 ? p[5] : 0.38;
        const double lvl = np > 6 ? p[6] : 0.42;

        const double invSr = 1.0 / sr;
        const double vInc = vRate * invSr;
        const double atkC = 1.0 - std::exp(-invSr / 0.032);
        const double relC = std::exp(-invSr / 0.055);

        uint32_t mi = 0;
        for (uint32_t i = 0; i < frames; ++i) {
            while (mi < midiCount) {
                const uint32_t o = mi * 8;
                const uint32_t off = static_cast<uint32_t>(midi[o]) | (static_cast<uint32_t>(midi[o + 1]) << 8);
                if (off > i) break;
                const uint8_t st = midi[o + 3] & 0xF0;
                const int n = midi[o + 4], vel = midi[o + 5];
                if (st == 0x90 && vel > 0) noteOn(n, vel / 127.0);
                else if (st == 0x80 || (st == 0x90 && vel == 0)) {
                    for (auto &v : voices) if (v.active && v.note == n) v.gate = false;
                }
                ++mi;
            }

            double mixL = 0.0, mixR = 0.0;
            for (auto &v : voices) {
                if (!v.active) continue;
                if (v.gate) { v.breathEnv += (1.0 - v.breathEnv) * atkC; v.noteAge += invSr; }
                else {
                    v.breathEnv *= relC;
                    if (v.breathEnv < 1e-4) { v.active = false; continue; }
                }
                v.vibPh += vInc; if (v.vibPh >= 1.0) v.vibPh -= 1.0;
                const double vibOn = clampd((v.noteAge - 0.25) / 0.45, 0.0, 1.0);
                const double vib = std::sin(v.vibPh * kTwoPi) * vDepth * vibOn;

                const double dBore = clampd(sr / std::max(120.0, v.freq) - 1.08, 6.0, kMaxDelay - 6.0);
                const int bI = static_cast<int>(dBore); const double bF = dBore - bI;
                const int br0 = (v.boreIdx - bI + kMaxDelay) & (kMaxDelay - 1);
                const int br1 = (br0 - 1 + kMaxDelay) & (kMaxDelay - 1);
                const double boreOut = v.boreBuf[br0] + bF * (v.boreBuf[br1] - v.boreBuf[br0]);

                v.lpBore += 0.48 * (boreOut - v.lpBore);
                const double reflected = v.lpBore * 0.96;

                const double dJet = clampd(dBore * 0.5 * emb, 2.0, kMaxDelay - 6.0);
                const int jI = static_cast<int>(dJet); const double jF = dJet - jI;
                const int jr0 = (v.jetIdx - jI + kMaxDelay) & (kMaxDelay - 1);
                const int jr1 = (jr0 - 1 + kMaxDelay) & (kMaxDelay - 1);
                const double jetDelayed = v.jetBuf[jr0] + jF * (v.jetBuf[jr1] - v.jetBuf[jr0]);

                const double pBreath = v.breathEnv * brScale * (0.68 + 0.32 * v.vel) * (1.0 + vib);
                const double turb = rng.next() * nAmt * pBreath;

                v.jetBuf[v.jetIdx] = static_cast<float>(clampd(pBreath + turb - reflected * 0.55, -2.5, 2.5));
                v.jetIdx = (v.jetIdx + 1) & (kMaxDelay - 1);

                const double jd = clampd(jetDelayed, -1.5, 1.5);
                const double jetFlow = jd - jd * jd * jd;
                v.boreBuf[v.boreIdx] = static_cast<float>(clampd(0.92 * reflected + 0.55 * jetFlow, -2.2, 2.2));
                v.boreIdx = (v.boreIdx + 1) & (kMaxDelay - 1);

                const double rad = boreOut - v.dcX + 0.985 * v.dcY;
                v.dcX = boreOut; v.dcY = rad;
                const double s = (rad * 0.65 + turb * 0.2) * v.breathEnv;
                mixL += s * v.panL;
                mixR += s * v.panR;
            }

            double rL = 0.0, rR = 0.0;
            room.tick(mixL, mixR, rMix, rL, rR);
            outL[i] = static_cast<float>(std::tanh(rL * lvl));
            outR[i] = static_cast<float>(std::tanh(rR * lvl));
        }
    }
};

// ── 6: Bb Clarinet (6-voice single-reed + quarter-wave cylindrical bore) ──

struct ClarinetEngine {
    static constexpr int kMaxVoices = 6;
    static constexpr int kMaxDelay = 1024;
    struct Voice {
        bool active = false, gate = false;
        int note = 0;
        uint32_t age = 0;
        double vel = 0.0, freq = 261.63;
        std::array<float, kMaxDelay> boreBuf{};
        int boreIdx = 0;
        double lpRef = 0.0, radPrev = 0.0, dcX = 0.0, dcY = 0.0;
        double breathEnv = 0.0, vibPh = 0.0;
        double panL = 0.5, panR = 0.5;
    };
    std::array<Voice, kMaxVoices> voices;
    uint32_t serial = 0;
    FastRng rng;

    void reset() {
        for (auto &v : voices) { v.active = false; v.gate = false; v.boreBuf.fill(0.0f); }
    }

    void noteOn(int note, double vel) {
        Voice *v = nullptr;
        for (auto &cand : voices) if (cand.active && cand.note == note) { v = &cand; break; }
        if (!v) for (auto &cand : voices) if (!cand.active) { v = &cand; break; }
        if (!v) {
            v = &voices[0];
            for (auto &cand : voices) if (cand.age < v->age) v = &cand;
        }
        v->active = true; v->gate = true; v->note = note; v->age = ++serial;
        v->vel = vel; v->freq = mtof(note);
        v->vibPh = std::fmod(serial * 0.27, 1.0);
        const double pan = clampd((note - 48.0) / 40.0, 0.2, 0.8);
        v->panL = std::cos(pan * kPi * 0.5);
        v->panR = std::sin(pan * kPi * 0.5);
    }

    void process(float *outL, float *outR, uint32_t frames,
                 const uint8_t *midi, uint32_t midiCount,
                 const double *p, int np, double sr, ConcertRoom &room) {
        const double brParam = np > 0 ? p[0] : 0.78;
        const double zeta = np > 1 ? p[1] : 0.42;
        const double toneCut = np > 2 ? p[2] : 1550.0;
        const double nAmt = np > 3 ? p[3] : 0.025;
        const double vDepth = np > 4 ? p[4] : 0.015;
        const double rMix = np > 5 ? p[5] : 0.35;
        const double lvl = np > 6 ? p[6] : 0.45;

        const double invSr = 1.0 / sr;
        const double lpCoef = clampd(1.0 - std::exp(-kTwoPi * toneCut * invSr), 0.05, 0.85);
        const double lpDelay = (1.0 - lpCoef) / lpCoef;
        const double atkC = 1.0 - std::exp(-invSr / 0.024);
        const double relC = std::exp(-invSr / 0.042);

        uint32_t mi = 0;
        for (uint32_t i = 0; i < frames; ++i) {
            while (mi < midiCount) {
                const uint32_t o = mi * 8;
                const uint32_t off = static_cast<uint32_t>(midi[o]) | (static_cast<uint32_t>(midi[o + 1]) << 8);
                if (off > i) break;
                const uint8_t st = midi[o + 3] & 0xF0;
                const int n = midi[o + 4], vel = midi[o + 5];
                if (st == 0x90 && vel > 0) noteOn(n, vel / 127.0);
                else if (st == 0x80 || (st == 0x90 && vel == 0)) {
                    for (auto &v : voices) if (v.active && v.note == n) v.gate = false;
                }
                ++mi;
            }

            double mixL = 0.0, mixR = 0.0;
            for (auto &v : voices) {
                if (!v.active) continue;
                if (v.gate) v.breathEnv += (1.0 - v.breathEnv) * atkC;
                else {
                    v.breathEnv *= relC;
                    if (v.breathEnv < 1e-4) { v.active = false; continue; }
                }
                v.vibPh += 5.0 * invSr; if (v.vibPh >= 1.0) v.vibPh -= 1.0;

                const double dBore = clampd(sr / (2.0 * std::max(80.0, v.freq)) - lpDelay + 0.45, 4.0, kMaxDelay - 6.0);
                const int bI = static_cast<int>(dBore); const double bF = dBore - bI;
                const int br0 = (v.boreIdx - bI + kMaxDelay) & (kMaxDelay - 1);
                const int br1 = (br0 - 1 + kMaxDelay) & (kMaxDelay - 1);
                const double boreInc = v.boreBuf[br0] + bF * (v.boreBuf[br1] - v.boreBuf[br0]);

                v.lpRef += lpCoef * (boreInc - v.lpRef);
                const double a = -0.94 * v.lpRef;

                const double pm = v.breathEnv * brParam * (0.58 + 0.42 * v.vel) * (1.0 + std::sin(v.vibPh * kTwoPi) * vDepth);
                const double turb = rng.next() * nAmt * pm;
                const double delta = pm + turb - 2.0 * a;
                double u = 0.0;
                if (delta < 1.0) {
                    const double x = 1.0 - delta;
                    u = zeta * x * std::sqrt(std::abs(delta)) * (delta >= 0.0 ? 1.0 : -1.0);
                }
                const double pMouth = clampd(2.0 * a + u, -2.0, 2.0);
                v.boreBuf[v.boreIdx] = static_cast<float>(pMouth - a);
                v.boreIdx = (v.boreIdx + 1) & (kMaxDelay - 1);

                const double radRaw = boreInc - v.lpRef * 0.94;
                const double radDiff = radRaw - v.radPrev;
                v.radPrev = radRaw;
                const double sig = radDiff * 2.2 + v.lpRef * 0.45;
                const double clean = sig - v.dcX + 0.992 * v.dcY;
                v.dcX = sig; v.dcY = clean;

                mixL += clean * v.panL;
                mixR += clean * v.panR;
            }

            double rL = 0.0, rR = 0.0;
            room.tick(mixL, mixR, rMix, rL, rR);
            outL[i] = static_cast<float>(std::tanh(rL * lvl));
            outR[i] = static_cast<float>(std::tanh(rR * lvl));
        }
    }
};

// ── 7: Orchestral Brass (6-voice Trumpet / French Horn / Trombone) ────

struct BrassEngine {
    static constexpr int kMaxVoices = 6;
    struct Voice {
        bool active = false, gate = false;
        int note = 0;
        uint32_t age = 0;
        double vel = 0.0, freq = 349.23;
        double ph = 0.0, env = 0.0, brEnv = 0.0, vibPh = 0.0, noteAge = 0.0;
        double lp1 = 0.0, lp2 = 0.0, bp1 = 0.0, bp2 = 0.0;
        double panL = 0.5, panR = 0.5;
    };
    std::array<Voice, kMaxVoices> voices;
    uint32_t serial = 0;
    FastRng rng;

    void reset() { for (auto &v : voices) { v.active = false; v.gate = false; } }

    void noteOn(int note, double vel) {
        Voice *v = nullptr;
        for (auto &cand : voices) if (cand.active && cand.note == note) { v = &cand; break; }
        if (!v) for (auto &cand : voices) if (!cand.active) { v = &cand; break; }
        if (!v) {
            v = &voices[0];
            for (auto &cand : voices) if (cand.age < v->age) v = &cand;
        }
        v->active = true; v->gate = true; v->note = note; v->age = ++serial;
        v->vel = vel; v->freq = mtof(note); v->noteAge = 0.0; v->brEnv = 0.0;
        v->vibPh = std::fmod(serial * 0.21, 1.0);
        const double pan = clampd((note - 45.0) / 40.0, 0.22, 0.78);
        v->panL = std::cos(pan * kPi * 0.5);
        v->panR = std::sin(pan * kPi * 0.5);
    }

    void process(float *outL, float *outR, uint32_t frames,
                 const uint8_t *midi, uint32_t midiCount,
                 const double *p, int np, double sr, ConcertRoom &room) {
        const bool isHorn = (np > 0 ? p[0] : 0.0) >= 0.5;
        const double brScale = np > 1 ? p[1] : 0.9;
        const double baseFc = isHorn ? std::min(np > 2 ? p[2] : 2100.0, 1450.0) : (np > 2 ? p[2] : 2100.0);
        const double vibCt = np > 3 ? p[3] : 6.0;
        const double rMix = np > 4 ? p[4] : 0.38;
        const double lvl = np > 5 ? p[5] : 0.48;

        const double invSr = 1.0 / sr;
        const double atkC = 1.0 - std::exp(-invSr / (isHorn ? 0.048 : 0.026));
        const double brAtkC = 1.0 - std::exp(-invSr / (isHorn ? 0.095 : 0.055));
        const double relC = std::exp(-invSr / 0.075);
        const double fForm = isHorn ? 520.0 : 1350.0;
        const double fFormC = std::min(0.8, 2.0 * std::sin(kPi * fForm * invSr));

        uint32_t mi = 0;
        for (uint32_t i = 0; i < frames; ++i) {
            while (mi < midiCount) {
                const uint32_t o = mi * 8;
                const uint32_t off = static_cast<uint32_t>(midi[o]) | (static_cast<uint32_t>(midi[o + 1]) << 8);
                if (off > i) break;
                const uint8_t st = midi[o + 3] & 0xF0;
                const int n = midi[o + 4], vel = midi[o + 5];
                if (st == 0x90 && vel > 0) noteOn(n, vel / 127.0);
                else if (st == 0x80 || (st == 0x90 && vel == 0)) {
                    for (auto &v : voices) if (v.active && v.note == n) v.gate = false;
                }
                ++mi;
            }

            double mixL = 0.0, mixR = 0.0;
            for (auto &v : voices) {
                if (!v.active) continue;
                if (v.gate) {
                    v.env += (1.0 - v.env) * atkC;
                    v.brEnv += (1.0 - v.brEnv) * brAtkC;
                    v.noteAge += invSr;
                } else {
                    v.env *= relC; v.brEnv *= relC;
                    if (v.env < 1e-4) { v.active = false; continue; }
                }
                v.vibPh += 5.1 * invSr; if (v.vibPh >= 1.0) v.vibPh -= 1.0;
                const double vibOn = clampd((v.noteAge - 0.26) / 0.38, 0.0, 1.0);
                const double scoop = 1.0 - 0.004 * std::exp(-v.noteAge / 0.022);
                const double fPlay = v.freq * scoop * std::pow(2.0, (std::sin(v.vibPh * kTwoPi) * vibCt * vibOn) / 1200.0);

                v.ph += fPlay * invSr; if (v.ph >= 1.0) v.ph -= 1.0;

                const double dyn = v.brEnv * brScale * (0.35 + 0.65 * v.vel);
                const double w = v.ph * kTwoPi;
                const double saw = v.ph * 2.0 - 1.0;
                const double lipWave = std::sin(w + (isHorn ? 0.85 : 1.25) * dyn * std::sin(w)) * 0.62 + saw * (0.28 + 0.24 * dyn);
                const double breathNoise = rng.next() * 0.018 * v.env * (1.0 + 1.5 * std::exp(-v.noteAge / 0.035));
                const double src = lipWave + breathNoise;

                const double fc = clampd(baseFc * (0.28 + 0.95 * dyn), 220.0, sr * 0.42);
                const double a = 1.0 - std::exp(-kTwoPi * fc * invSr);
                v.lp1 += a * (src - v.lp1);
                v.lp2 += a * (v.lp1 - v.lp2);

                v.bp1 += fFormC * (v.lp2 - v.bp2 - 0.65 * v.bp1);
                v.bp2 += fFormC * v.bp1;

                const double s = (v.lp2 * 0.78 + v.bp1 * (isHorn ? 0.32 : 0.45)) * v.env * (0.45 + 0.55 * v.vel);
                mixL += s * v.panL;
                mixR += s * v.panR;
            }

            double rL = 0.0, rR = 0.0;
            room.tick(mixL, mixR, rMix, rL, rR);
            outL[i] = static_cast<float>(std::tanh(rL * lvl));
            outR[i] = static_cast<float>(std::tanh(rR * lvl));
        }
    }
};

} // namespace

struct NativeDSP::Impl {
    int lastInstrument = -1;
    ConcertRoom room;
    PianoEngine piano;
    HarpEngine harp;
    GlockEngine glock;
    TimpaniEngine timpani;
    BowedEngine bowed;
    FluteEngine flute;
    ClarinetEngine clarinet;
    BrassEngine brass;

    void resetAll() {
        room.reset();
        piano.reset();
        harp.reset();
        glock.reset();
        timpani.reset();
        bowed.reset();
        flute.reset();
        clarinet.reset();
        brass.reset();
    }
};

NativeDSP::NativeDSP() : impl_(std::make_unique<Impl>()) {}
NativeDSP::~NativeDSP() = default;

void NativeDSP::reset() {
    if (impl_) {
        impl_->resetAll();
        impl_->lastInstrument = -1;
    }
}

void NativeDSP::process(int instrumentId,
                        float *outL,
                        float *outR,
                        uint32_t frames,
                        const uint8_t *midiBuf,
                        uint32_t midiCount,
                        const double *params,
                        int paramCount,
                        double sampleRate) {
    if (!impl_ || !outL || !outR || frames == 0) return;
    impl_->room.prepare(sampleRate);
    if (impl_->lastInstrument != instrumentId) {
        impl_->resetAll();
        impl_->lastInstrument = instrumentId;
    }

    switch (static_cast<NativeInstrument>(instrumentId)) {
        case NativeInstrument::ConcertPiano:
            impl_->piano.process(outL, outR, frames, midiBuf, midiCount, params, paramCount, sampleRate, impl_->room);
            break;
        case NativeInstrument::ConcertHarp:
            impl_->harp.process(outL, outR, frames, midiBuf, midiCount, params, paramCount, sampleRate, impl_->room);
            break;
        case NativeInstrument::Glockenspiel:
            impl_->glock.process(outL, outR, frames, midiBuf, midiCount, params, paramCount, sampleRate, impl_->room);
            break;
        case NativeInstrument::Timpani:
            impl_->timpani.process(outL, outR, frames, midiBuf, midiCount, params, paramCount, sampleRate, impl_->room);
            break;
        case NativeInstrument::BowedStrings:
            impl_->bowed.process(outL, outR, frames, midiBuf, midiCount, params, paramCount, sampleRate, impl_->room);
            break;
        case NativeInstrument::ConcertFlute:
            impl_->flute.process(outL, outR, frames, midiBuf, midiCount, params, paramCount, sampleRate, impl_->room);
            break;
        case NativeInstrument::Clarinet:
            impl_->clarinet.process(outL, outR, frames, midiBuf, midiCount, params, paramCount, sampleRate, impl_->room);
            break;
        case NativeInstrument::OrchestralBrass:
            impl_->brass.process(outL, outR, frames, midiBuf, midiCount, params, paramCount, sampleRate, impl_->room);
            break;
        default:
            std::memset(outL, 0, frames * sizeof(float));
            std::memset(outR, 0, frames * sizeof(float));
            break;
    }
}

} // namespace up
