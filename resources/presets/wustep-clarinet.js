// Bb Clarinet — native C++17 6-voice single-reed + quarter-wave cylindrical bore + 16-line Hall Room
// Adapted from wustep/instruments (packages/engine/src/core/clarinet.ts, post.ts)
// Original work Copyright (c) 2026 Stephen Wu — MIT License
// Source: https://github.com/wustep/instruments

const breath = param("Breath", { min: 0.45, max: 1.15, default: 0.78 });
const embouchure = param("Reed Stiff", { min: 0.2, max: 0.75, default: 0.42 });
const toneCutoff = param("Tone Holes", { min: 800, max: 3500, default: 1550, unit: "Hz", curve: "log" });
const noiseAmt = param("Breath Noise", { min: 0, max: 0.15, default: 0.025 });
const vibDepth = param("Vibrato", { min: 0, max: 0.08, default: 0.015 });
const roomMix = param("Room", { min: 0, max: 0.75, default: 0.35 });
const level = param("Level", { min: 0, max: 0.8, default: 0.45 });

function processBlock(inputs, outputs, frames, midi, midiCount) {
  __nativeAcoustic(6, frames, midiCount,
    breath.value, embouchure.value, toneCutoff.value,
    noiseAmt.value, vibDepth.value, roomMix.value, level.value);
}
