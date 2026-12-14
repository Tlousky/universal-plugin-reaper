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
constexpr double kLn1000 = 6.907755278982137;

inline double clampd(double x, double lo, double hi) {
    return x < lo ? lo : (x > hi ? hi : x);
}

inline double mtof(double note) {
    return 440.0 * std::pow(2.0, (note - 69.0) / 12.0);
}

inline double dbToLin(double db) {
    return std::pow(10.0, db / 20.0);
}

inline double interpTable(const double *xs, const double *ys, int n, double x, bool logY = false) {
    if (x <= xs[0]) return ys[0];
    if (x >= xs[n - 1]) return ys[n - 1];
    for (int i = 0; i < n - 1; ++i) {
        if (x <= xs[i + 1]) {
            const double t = (x - xs[i]) / (xs[i + 1] - xs[i]);
            if (logY && ys[i] > 0.0 && ys[i + 1] > 0.0)
                return std::exp(std::log(ys[i]) * (1.0 - t) + std::log(ys[i + 1]) * t);
            return ys[i] * (1.0 - t) + ys[i + 1] * t;
        }
    }
    return ys[n - 1];
}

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
    inline double next01() {
        return 0.5 * (next() + 1.0);
    }
};

// ── Stereo Biquad Chain (TDF-II, ported from post.ts / filters.ts) ────

struct BiquadSec {
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
    double l1 = 0, l2 = 0, r1 = 0, r2 = 0;

    void reset() { l1 = l2 = r1 = r2 = 0.0; }

    inline void tick(double &xl, double &xr) {
        const double yl = b0 * xl + l1;
        l1 = b1 * xl - a1 * yl + l2;
        l2 = b2 * xl - a2 * yl;
        xl = yl;

        const double yr = b0 * xr + r1;
        r1 = b1 * xr - a1 * yr + r2;
        r2 = b2 * xr - a2 * yr;
        xr = yr;
    }

    static BiquadSec highpass(double f, double q, double fs) {
        BiquadSec s;
        const double w0 = kTwoPi * clampd(f, 5.0, fs * 0.45) / fs;
        const double cw = std::cos(w0), sw = std::sin(w0);
        const double alpha = sw / (2.0 * q);
        const double a0 = 1.0 + alpha;
        s.b0 = ((1.0 + cw) * 0.5) / a0;
        s.b1 = (-(1.0 + cw)) / a0;
        s.b2 = ((1.0 + cw) * 0.5) / a0;
        s.a1 = (-2.0 * cw) / a0;
        s.a2 = (1.0 - alpha) / a0;
        return s;
    }

    static BiquadSec peaking(double f, double q, double gainDb, double fs) {
        BiquadSec s;
        const double A = std::pow(10.0, gainDb / 40.0);
        const double w0 = kTwoPi * clampd(f, 10.0, fs * 0.45) / fs;
        const double cw = std::cos(w0), sw = std::sin(w0);
        const double alpha = sw / (2.0 * q);
        const double a0 = 1.0 + alpha / A;
        s.b0 = (1.0 + alpha * A) / a0;
        s.b1 = (-2.0 * cw) / a0;
        s.b2 = (1.0 - alpha * A) / a0;
        s.a1 = (-2.0 * cw) / a0;
        s.a2 = (1.0 - alpha / A) / a0;
        return s;
    }

    static BiquadSec highShelf(double f, double gainDb, double fs, double q = 0.707) {
        BiquadSec s;
        const double A = std::pow(10.0, gainDb / 40.0);
        const double w0 = kTwoPi * clampd(f, 10.0, fs * 0.45) / fs;
        const double cw = std::cos(w0), sw = std::sin(w0);
        const double alpha = sw / (2.0 * q);
        const double sq = 2.0 * std::sqrt(A) * alpha;
        const double a0 = (A + 1.0) - (A - 1.0) * cw + sq;
        s.b0 = (A * ((A + 1.0) + (A - 1.0) * cw + sq)) / a0;
        s.b1 = (-2.0 * A * ((A - 1.0) + (A + 1.0) * cw)) / a0;
        s.b2 = (A * ((A + 1.0) + (A - 1.0) * cw - sq)) / a0;
        s.a1 = (2.0 * ((A - 1.0) - (A + 1.0) * cw)) / a0;
        s.a2 = ((A + 1.0) - (A - 1.0) * cw - sq) / a0;
        return s;
    }

    static BiquadSec lowShelf(double f, double gainDb, double fs, double q = 0.707) {
        BiquadSec s;
        const double A = std::pow(10.0, gainDb / 40.0);
        const double w0 = kTwoPi * clampd(f, 10.0, fs * 0.45) / fs;
        const double cw = std::cos(w0), sw = std::sin(w0);
        const double alpha = sw / (2.0 * q);
        const double sq = 2.0 * std::sqrt(A) * alpha;
        const double a0 = (A + 1.0) + (A - 1.0) * cw + sq;
        s.b0 = (A * ((A + 1.0) - (A - 1.0) * cw + sq)) / a0;
        s.b1 = (2.0 * A * ((A - 1.0) - (A + 1.0) * cw)) / a0;
        s.b2 = (A * ((A + 1.0) - (A - 1.0) * cw - sq)) / a0;
        s.a1 = (-2.0 * ((A - 1.0) + (A + 1.0) * cw)) / a0;
        s.a2 = ((A + 1.0) + (A - 1.0) * cw - sq) / a0;
        return s;
    }

    // First-order +6 dB/oct radiation tilt between f1 and f2 (post.ts tiltSection)
    static BiquadSec tilt(double f1, double f2, double fs) {
        BiquadSec s;
        const double c = 2.0 * fs;
        const double w1 = 2.0 * fs * std::tan((kPi * f1) / fs);
        const double w2 = 2.0 * fs * std::tan((kPi * f2) / fs);
        const double a0 = c + w2;
        s.b0 = (c + w1) / a0;
        s.b1 = (w1 - c) / a0;
        s.b2 = 0.0;
        s.a1 = (w2 - c) / a0;
        s.a2 = 0.0;
        return s;
    }
};

// ── 16-line Hadamard FDN Concert-Hall Room (adapted from post.ts) ─────

struct ConcertRoom {
    static constexpr int N = 16;
    static constexpr int kErLen = 4096;
    static constexpr int kBaseLens[N] = {
        1097, 1217, 1361, 1499, 1627, 1783, 1931, 2089,
        2251, 2423, 2609, 2797, 2999, 3203, 3413, 3617
    };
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

// ── 0: Concert Grand Piano (1:1 port of wustep/instruments voice.ts + soundboard.ts + calibration-fit.json) ──

struct PianoEngine {
    static constexpr int kMaxVoices = 12;
    static constexpr int kMaxStrings = 3;
    static constexpr int kMaxDelay = 2048;
    static constexpr int kBoardModes = 36;

