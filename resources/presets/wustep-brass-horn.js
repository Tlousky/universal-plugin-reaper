// Orchestral Brass (Trumpet & French Horn) — native C++17 6-voice lip-brass + bell formant + 16-line Hall Room
// Adapted from wustep/instruments (packages/engine/src/core/brass.ts, lipcone.ts, post.ts)
// Original work Copyright (c) 2026 Stephen Wu — MIT License
// Source: https://github.com/wustep/instruments

const brassType = param("Instrument", { min: 0, max: 1, default: 0, step: 1, choices: ["Trumpet", "French Horn"] });
const breath = param("Breath", { min: 0.3, max: 1.3, default: 0.9 });
const bellBright = param("Bell Bright", { min: 700, max: 5200, default: 2100, unit: "Hz", curve: "log" });
const vibDepth = param("Vibrato", { min: 0, max: 20, default: 6, unit: "ct" });
const roomMix = param("Room", { min: 0, max: 0.75, default: 0.38 });
const level = param("Level", { min: 0, max: 0.85, default: 0.48 });

function processBlock(inputs, outputs, frames, midi, midiCount) {
  __nativeAcoustic(7, frames, midiCount,
    brassType.value, breath.value, bellBright.value,
    vibDepth.value, roomMix.value, level.value);
}
