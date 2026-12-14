// Orchestral Timpani — 6-drum 8-mode air-loaded Mylar membrane + TIMPANI_VOICE EQ + 16-line Room
// Adapted from wustep/instruments (packages/engine/src/core/timpani.ts, post.ts)
// Original work Copyright (c) 2026 Stephen Wu — MIT License
// Source: https://github.com/wustep/instruments

const mallet = param("Mallet", { min: 0.3, max: 1.6, default: 0.85 });
const spot = param("Strike Spot", { min: 0.2, max: 0.85, default: 0.63 });
const damp = param("Damp", { min: 0.0, max: 1.0, default: 0.12 });
const room = param("Room", { min: 0.0, max: 0.85, default: 0.40 });
const volume = param("Volume", { min: 0.0, max: 1.0, default: 0.52 });

function processBlock(inputs, outputs, frames, midi, midiCount) {
  __nativeAcoustic(3, frames, midiCount,
    mallet.value, spot.value, damp.value, room.value, volume.value);
}
