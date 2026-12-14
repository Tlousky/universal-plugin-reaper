// Orchestral Glockenspiel — 12-voice GLOCK_VOICE modal bars + mallet click + 300 Hz HPF + 16-line Room
// Adapted from wustep/instruments (packages/engine/src/core/glockenspiel.ts, post.ts)
// Original work Copyright (c) 2026 Stephen Wu — MIT License
// Source: https://github.com/wustep/instruments

const mallet = param("Mallet", { min: 0.0, max: 1.0, default: 0.55 });
const damp = param("Damp", { min: 0.0, max: 1.0, default: 0.08 });
const room = param("Room", { min: 0.0, max: 0.85, default: 0.36 });
const volume = param("Volume", { min: 0.0, max: 1.0, default: 0.48 });

function processBlock(inputs, outputs, frames, midi, midiCount) {
  __nativeAcoustic(2, frames, midiCount,
    mallet.value, damp.value, room.value, volume.value);
}