    // Fitted calibration-fit.json tables (Iowa MIS Steinway Model B)
    static constexpr double kMidiT60L[8] = { 21, 36, 48, 60, 72, 84, 96, 108 };
    static constexpr double kValT60L[8]  = { 120.0, 97.52, 115.7, 76.55, 23.25, 7.088, 3.913, 1.775 };
    static constexpr double kMidiT60H[7] = { 21, 48, 60, 72, 84, 96, 108 };
    static constexpr double kValT60H[7]  = { 30.0, 30.0, 2.967, 7.156, 2.76, 2.217, 0.35 };
    static constexpr double kMidiBrY[10] = { 21, 30, 31, 45, 46, 60, 72, 84, 96, 108 };
    static constexpr double kValBrY[10]  = { 1.28e-4, 1.008e-4, 9.563e-5, 6.688e-4, 3.214e-4, 3.634e-4, 1.47e-5, 1e-5, 1e-5, 1e-5 };
    static constexpr double kMidiMass[3] = { 21, 60, 108 };
    static constexpr double kValMass[3]  = { 0.0110, 0.0080, 0.0050 };
    static constexpr double kMidiHP[5]   = { 21, 45, 69, 93, 108 };
    static constexpr double kValHP[5]    = { 4.0, 3.573, 3.037, 2.85, 3.1 };
    static constexpr double kMidiF1[4]   = { 21, 60, 84, 108 };
    static constexpr double kValF1[4]    = { 18.0, 34.0, 60.0, 140.0 };
    static constexpr double kMidiStrk[4] = { 21, 60, 84, 108 };
    static constexpr double kValStrk[4]  = { 0.120, 0.120, 0.095, 0.065 };
    static constexpr double kMidiVoi[8]  = { 21, 33, 45, 57, 69, 81, 93, 108 };
    static constexpr double kValVoi[8]   = { -2.13, -2.44, -2.55, -2.68, -2.68, -2.79, -1.54, 0.33 };
    static constexpr double kMidiDmpL[4] = { 21, 45, 60, 88 };
    static constexpr double kValDmpL[4]  = { 0.9, 0.45, 0.3, 0.18 };
    static constexpr double kMidiDmpH[3] = { 21, 60, 88 };
    static constexpr double kValDmpH[3]  = { 0.18, 0.1, 0.07 };

    // 10-band Steinway B calibration EQ from calibration-fit.json
    static constexpr double kEqFreq[10] = { 63, 100, 160, 250, 400, 630, 1000, 1600, 2500, 4000 };
    static constexpr double kEqGain[10] = { 6.54, 6.43, 4.07, 2.12, 1.24, 0.94, 3.19, 1.54, 0.99, 3.44 };

    struct StringWG {
        std::array<double, kMaxDelay> buf{};
        int N = 100, tapL = 12, tapR = 88;
        double Z = 2.0, inv2Z = 0.25, T4Z = 0.0;
        double thA = 0.0, thX = 0.0, thY = 0.0;
        // 2-stage dispersion allpass (1st-order cascade approximating stiffness B)
        double dispA = 0.0, dispX1 = 0.0, dispY1 = 0.0, dispX2 = 0.0, dispY2 = 0.0;
        double lossB0u = 0.999, lossA1u = 0.0;
        double lossB0d = 0.95,  lossA1d = 0.0;
        double lossY = 0.0;
        double vin = 0.0;
    };

    struct Voice {
        bool active = false, gate = false, hasDamper = true;
        int note = 60, nStrings = 3;
        uint32_t age = 0, pos = 0;
        std::array<StringWG, kMaxStrings> str;
        double Y = 3e-4, invDen = 0.1;
        double damper = 0.0; // 0 = lifted, 1 = damped
        // Coupled Stulov / Hunt-Crossley nonlinear felt hammer (voice.ts)
        bool hActive = false, hContact = false, hEverContact = false;
        int hT = 0, hEndAt = 0;
        double hY = 0.0, hV = 0.0, hFs = 0.0;
        double hMass = 0.008, hK = 1e9, hP = 3.0, hLam = 0.3;
        double hC1 = 0.0, hC2 = 0.0;
        double hF[kMaxStrings]{}, hYs[kMaxStrings]{}, hVs[kMaxStrings]{};
        double panL = 0.5, panR = 0.5, level = 0.0;
    };

    std::array<Voice, kMaxVoices> voices;
    uint32_t serial = 0;

    // 36-mode passive bilinear spruce Soundboard (soundboard.ts)
    double boardSr = 0.0, boardDamp = -1.0;
    std::array<double, kBoardModes> sbFreq{}, sbMass{}, sbPhi{}, sbRadL{}, sbRadR{};
    std::array<double, kBoardModes> sbB0{}, sbB2{}, sbA1{}, sbA2{}, sbS1{}, sbS2{};

    // Calibrated radiation EQ + tilt + lid shelf (post.ts buildEq)
    double eqSr = 0.0, eqLid = -1.0;
    std::array<BiquadSec, 14> eq; // HP22 + tilt + 10 peaking + lid highShelf + lid lowShelf
    double hfHpX = 0.0, hfHpY = 0.0;
    FastRng rng;

    void prepareBoard(double sr, double dampScale) {
        if (std::abs(boardSr - sr) < 1.0 && std::abs(boardDamp - dampScale) < 0.01) return;
        const bool rebuildGeom = std::abs(boardSr - sr) >= 1.0;
        boardSr = sr;
        boardDamp = dampScale;
        if (rebuildGeom) {
            FastRng brng;
            brng.s = 7u * 7777u + 13u;
            double f = 52.0;
            for (int k = 0; k < kBoardModes; ++k) {
                sbFreq[k] = f;
                f += 72.0 * (0.45 + 1.1 * brng.next01());
                if (f > 3150.0) f = 3150.0;
                sbMass[k] = 40.0 * std::exp(0.3 * brng.next());
                const double kappa = 0.8 + 1.6 * std::sqrt(sbFreq[k] / 52.0) * (0.7 + 0.6 * brng.next01());
                const double theta = brng.next01() * kTwoPi;
                sbPhi[k] = std::sin(kPi * kappa * 0.44 + theta);
                const double eff = (sbFreq[k] * sbFreq[k]) / (sbFreq[k] * sbFreq[k] + 70.0 * 70.0);
                sbRadL[k] = eff * std::sin(kPi * kappa * 0.26 + theta);
                sbRadR[k] = eff * std::sin(kPi * kappa * 0.70 + theta);
            }
        }
        const double lf0 = std::log(100.0), lf1 = std::log(3000.0);
        for (int k = 0; k < kBoardModes; ++k) {
            const double fk = sbFreq[k];
            const double t = clampd((std::log(fk) - lf0) / (lf1 - lf0), 0.0, 1.0);
            const double eta = std::exp(std::log(0.02) * (1.0 - t) + std::log(0.035) * t);
            const double zeta = std::min(0.45, 0.5 * eta * dampScale);
            const double w = kTwoPi * fk;
            const double c = w / std::tan((w / sr) * 0.5);
            const double A = 1.0 / sbMass[k];
            const double a0 = c * c + 2.0 * zeta * w * c + w * w;
            sbB0[k] = (A * c) / a0;
            sbB2[k] = (-A * c) / a0;
            sbA1[k] = (2.0 * (w * w - c * c)) / a0;
            sbA2[k] = (c * c - 2.0 * zeta * w * c + w * w) / a0;
        }
    }

