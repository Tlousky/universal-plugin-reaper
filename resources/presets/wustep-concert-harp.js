// Concert Pedal Harp — 12-voice dual-polarization stiff-string modal bank + soundbox + 16-line Room
// Adapted from wustep/instruments (packages/engine/src/core/harp.ts, post.ts)
// Original work Copyright (c) 2026 Stephen Wu — MIT License
// Source: https://github.com/wustep/instruments

const pluck = param("Pluck Point", { min: 0.08, max: 0.5, default: 0.24 });
const finger = param("Finger", { min: 0.4, max: 1.8, default: 0.85 });
const damp = param("Damp", { min: 0.0, max: 1.0, default: 0.12 });
const resonance = param("Resonance", { min: 0.0, max: 1.0, default: 0.40 });
const room = param("Room", { min: 0.0, max: 0.85, default: 0.36 });
const volume = param("Volume", { min: 0.0, max: 1.0, default: 0.52 });

function processBlock(inputs, outputs, frames, midi, midiCount) {
  __nativeAcoustic(1, frames, midiCount,
    pluck.value, finger.value, damp.value, resonance.value, room.value, volume.value);
}
