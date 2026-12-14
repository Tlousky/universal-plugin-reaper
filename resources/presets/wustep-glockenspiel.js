// Orchestral Glockenspiel — native C++17 12-voice GLOCK_VOICE modal bars + 16-line Hall Room
// Adapted from wustep/instruments (packages/engine/src/core/glockenspiel.ts, post.ts)
// Original work Copyright (c) 2026 Stephen Wu — MIT License
// Source: https://github.com/wustep/instruments

const mallet = param("Mallet", { min: 0, max: 1, default: 0.55 });
const damp = param("Damp on Off", { min: 0, max: 1, default: 0.08 });
const shimmer = param("Overtone Mix", { min: 0.2, max: 1.5, default: 1.0 });
const ring = param("Ring Time", { min: 0.4, max: 2.0, default: 1.0 });
const roomMix = param("Room", { min: 0, max: 0.75, default: 0.36 });
const level = param("Level", { min: 0, max: 0.8, default: 0.46 });

function processBlock(inputs, outputs, frames, midi, midiCount) {
  __nativeAcoustic(2, frames, midiCount,
    mallet.value, damp.value, shimmer.value, ring.value, roomMix.value, level.value);
}
