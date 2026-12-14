// Concert Flute — native C++17 6-voice air-jet waveguide bore + 16-line Hall Room
// Adapted from wustep/instruments (packages/engine/src/core/flute.ts, post.ts)
// Original work Copyright (c) 2026 Stephen Wu — MIT License
// Source: https://github.com/wustep/instruments

const breath = param("Breath", { min: 0.4, max: 1.5, default: 0.95 });
const embouchure = param("Embouchure", { min: 0.65, max: 1.45, default: 1.0 });
const noiseAmt = param("Air Noise", { min: 0, max: 0.25, default: 0.06 });
const vibDepth = param("Vibrato", { min: 0, max: 0.16, default: 0.05 });
const vibRate = param("Vib Rate", { min: 3.5, max: 7.0, default: 4.9, unit: "Hz" });
const roomMix = param("Room", { min: 0, max: 0.75, default: 0.38 });
const level = param("Level", { min: 0, max: 0.8, default: 0.42 });

function processBlock(inputs, outputs, frames, midi, midiCount) {
  __nativeAcoustic(5, frames, midiCount,
    breath.value, embouchure.value, noiseAmt.value,
    vibDepth.value, vibRate.value, roomMix.value, level.value);
}