    void prepareEq(double sr, double lid) {
        if (std::abs(eqSr - sr) < 1.0 && std::abs(eqLid - lid) < 0.01) return;
        const bool resetState = std::abs(eqSr - sr) >= 1.0;
        eqSr = sr; eqLid = lid;
        auto setKeep = [&](int idx, BiquadSec ns) {
            if (!resetState) {
                ns.l1 = eq[idx].l1; ns.l2 = eq[idx].l2;
                ns.r1 = eq[idx].r1; ns.r2 = eq[idx].r2;
            }
            eq[idx] = ns;
        };
        setKeep(0, BiquadSec::highpass(22.0, 0.7, sr));
        setKeep(1, BiquadSec::tilt(35.0, 900.0, sr));
        for (int i = 0; i < 10; ++i)
            setKeep(2 + i, BiquadSec::peaking(kEqFreq[i], 1.4, kEqGain[i], sr));
        const double closed = 1.0 - clampd(lid, 0.0, 1.0);
        setKeep(12, BiquadSec::highShelf(1800.0, -11.0 * closed, sr, 0.7));
        setKeep(13, BiquadSec::lowShelf(180.0, 1.5 * closed, sr, 0.7));
    }

    void reset() {
        for (auto &v : voices) {
            v.active = false; v.gate = false; v.hActive = false;
            for (auto &s : v.str) s.buf.fill(0.0);
        }
        sbS1.fill(0.0); sbS2.fill(0.0);
        for (auto &s : eq) s.reset();
        hfHpX = hfHpY = 0.0;
    }

    static void designOnePoleLoss(double f1, double t60Low, double t60High, double fs, double &b0Out, double &a1Out) {
        // Two-point fit at f1 and 3000 Hz: |H(w)| = g0 / sqrt(1 + a^2 + 2*a*cos(w))
        const double loopN = fs / std::max(27.5, f1);
        const double gLow = std::exp(-kLn1000 * loopN / (std::max(0.05, t60Low) * fs));
        const double fH = std::min(fs * 0.4, std::max(3000.0, 2.5 * f1));
        const double gHigh = std::exp(-kLn1000 * loopN / (std::max(0.03, t60High) * fs));
        // Solve a in (-0.85, 0) for extra HF attenuation
        const double ratio = clampd(gHigh / std::max(1e-6, gLow), 0.15, 0.9999);
        const double wH = kTwoPi * fH / fs;
        const double cw = std::cos(wH);
        // For H(z) = (1+a)/(1+a*z^-1), a in (-1, 0): |H(w)|^2 = (1+a)^2 / (1 + a^2 + 2a cos w)
        // Quick binary search for a in [-0.85, 0]
        double lo = -0.85, hi = 0.0;
        for (int it = 0; it < 16; ++it) {
            const double mid = 0.5 * (lo + hi);
            const double mag = (1.0 + mid) / std::sqrt(1.0 + mid * mid + 2.0 * mid * cw);
            if (mag < ratio) lo = mid; else hi = mid;
        }
        const double a = 0.5 * (lo + hi);
        a1Out = a;
        b0Out = gLow * (1.0 + a);
    }

    void noteOn(int note, double vel, double hardScale, double stiffScale, double detCt, double susScale, double sr) {
        const double m = clampd(static_cast<double>(note), 21.0, 108.0);
        Voice *v = nullptr;
        for (auto &cand : voices) if (cand.active && cand.note == note) { v = &cand; break; }
        if (!v) for (auto &cand : voices) if (!cand.active) { v = &cand; break; }
        if (!v) {
            v = &voices[0];
            for (auto &cand : voices) if (cand.age < v->age) v = &cand;
        }

        const bool retrigger = (v->active && v->note == note);
        v->active = true; v->gate = true; v->note = note; v->age = ++serial;
        v->hasDamper = (note <= 88);
        v->damper = 0.0;
        v->nStrings = (note <= 30) ? 1 : ((note <= 45) ? 2 : 3);

        const double f0 = mtof(m);
        // Inharmonicity B(m) from calibration-fit.json
        const double B = (2.9417e-4 * std::exp(0.0911 * (m - 60.0)) + 1.9155e-4 * std::exp(-0.05816 * (m - 21.0))) * clampd(stiffScale, 0.0, 3.0);
        const double t60L = interpTable(kMidiT60L, kValT60L, 8, m, true) * clampd(susScale, 0.2, 3.0);
        const double t60H = interpTable(kMidiT60H, kValT60H, 7, m, true) * clampd(susScale, 0.2, 3.0);
        const double dmpL = interpTable(kMidiDmpL, kValDmpL, 4, m, true);
        const double dmpH = interpTable(kMidiDmpH, kValDmpH, 3, m, true);
        const double brY  = interpTable(kMidiBrY, kValBrY, 10, m, true);
        const double beta = interpTable(kMidiStrk, kValStrk, 4, m, false);

        // String characteristic impedance Z (kg/s): ~1.5 (treble) to ~8 (bass)
        const double Zbase = 1.6 * std::pow(2.0, clampd((60.0 - m) / 24.0, -0.5, 2.2));
        const double spreadCap = std::min(1.0, 500.0 / std::max(500.0, f0));
        const double detOffsets[3] = { 0.0, -0.5 * detCt * spreadCap, +0.5 * detCt * spreadCap };

        double zSum = 0.0;
        if (!retrigger) v->pos = 0;

        for (int s = 0; s < v->nStrings; ++s) {
            auto &st = v->str[s];
            if (!retrigger) {
                st.buf.fill(0.0);
                st.thX = st.thY = st.lossY = st.vin = 0.0;
                st.dispX1 = st.dispY1 = st.dispX2 = st.dispY2 = 0.0;
            }
            const double fsStr = f0 * std::pow(2.0, detOffsets[s] / 1200.0);
            st.Z = Zbase;
            st.inv2Z = 1.0 / (2.0 * st.Z);
            st.T4Z = (1.0 / sr) / (4.0 * st.Z);
            zSum += st.Z;

            designOnePoleLoss(fsStr, t60L, t60H, sr, st.lossB0u, st.lossA1u);
            designOnePoleLoss(fsStr, dmpL, dmpH, sr, st.lossB0d, st.lossA1d);

            // First-order dispersion allpass coefficient (stretches upper partials sharp)
            const double dA = clampd(-0.75 * std::sqrt(std::min(0.05, B * 12.0)), -0.65, 0.0);
            st.dispA = dA;

            // Exact phase-delay compensation at f1 for loss filter + 2x dispersion allpass
            const double w1 = kTwoPi * fsStr / sr;
            const double lossDelay = -st.lossA1u / (1.0 + st.lossA1u); // exact DC/low-freq phase delay of 1/(1 + a z^-1)
            const double dispDelay = 2.0 * (1.0 - dA) / (1.0 + dA);    // 2 cascaded 1st-order allpasses
            const double totalD = clampd(sr / fsStr - lossDelay - dispDelay, 6.0, kMaxDelay - 8.0);
            int Ni = static_cast<int>(std::floor(totalD - 0.5));
            if (Ni < 4) Ni = 4;
            const double frac = clampd(totalD - Ni, 0.25, 1.5);
            st.N = Ni;
            st.thA = (1.0 - frac) / (1.0 + frac); // 1st-order Thiran allpass

            // Hammer strike taps inside circular buffer
            const int halfLen = std::max(2, Ni / 2);
            const int hPos = std::max(1, std::min(halfLen - 1, static_cast<int>(std::round(halfLen * beta))));
            st.tapL = std::max(1, halfLen - hPos);
            st.tapR = std::max(2, halfLen + hPos);
        }

        v->Y = brY;
        v->invDen = 1.0 / ((1.0 / brY) + zSum);

        // Hammer physical parameters from calibration-fit.json
        v->hMass = interpTable(kMidiMass, kValMass, 3, m, false);
        v->hP = interpTable(kMidiHP, kValHP, 5, m, false);
        const double f1mm = interpTable(kMidiF1, kValF1, 4, m, true) * clampd(hardScale, 0.25, 3.0);
        v->hK = f1mm / std::pow(0.001, v->hP);
        v->hLam = 0.35 - 0.10 * ((m - 21.0) / 87.0);

        const double T = 1.0 / sr;
        v->hC1 = (T * T) / (4.0 * v->hMass);
        v->hC2 = T / (2.0 * v->hMass);

        // Calibrated hammer velocity (m/s) + voicing trim
        const double vMin = 0.5099, vMax = 5.7472;
        const double vTrim = dbToLin(interpTable(kMidiVoi, kValVoi, 8, m, false));
        const double vHammer = (vMin + (vMax - vMin) * vel) * vTrim;

        v->hActive = true;
        v->hContact = false;
        v->hEverContact = false;
        v->hT = 0; v->hEndAt = 0;
        v->hY = -0.0004; // 0.4 mm gap
        v->hV = vHammer;
        v->hFs = 0.0;
        for (int s = 0; s < kMaxStrings; ++s) { v->hF[s] = 0.0; v->hYs[s] = 0.0; v->hVs[s] = 0.0; }

        v->level = 1.0;
        const double pan = clampd((m - 21.0) / 87.0, 0.14, 0.86);
        v->panL = std::cos(pan * kPi * 0.5);
        v->panR = std::sin(pan * kPi * 0.5);
    }

