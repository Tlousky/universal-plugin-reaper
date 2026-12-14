// Concert Pedal Harp — native C++17 12-voice 14-partial stiff-string modal bank + 16-line Hall Room
// Adapted from wustep/instruments (packages/engine/src/core/harp.ts, post.ts)
// Original work Copyright (c) 2026 Stephen Wu — MIT License
// Source: https://github.com/wustep/instruments

const pluckPos = param("Pluck Point", { min: 0.08, max: 0.5, default: 0.24 });
const fingerBright = param("Finger", { min: 0.3, max: 1.5, default: 0.85 });
const stiffness = param("String Stiff", { min: 0.00002, max: 0.0012, default: 0.00018, curve: "log" });
const dampAmt = param("Damp on Off", { min: 0, max: 1, default: 0.15 });
const boardWarmth = param("Soundboard", { min: 0, max: 0.8, default: 0.35 });
const roomMix = param("Room", { min: 0, max: 0.75, default: 0.38 });
const level = param("Level", { min: 0, max: 0.8, default: 0.48 });

function processBlock(inputs, outputs, frames, midi, midiCount) {
  __nativeAcoustic(1, frames, midiCount,
    pluckPos.value, fingerBright.value, stiffness.value,
    dampAmt.value, boardWarmth.value, roomMix.value, level.value);
}
