// Orchestral Timpani — native C++17 6-drum 8-mode air-loaded Mylar membrane + 16-line Hall Room
// Adapted from wustep/instruments (packages/engine/src/core/timpani.ts, post.ts)
// Original work Copyright (c) 2026 Stephen Wu — MIT License
// Source: https://github.com/wustep/instruments

const mallet = param("Mallet Felt", { min: 0.2, max: 1.5, default: 0.85 });
const spot = param("Strike Spot", { min: 0.2, max: 0.85, default: 0.63 });
const stretchAmt = param("Pitch Glide", { min: 0, max: 1.5, default: 0.8 });
const damp = param("Damp on Off", { min: 0, max: 1, default: 0.12 });
const decayScale = param("Resonance", { min: 0.4, max: 2.0, default: 1.0 });
const roomMix = param("Room", { min: 0, max: 0.75, default: 0.4 });
const level = param("Level", { min: 0, max: 0.85, default: 0.52 });

function processBlock(inputs, outputs, frames, midi, midiCount) {
  __nativeAcoustic(3, frames, midiCount,
    mallet.value, spot.value, stretchAmt.value,
    damp.value, decayScale.value, roomMix.value, level.value);
}