    inline void stepHammer(Voice &v, double sr) {
        const int n = v.nStrings;
        const double T = 1.0 / sr;
        const double c1 = v.hC1, c2 = v.hC2;
        const double yh0 = v.hY, vh0 = v.hV, Fs0 = v.hFs;
        int iL[kMaxStrings], iR[kMaxStrings];
        double q[kMaxStrings], X[kMaxStrings], V[kMaxStrings];
        bool anyPos = false;
        for (int i = 0; i < n; ++i) {
            auto &st = v.str[i];
            iL[i] = static_cast<int>((v.pos - st.tapL) & (kMaxDelay - 1));
            iR[i] = static_cast<int>((v.pos - st.tapR) & (kMaxDelay - 1));
            q[i] = st.buf[iL[i]] - st.buf[iR[i]];
            X[i] = yh0 + T * vh0 - c1 * Fs0 - v.hYs[i] - 0.5 * T * (q[i] + v.hVs[i]);
            V[i] = vh0 - c2 * Fs0 - q[i];
            if (X[i] > 0.0) anyPos = true;
        }
        double Fs = 0.0;
        if (!anyPos) {
            for (int i = 0; i < n; ++i) v.hF[i] = 0.0;
        } else {
            const double K = v.hK, pp = v.hP, lam = v.hLam;
            double r[kMaxStrings], u[kMaxStrings], d[kMaxStrings];
            for (int it = 0; it < 16; ++it) {
                Fs = 0.0;
                for (int i = 0; i < n; ++i) Fs += v.hF[i];
                for (int i = 0; i < n; ++i) {
                    const double x = X[i] - c1 * Fs - v.str[i].T4Z * v.hF[i];
                    const double xd = V[i] - c2 * Fs - v.str[i].inv2Z * v.hF[i];
                    double G = 0.0, A = 0.0, Bc = 0.0;
                    if (x > 0.0) {
                        const double xp = std::pow(x, pp);
                        const double damp = 1.0 + lam * xd;
                        if (damp > 0.0) {
                            G = K * xp * damp;
                            A = (K * pp * xp * damp) / x;
                            Bc = K * xp * lam;
                        }
                    }
                    r[i] = v.hF[i] - G;
                    u[i] = A * c1 + Bc * c2;
                    d[i] = 1.0 + A * v.str[i].T4Z + Bc * v.str[i].inv2Z;
                }
                double s1 = 0.0, s2 = 0.0;
                for (int i = 0; i < n; ++i) { s1 += r[i] / d[i]; s2 += u[i] / d[i]; }
                const double coef = s1 / (1.0 + s2);
                double maxStep = 0.0;
                for (int i = 0; i < n; ++i) {
                    const double dF = -(r[i] - u[i] * coef) / d[i];
                    double nf = v.hF[i] + dF;
                    if (nf < 0.0) nf = 0.0;
                    maxStep = std::max(maxStep, std::abs(nf - v.hF[i]));
                    v.hF[i] = nf;
                }
                if (maxStep < 1e-9 + 1e-8 * Fs) break;
            }
        }
        Fs = 0.0;
        for (int i = 0; i < n; ++i) Fs += v.hF[i];
        const double vh = vh0 - c2 * (Fs + Fs0);
        v.hY = yh0 + 0.5 * T * (vh + vh0);
        v.hV = vh;
        v.hFs = Fs;
        for (int i = 0; i < n; ++i) {
            const double fi = v.hF[i] * v.str[i].inv2Z;
            const double vs = q[i] + fi;
            v.hYs[i] += 0.5 * T * (vs + v.hVs[i]);
            v.hVs[i] = vs;
            if (fi != 0.0) {
                v.str[i].buf[iL[i]] += fi;
                v.str[i].buf[iR[i]] -= fi;
            }
        }
        if (Fs > 0.0) { v.hEverContact = true; v.hContact = true; }
        else if (v.hContact) { v.hContact = false; v.hEndAt = v.hT; }
        ++v.hT;
        if ((v.hEverContact && !v.hContact && (v.hT - v.hEndAt) > static_cast<int>(0.02 * sr)) ||
            v.hT > static_cast<int>(0.2 * sr)) {
            v.hActive = false; v.hContact = false;
        }
    }

