// Bowed Violin & Cello — native C++17 6-voice stick-slip waveguide + 4-mode body + 16-line Hall Room
// Adapted from wustep/instruments (packages/engine/src/core/bowed.ts, post.ts)
// Original work Copyright (c) 2026 Stephen Wu — MIT License
// Source: https://github.com/wustep/instruments

const bodyType = param("Instrument", { min: 0, max: 1, default: 0, step: 1, choices: ["Violin", "Cello"] });
const bowPos = param("Bow Position", { min: 0.05, max: 0.24, default: 0.12 });
const bowForce = param("Bow Pressure", { min: 0.2, max: 1.0, default: 0.58 });
const vibDepth = param("Vibrato", { min: 0, max: 35, default: 12, unit: "ct" });
const vibRate = param("Vib Rate", { min: 3.5, max: 7.5, default: 5.4, unit: "Hz" });
const attack = param("Bow Attack", { min: 0.02, max: 0.35, default: 0.08, unit: "s", curve: "log" });
const release = param("Release", { min: 0.05, max: 0.8, default: 0.22, unit: "s", curve: "log" });
const roomMix = param("Room", { min: 0, max: 0.75, default: 0.38 });
const level = param("Level", { min: 0, max: 0.8, default: 0.44 });

function processBlock(inputs, outputs, frames, midi, midiCount) {
  __nativeAcoustic(4, frames, midiCount,
    bodyType.value, bowPos.value, bowForce.value, vibDepth.value,
    vibRate.value, attack.value, release.value, roomMix.value, level.value);
}
