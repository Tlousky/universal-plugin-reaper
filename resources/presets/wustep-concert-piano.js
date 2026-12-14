// Concert Grand Piano — coupled felt hammer + unison waveguides + 36-mode soundboard + Steinway B EQ + 16-line Room
// Adapted from wustep/instruments (packages/engine/src/core/piano-core.ts, voice.ts, soundboard.ts, calibration-fit.json, post.ts)
// Original work Copyright (c) 2026 Stephen Wu — MIT License
// Source: https://github.com/wustep/instruments

const hammerHardness = param("Hammer Felt", { min: 0.3, max: 2.2, default: 1.0 });
const stringStiffness = param("Stiffness", { min: 0.0, max: 2.5, default: 1.0 });
const unisonDetune = param("Unison Detune", { min: 0.0, max: 6.0, default: 1.0, unit: "ct" });
const boardDamping = param("Board Damp", { min: 0.4, max: 2.5, default: 1.0 });
const sustain = param("Sustain", { min: 0.3, max: 2.5, default: 1.0 });
const lid = param("Lid", { min: 0.0, max: 1.0, default: 1.0 });
const room = param("Room", { min: 0.0, max: 0.85, default: 0.25 });
const volume = param("Volume", { min: 0.0, max: 1.5, default: 1.0 });

function processBlock(inputs, outputs, frames, midi, midiCount) {
  __nativeAcoustic(0, frames, midiCount,
    hammerHardness.value, stringStiffness.value, unisonDetune.value,
    boardDamping.value, sustain.value, lid.value, room.value, volume.value);
}