    void process(float *outL, float *outR, uint32_t frames,
                 const uint8_t *midi, uint32_t midiCount,
                 const double *p, int np, double sr, ConcertRoom &room) {
        const double hardScale = np > 0 ? p[0] : 1.0;
        const double stiffScale = np > 1 ? p[1] : 1.0;
        const double detCt = np > 2 ? p[2] : 1.0;
        const double bDamp = np > 3 ? p[3] : 1.0;
        const double susScale = np > 4 ? p[4] : 1.0;
        const double lid = np > 5 ? p[5] : 1.0;
        const double rMix = np > 6 ? p[6] : 0.25;
        const double vol = np > 7 ? p[7] : 1.0;

        prepareBoard(sr, clampd(bDamp, 0.3, 3.0));
        prepareEq(sr, lid);

        const double invSr = 1.0 / sr;
        const double dampStep = invSr / 0.018;
        const double hfHpA = std::exp(-kTwoPi * 700.0 * invSr);

        uint32_t mi = 0;
        for (uint32_t i = 0; i < frames; ++i) {
            while (mi < midiCount) {
                const uint32_t o = mi * 8;
                const uint32_t off = static_cast<uint32_t>(midi[o]) | (static_cast<uint32_t>(midi[o + 1]) << 8);
                if (off > i) break;
                const uint8_t st = midi[o + 3] & 0xF0;
                const int n = midi[o + 4], vel = midi[o + 5];
                if (st == 0x90 && vel > 0) noteOn(n, vel / 127.0, hardScale, stiffScale, detCt, susScale, sr);
                else if (st == 0x80 || (st == 0x90 && vel == 0)) {
                    for (auto &v : voices) if (v.active && v.note == n) v.gate = false;
                }
                ++mi;
            }

            double totalBridgeF = 0.0;
            double directL = 0.0, directR = 0.0;

            for (auto &v : voices) {
                if (!v.active) continue;
                if (v.hActive) stepHammer(v, sr);

                if (!v.gate && v.hasDamper) {
                    v.damper = std::min(1.0, v.damper + dampStep);
                } else {
                    v.damper = 0.0;
                }
                const double dk = v.damper * v.damper * v.damper;

                double S = 0.0;
                double peak = 0.0;
                for (int s = 0; s < v.nStrings; ++s) {
                    auto &st = v.str[s];
                    const double u = -st.buf[(v.pos - st.N) & (kMaxDelay - 1)];
                    const double th = st.thA * (u - st.thY) + st.thX;
                    st.thX = u; st.thY = th;

                    // 2-stage dispersion allpass
                    const double d1 = st.dispA * (th - st.dispY1) + st.dispX1;
                    st.dispX1 = th; st.dispY1 = d1;
                    const double d2 = st.dispA * (d1 - st.dispY2) + st.dispX2;
                    st.dispX2 = d1; st.dispY2 = d2;

                    const double lb = st.lossB0u + (st.lossB0d - st.lossB0u) * dk;
                    const double la = st.lossA1u + (st.lossA1d - st.lossA1u) * dk;
                    const double ly = lb * d2 - la * st.lossY;
                    st.lossY = std::abs(ly) < 1e-24 ? 0.0 : ly;
                    st.vin = st.lossY;
                    S += st.Z * st.vin;
                    peak = std::max(peak, std::abs(st.vin));
                }

                // Passive bridge junction velocity & force
                const double vb = 2.0 * S * v.invDen;
                const double fBridge = vb / v.Y;
                totalBridgeF += fBridge;
                directL += fBridge * v.panL;
                directR += fBridge * v.panR;

                for (int s = 0; s < v.nStrings; ++s) {
                    v.str[s].buf[v.pos & (kMaxDelay - 1)] = vb - v.str[s].vin;
                }
                ++v.pos;

                v.level = v.level * 0.999 + peak * 0.001;
                if (!v.hActive && v.level < 1e-5) v.active = false;
            }

            // 36-mode passive bilinear spruce Soundboard radiation
            double sbOutL = 0.0, sbOutR = 0.0;
            for (int k = 0; k < kBoardModes; ++k) {
                const double fModal = totalBridgeF * sbPhi[k];
                const double y = sbB0[k] * fModal + sbS1[k];
                sbS1[k] = -sbA1[k] * y + sbS2[k];
                sbS2[k] = sbB2[k] * fModal - sbA2[k] * y;
                sbOutL += y * sbRadL[k];
                sbOutR += y * sbRadR[k];
            }

            // High-frequency board path above 700 Hz (hfMobility = 2.5e-4)
            const double hfRaw = totalBridgeF * 2.5e-4;
            const double hfOut = hfHpA * (hfHpY + hfRaw - hfHpX);
            hfHpX = hfRaw; hfHpY = hfOut;

            double sigL = (sbOutL * 1.4 + directL * 2.5e-4 * 0.45 + hfOut * 0.55) * 42.0;
            double sigR = (sbOutR * 1.4 + directR * 2.5e-4 * 0.45 + hfOut * 0.55) * 42.0;

            // Calibrated 10-band Steinway B EQ + tilt + lid filter
            for (int e = 0; e < 14; ++e) eq[e].tick(sigL, sigR);

            double rL = 0.0, rR = 0.0;
            room.tick(sigL, sigR, rMix, rL, rR);
            outL[i] = static_cast<float>(std::tanh(rL * vol * 0.62));
            outR[i] = static_cast<float>(std::tanh(rR * vol * 0.62));
        }
    }
};

// ── 1: Concert Pedal Harp (12-voice, 12-partial dual-polarization stiff-string modal bank) ──

struct HarpEngine {
    static constexpr int kMaxVoices = 12;
    static constexpr int kModes = 12;
    struct Voice {
        bool active = false, gate = false;
        int note = 0;
        uint32_t age = 0;
        // Two slightly split polarizations per partial (fast & slow decay -> organic harp shimmer)
        std::array<double, kModes> cA{}, r2A{}, y1A{}, y2A{};
        std::array<double, kModes> cB{}, r2B{}, y1B{}, y2B{};
        double dampScale = 1.0, panL = 0.5, panR = 0.5, energy = 0.0;
        double knock = 0.0;
    };
    std::array<Voice, kMaxVoices> voices;
    uint32_t serial = 0;
    double sb1 = 0.0, sb2 = 0.0, sb3 = 0.0, sb4 = 0.0;
    FastRng rng;

