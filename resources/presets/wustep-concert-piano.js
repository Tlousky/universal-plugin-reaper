// Concert Grand Piano — native C++17 waveguide strings + 6-mode soundboard + 16-line Hall Room
// Adapted from wustep/instruments (packages/engine/src/core/piano-core.ts, voice.ts, soundboard.ts, post.ts)
// Original work Copyright (c) 2026 Stephen Wu — MIT License
// Source: https://github.com/wustep/instruments

const hardness = param("Hammer Felt", { min: 0.2, max: 1.0, default: 0.65 });
const unisonDetune = param("Unison", { min: 0, max: 6, default: 1.4, unit: "ct" });
const brightness = param("Lid Open", { min: 0.15, max: 1.0, default: 0.78 });
const decayTime = param("Sustain", { min: 0.4, max: 4.5, default: 2.6, unit: "s", curve: "log" });
const damperRate = param("Damper", { min: 0.03, max: 0.6, default: 0.15, unit: "s", curve: "log" });
const roomMix = param("Room", { min: 0, max: 0.75, default: 0.35 });
const level = param("Level", { min: 0, max: 0.85, default: 0.55 });

function processBlock(inputs, outputs, frames, midi, midiCount) {
  __nativeAcoustic(0, frames, midiCount,
    hardness.value, unisonDetune.value, brightness.value,
    decayTime.value, damperRate.value, roomMix.value, level.value);
}
