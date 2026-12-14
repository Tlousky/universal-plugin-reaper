// Bowed Strings (Violin, Viola, Cello, Double Bass) — 6-voice stick-slip waveguide + bridge-hill EQ + 16-line Room
// Adapted from wustep/instruments (packages/engine/src/core/bowed.ts, post.ts)
// Original work Copyright (c) 2026 Stephen Wu — MIT License
// Source: https://github.com/wustep/instruments

const inst = param("Instrument", { min: 0, max: 3, default: 0, step: 1, choices: ["Violin", "Viola", "Cello", "Double Bass"] });
const bowPos = param("Bow Position", { min: 0.05, max: 0.24, default: 0.12 });
const bowForce = param("Bow Pressure", { min: 0.2, max: 1.0, default: 0.58 });
const vibrato = param("Vibrato", { min: 0, max: 35, default: 12, unit: "ct" });
const bodyDamp = param("Body Damp", { min: 0.4, max: 2.2, default: 1.0 });
const room = param("Room", { min: 0.0, max: 0.85, default: 0.38 });
const volume = param("Volume", { min: 0.0, max: 1.0, default: 0.44 });

function processBlock(inputs, outputs, frames, midi, midiCount) {
  __nativeAcoustic(4, frames, midiCount,
    inst.value, bowPos.value, bowForce.value, vibrato.value,
    bodyDamp.value, room.value, volume.value);
}