    void reset() {
        for (auto &v : voices) { v.active = false; v.gate = false; }
        sb1 = sb2 = sb3 = sb4 = 0.0;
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
        const double baseTau = clampd(3.2 * std::pow(0.68, oct), 0.4, 6.0);

        for (int m = 0; m < kModes; ++m) {
            const int n = m + 1;
            const double stretch = std::sqrt((1.0 + B * n * n) / (1.0 + B));
            const double fnA = f0 * n * stretch;
            const double fnB = fnA * (1.0 + 0.00055 * (1.0 + 0.2 * (m % 3))); // ~0.9c polarization split
            if (fnA >= sr * 0.44) {
                v->cA[m] = v->r2A[m] = v->y1A[m] = v->y2A[m] = 0.0;
                v->cB[m] = v->r2B[m] = v->y1B[m] = v->y2B[m] = 0.0;
                continue;
            }
            const double tauA = baseTau / (1.0 + 0.25 * (n - 1) * (n - 1));
            const double tauB = tauA * 1.45; // slow polarization rings longer (Le Carrou et al. 2009)
            const double rA = std::exp(-invSr / tauA), wA = kTwoPi * fnA * invSr;
            const double rB = std::exp(-invSr / tauB), wB = kTwoPi * fnB * invSr;
            v->cA[m] = 2.0 * rA * std::cos(wA); v->r2A[m] = rA * rA;
            v->cB[m] = 2.0 * rB * std::cos(wB); v->r2B[m] = rB * rB;

            const double pluckShape = std::sin(n * kPi * beta) / n;
            const double fingerRoll = 1.0 / (1.0 + std::pow(n / (2.4 + 5.8 * finger * (0.38 + 0.62 * vel)), 2.0));
            const double amp = pluckShape * fingerRoll * (0.3 + 0.7 * vel) * 0.22;
            v->y1A[m] = amp * 0.65 * std::sin(wA); v->y2A[m] = 0.0;
            v->y1B[m] = amp * 0.45 * std::sin(wB); v->y2B[m] = 0.0;
        }
        v->knock = (0.2 + 0.8 * vel) * 0.08;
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
        const double damp = np > 2 ? p[2] : 0.12;
        const double warm = np > 3 ? p[3] : 0.40;
        const double rMix = np > 4 ? p[4] : 0.36;
        const double lvl = np > 5 ? p[5] : 0.52;

        const double invSr = 1.0 / sr;
        const double dampMul = std::exp(-invSr * (damp * 18.0));
        const double knockDec = std::exp(-invSr / 0.005);
        // Harp soundbox resonances around 220 Hz and 390 Hz (Firth 1977)
        const double r1 = std::exp(-kPi * 55.0 * invSr), c1 = 2.0 * r1 * std::cos(kTwoPi * 220.0 * invSr), r1sq = r1 * r1;
        const double r2 = std::exp(-kPi * 80.0 * invSr), c2 = 2.0 * r2 * std::cos(kTwoPi * 390.0 * invSr), r2sq = r2 * r2;

        uint32_t mi = 0;
        for (uint32_t i = 0; i < frames; ++i) {
            while (mi < midiCount) {
                const uint32_t o = mi * 8;
                const uint32_t off = static_cast<uint32_t>(midi[o]) | (static_cast<uint32_t>(midi[o + 1]) << 8);
                if (off > i) break;
                const uint8_t st = midi[o + 3] & 0xF0;
                const int n = midi[o + 4], vel = midi[o + 5];
                if (st == 0x90 && vel > 0) noteOn(n, vel / 127.0, beta, finger, 0.00018, sr);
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
                    const double yA = v.cA[m] * v.y1A[m] - v.r2A[m] * v.y2A[m];
                    v.y2A[m] = v.y1A[m]; v.y1A[m] = yA;
                    const double yB = v.cB[m] * v.y1B[m] - v.r2B[m] * v.y2B[m];
                    v.y2B[m] = v.y1B[m]; v.y1B[m] = yB;
                    s += yA + yB;
                }
                if (v.knock > 1e-4) { s += rng.next() * v.knock; v.knock *= knockDec; }
                const double out = s * v.dampScale;
                v.energy = v.energy * 0.9985 + std::abs(out) * 0.0015;
                if (v.energy < 1e-5 || v.dampScale < 1e-4) { v.active = false; continue; }
                mixL += out * v.panL;
                mixR += out * v.panR;
                sum += out;
            }

            const double b1 = c1 * sb1 - r1sq * sb2 + sum * 0.0018; sb2 = sb1; sb1 = b1;
            const double b2 = c2 * sb3 - r2sq * sb4 + sum * 0.0015; sb4 = sb3; sb3 = b2;
            const double board = (b1 + b2) * warm;

            double rL = 0.0, rR = 0.0;
            room.tick(mixL * 0.55 + board * 0.92, mixR * 0.55 + board * 1.08, rMix, rL, rR);
            outL[i] = static_cast<float>(std::tanh(rL * lvl));
            outR[i] = static_cast<float>(std::tanh(rR * lvl));
        }
    }
};

// ── 2: Orchestral Glockenspiel (12-voice exact GLOCK_VOICE + mallet click + 300 Hz HPF) ──

struct GlockEngine {
    static constexpr int kMaxVoices = 12;
    static constexpr int kModes = 6;
    static constexpr double kRatio[kModes]    = { 1.0, 3.1111, 3.8311, 6.2469, 8.0338, 14.0426 };
    static constexpr double kRatioOct[kModes] = { 0.0, 0.0849, 0.2418, 0.1920, 0.5590,  0.1815 };
    static constexpr double kLvlDb[kModes]    = { 0.0, -14.92, -33.43,  -4.01, -20.85,  -28.35 };
    static constexpr double kLvlOct[kModes]   = { 1.94, -2.51,   1.34, -18.27, -11.84,    4.74 };
    static constexpr double kLvlOct2[kModes]  = { 0.0,  -3.17,    0.0,  -5.92,    0.0,    0.0  };
    static constexpr double kLvlBrass[kModes] = { 0.0,   3.50,    0.0,   7.37,    0.0,   12.00 };
    static constexpr double kDecDb[kModes]    = { 4.83, 92.43,  13.89, 218.28,  44.52,   59.96 };
    static constexpr double kDecOct[kModes]   = { 1.292, 1.117, 4.113,  0.401,  1.172,   1.727 };

    struct Voice {
        bool active = false, gate = false;
        int note = 0;
        uint32_t age = 0;
        std::array<double, kModes> c{}, r2{}, y1{}, y2{};
        double kC = 0.0, kR2 = 0.0, kY1 = 0.0, kY2 = 0.0;
        double clickAmp = 0.0;
        double dampScale = 1.0, panL = 0.5, panR = 0.5, energy = 0.0;
    };
    std::array<Voice, kMaxVoices> voices;
    uint32_t serial = 0;
    BiquadSec hp;
    double hpSr = 0.0;
    FastRng rng;

    void reset() { for (auto &v : voices) { v.active = false; v.gate = false; } hp.reset(); }

    void noteOn(int note, double vel, double mal, double sr) {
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
            const double decDb = kDecDb[m] * std::pow(kDecOct[m], oct);
            const double tau = 8.6858896 / std::max(1.0, decDb);
            const double r = std::exp(-invSr / tau);
            const double w = kTwoPi * fn * invSr;
            v->c[m] = 2.0 * r * std::cos(w);
            v->r2[m] = r * r;

            double db = kLvlDb[m] + kLvlOct[m] * oct + kLvlOct2[m] * oct * oct + kLvlBrass[m] * brass;
            if (m > 0 && db > 6.0) db = 6.0;
            const double amp = dbToLin(db) * dynGain * 0.28;
            v->y1[m] = amp * std::sin(w);
            v->y2[m] = 0.0;
        }

        const double kr = std::exp(-invSr / 0.004);
        const double kw = kTwoPi * 3200.0 * invSr;
        v->kC = 2.0 * kr * std::cos(kw);
        v->kR2 = kr * kr;
        v->kY1 = 0.14 * (0.3 + 0.7 * mal) * dynGain * std::sin(kw);
        v->kY2 = 0.0;
        v->clickAmp = 0.12 * (0.2 + 0.8 * mal) * dynGain;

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
        const double rMix = np > 2 ? p[2] : 0.36;
        const double lvl = np > 3 ? p[3] : 0.48;

        if (std::abs(hpSr - sr) >= 1.0) { hpSr = sr; hp = BiquadSec::highpass(300.0, 0.707, sr); }
        const double invSr = 1.0 / sr;
        const double dampMul = std::exp(-invSr * (dmp * 28.0));
        const double clickDec = std::exp(-invSr / 0.00035);

        uint32_t mi = 0;
        for (uint32_t i = 0; i < frames; ++i) {
            while (mi < midiCount) {
                const uint32_t o = mi * 8;
                const uint32_t off = static_cast<uint32_t>(midi[o]) | (static_cast<uint32_t>(midi[o + 1]) << 8);
                if (off > i) break;
                const uint8_t st = midi[o + 3] & 0xF0;
                const int n = midi[o + 4], vel = midi[o + 5];
                if (st == 0x90 && vel > 0) noteOn(n, vel / 127.0, mal, sr);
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
                if (v.clickAmp > 1e-4) { s += rng.next() * v.clickAmp; v.clickAmp *= clickDec; }
                const double out = s * v.dampScale;
                v.energy = v.energy * 0.9985 + std::abs(out) * 0.0015;
                if (v.energy < 1e-5 || v.dampScale < 1e-4) { v.active = false; continue; }
                mixL += out * v.panL;
                mixR += out * v.panR;
            }

            hp.tick(mixL, mixR);
            double rL = 0.0, rR = 0.0;
            room.tick(mixL, mixR, rMix, rL, rR);
            outL[i] = static_cast<float>(std::tanh(rL * lvl));
            outR[i] = static_cast<float>(std::tanh(rR * lvl));
        }
    }
};

// ── 3: Orchestral Timpani (6-drum, 8 Bessel modes + TIMPANI_VOICE EQ) ─

struct TimpaniEngine {
    static constexpr int kMaxDrums = 6;
    static constexpr int kModes = 8;
    static constexpr double kRatio[kModes] = { 0.84, 1.00, 1.47, 1.94, 2.42, 2.90, 2.29, 2.68 };
    static constexpr double kTau[kModes]   = { 0.20, 2.60, 1.75, 1.15, 0.74, 0.45, 0.38, 0.28 };
    static constexpr double kWt[kModes]    = { 0.34, 1.00, 0.56, 0.34, 0.20, 0.12, 0.10, 0.08 };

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
    BiquadSec eqPeak, eqShelf;
    double eqSr = 0.0;
    FastRng rng;

    void reset() { for (auto &d : drums) { d.active = false; d.gate = false; } eqPeak.reset(); eqShelf.reset(); }

    void noteOn(int note, double vel, double mal, double stSpot, double sr) {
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
        d->glide = 0.012 * vel * vel;
        d->thump = (0.18 + 0.82 * vel) * mal * 0.16;

        const double invSr = 1.0 / sr;
        const double dyn = 0.22 + 0.78 * std::pow(vel, 0.85);
        for (int m = 0; m < kModes; ++m) {
            const double radial = (m == 0)
                ? std::max(0.08, 1.0 - stSpot * 1.15)
                : std::sin(std::min(1.0, stSpot * 1.25) * kPi * 0.85);
            const double bright = std::pow(mal, m * 0.38) * (0.45 + 0.55 * vel);
            d->amp[m] = kWt[m] * radial * bright * dyn * 0.30;
            d->dec[m] = std::exp(-invSr / kTau[m]);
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
        const double dmp = np > 2 ? p[2] : 0.12;
        const double rMix = np > 3 ? p[3] : 0.4;
        const double lvl = np > 4 ? p[4] : 0.52;

        if (std::abs(eqSr - sr) >= 1.0) {
            eqSr = sr;
            // TIMPANI_VOICE fitted colour (timpani.ts: f1=923.1, q1=0.995, g1=11.88, shelfF=5227, shelfG=3.13)
            eqPeak = BiquadSec::peaking(923.1, 0.995, 6.5, sr);
            eqShelf = BiquadSec::highShelf(5227.0, 3.13, sr, 0.707);
        }
        const double invSr = 1.0 / sr;
        const double glideDec = std::exp(-invSr / 0.045);
        const double thumpDec = std::exp(-invSr / 0.010);
        const double dampMul = std::exp(-invSr * (dmp * 18.0));

        uint32_t mi = 0;
        for (uint32_t i = 0; i < frames; ++i) {
            while (mi < midiCount) {
                const uint32_t o = mi * 8;
                const uint32_t off = static_cast<uint32_t>(midi[o]) | (static_cast<uint32_t>(midi[o + 1]) << 8);
                if (off > i) break;
                const uint8_t st = midi[o + 3] & 0xF0;
                const int n = midi[o + 4], vel = midi[o + 5];
                if (st == 0x90 && vel > 0) noteOn(n, vel / 127.0, mal, stSpot, sr);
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
                if (d.thump > 1e-4) { s += rng.next() * d.thump; d.thump *= thumpDec; }
                const double out = s * d.dampScale;
                if (maxA < 1e-4 || d.dampScale < 1e-4) { d.active = false; continue; }
                mixL += out * d.panL;
                mixR += out * d.panR;
            }

            eqPeak.tick(mixL, mixR);
            eqShelf.tick(mixL, mixR);
            double rL = 0.0, rR = 0.0;
            room.tick(mixL, mixR, rMix, rL, rR);
            outL[i] = static_cast<float>(std::tanh(rL * lvl));
            outR[i] = static_cast<float>(std::tanh(rR * lvl));
        }
    }
};

// ── 4: Bowed Strings (Violin / Viola / Cello / Double Bass) ───────────

struct BowedEngine {
    static constexpr int kMaxVoices = 6;
    static constexpr int kMaxDelay = 2048;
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
    std::array<double, 4> mY1{}, mY2{};
    BiquadSec bridgeHill, hfRoll;
    double eqSr = 0.0; int eqType = -1;
    FastRng rng;

    void reset() {
        for (auto &v : voices) { v.active = false; v.gate = false; v.nutBuf.fill(0.0f); v.brgBuf.fill(0.0f); }
        mY1.fill(0.0); mY2.fill(0.0);
        bridgeHill.reset(); hfRoll.reset();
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
        // 0=Violin, 1=Viola, 2=Cello, 3=Double Bass
        const int instType = static_cast<int>(clampd(std::round(np > 0 ? p[0] : 0.0), 0.0, 3.0));
        const double beta = np > 1 ? p[1] : 0.12;
        const double force = np > 2 ? p[2] : 0.58;
        const double vibCents = np > 3 ? p[3] : 12.0;
        const double bodyDamp = np > 4 ? p[4] : 1.0;
        const double rMix = np > 5 ? p[5] : 0.38;
        const double lvl = np > 6 ? p[6] : 0.44;

        if (std::abs(eqSr - sr) >= 1.0 || eqType != instType) {
            eqSr = sr; eqType = instType;
            static constexpr double kHillF[4] = { 2600.0, 1850.0, 1050.0, 460.0 };
            static constexpr double kRollF[4] = { 6500.0, 4800.0, 3200.0, 1600.0 };
            bridgeHill = BiquadSec::peaking(kHillF[instType], 1.2, 5.5, sr);
            hfRoll = BiquadSec::highShelf(kRollF[instType], -8.0, sr, 0.7);
        }

        const double invSr = 1.0 / sr;
        const double vibInc = 5.4 * invSr;
        const double atkC = 1.0 - std::exp(-invSr / (instType >= 2 ? 0.11 : 0.07));
        const double relC = std::exp(-invSr / 0.22);

        static constexpr double kBody[4][4] = {
            { 275.0, 395.0, 460.0, 535.0 }, // Violin
            { 230.0, 330.0, 390.0, 465.0 }, // Viola
            { 102.0, 142.0, 178.0, 218.0 }, // Cello
            {  62.0,  92.0, 118.0, 148.0 }  // Double Bass
        };
        double bC[4], bR2[4];
        for (int m = 0; m < 4; ++m) {
            const double f = kBody[instType][m];
            const double r = std::exp(-kPi * (f * 0.13 * clampd(bodyDamp, 0.4, 2.5)) * invSr);
            bC[m] = 2.0 * r * std::cos(kTwoPi * f * invSr);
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

                const double totalDelay = clampd(sr / std::max(32.0, fMod) - 1.38, 8.0, kMaxDelay - 8.0);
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

            double sigL = brgSumL * 0.32 + bodyL;
            double sigR = brgSumR * 0.32 + bodyR;
            bridgeHill.tick(sigL, sigR);
            hfRoll.tick(sigL, sigR);

            double rL = 0.0, rR = 0.0;
            room.tick(sigL, sigR, rMix, rL, rR);
            outL[i] = static_cast<float>(std::tanh(rL * lvl));
            outR[i] = static_cast<float>(std::tanh(rR * lvl));
        }
    }
};

// ── 5: Concert Flute (6-voice air-jet waveguide + tongued onset + radiation EQ) ──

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
    BiquadSec eqWarm, eqAir;
    double eqSr = 0.0;
    FastRng rng;

    void reset() {
        for (auto &v : voices) { v.active = false; v.gate = false; v.boreBuf.fill(0.0f); v.jetBuf.fill(0.0f); }
        eqWarm.reset(); eqAir.reset();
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
        const double vDepth = np > 3 ? p[3] : 0.06;
        const double rMix = np > 4 ? p[4] : 0.38;
        const double lvl = np > 5 ? p[5] : 0.44;

        if (std::abs(eqSr - sr) >= 1.0) {
            eqSr = sr;
            eqWarm = BiquadSec::peaking(1100.0, 1.1, 3.0, sr);
            eqAir = BiquadSec::highShelf(4500.0, -5.0, sr, 0.7);
        }
        const double invSr = 1.0 / sr;
        const double vInc = 4.9 * invSr;
        const double atkC = 1.0 - std::exp(-invSr / 0.028);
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

                const double tongueBoost = 1.0 + 0.35 * std::exp(-v.noteAge / 0.025);
                const double pBreath = v.breathEnv * brScale * tongueBoost * (0.68 + 0.32 * v.vel) * (1.0 + vib);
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

            eqWarm.tick(mixL, mixR);
            eqAir.tick(mixL, mixR);
            double rL = 0.0, rR = 0.0;
            room.tick(mixL, mixR, rMix, rL, rR);
            outL[i] = static_cast<float>(std::tanh(rL * lvl));
            outR[i] = static_cast<float>(std::tanh(rR * lvl));
        }
    }
};

// ── 6: Bb Clarinet (6-voice single-reed + quarter-wave bore + radiation EQ) ──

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
    BiquadSec eqBody, eqDark;
    double eqSr = 0.0;
    FastRng rng;

    void reset() {
        for (auto &v : voices) { v.active = false; v.gate = false; v.boreBuf.fill(0.0f); }
        eqBody.reset(); eqDark.reset();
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
        const double nAmt = np > 2 ? p[2] : 0.025;
        const double vDepth = np > 3 ? p[3] : 0.01;
        const double rMix = np > 4 ? p[4] : 0.35;
        const double lvl = np > 5 ? p[5] : 0.48;

        if (std::abs(eqSr - sr) >= 1.0) {
            eqSr = sr;
            eqBody = BiquadSec::peaking(1450.0, 1.0, 3.5, sr);
            eqDark = BiquadSec::highShelf(3800.0, -6.5, sr, 0.7);
        }
        const double invSr = 1.0 / sr;
        const double lpCoef = clampd(1.0 - std::exp(-kTwoPi * 1550.0 * invSr), 0.05, 0.85);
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

            eqBody.tick(mixL, mixR);
            eqDark.tick(mixL, mixR);
            double rL = 0.0, rR = 0.0;
            room.tick(mixL, mixR, rMix, rL, rR);
            outL[i] = static_cast<float>(std::tanh(rL * lvl));
            outR[i] = static_cast<float>(std::tanh(rR * lvl));
        }
    }
};

// ── 7: Orchestral Brass (Trumpet / French Horn / Trombone / Tuba) ─────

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
        // 0=Trumpet, 1=French Horn, 2=Trombone, 3=Tuba
        const int instType = static_cast<int>(clampd(std::round(np > 0 ? p[0] : 0.0), 0.0, 3.0));
        const double brScale = np > 1 ? p[1] : 0.9;
        const double brightParam = np > 2 ? p[2] : 1.0;
        const double vibCt = np > 3 ? p[3] : 6.0;
        const double rMix = np > 4 ? p[4] : 0.38;
        const double lvl = np > 5 ? p[5] : 0.48;

        static constexpr double kBaseFc[4]   = { 2400.0, 1250.0, 1650.0, 720.0 };
        static constexpr double kFormF[4]    = { 1350.0,  480.0,  720.0, 280.0 };
        static constexpr double kSteep[4]    = {   1.30,   0.82,   1.12,  0.75 };
        static constexpr double kAtkSec[4]   = {  0.026,  0.048,  0.036, 0.055 };

        const double invSr = 1.0 / sr;
        const double baseFc = kBaseFc[instType] * clampd(brightParam, 0.35, 2.2);
        const double atkC = 1.0 - std::exp(-invSr / kAtkSec[instType]);
        const double brAtkC = 1.0 - std::exp(-invSr / (kAtkSec[instType] * 2.1));
        const double relC = std::exp(-invSr / 0.075);
        const double fFormC = std::min(0.8, 2.0 * std::sin(kPi * kFormF[instType] * invSr));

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
                const double lipWave = std::sin(w + kSteep[instType] * dyn * std::sin(w)) * 0.62 + saw * (0.28 + 0.24 * dyn);
                const double breathNoise = rng.next() * 0.018 * v.env * (1.0 + 1.5 * std::exp(-v.noteAge / 0.035));
                const double src = lipWave + breathNoise;

                const double fc = clampd(baseFc * (0.28 + 0.95 * dyn), 180.0, sr * 0.42);
                const double a = 1.0 - std::exp(-kTwoPi * fc * invSr);
                v.lp1 += a * (src - v.lp1);
                v.lp2 += a * (v.lp1 - v.lp2);

                v.bp1 += fFormC * (v.lp2 - v.bp2 - 0.65 * v.bp1);
                v.bp2 += fFormC * v.bp1;

                const double s = (v.lp2 * 0.78 + v.bp1 * 0.40) * v.env * (0.45 + 0.55 * v.vel);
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
