// Bb Clarinet — 6-voice single-reed valve + quarter-wave cylindrical bore + radiation EQ + 16-line Room
// Adapted from wustep/instruments (packages/engine/src/core/clarinet.ts, post.ts)
// Original work Copyright (c) 2026 Stephen Wu — MIT License
// Source: https://github.com/wustep/instruments

const breath = param("Breath", { min: 0.45, max: 1.15, default: 0.78 });
const embouchure = param("Embouchure", { min: 0.2, max: 0.75, default: 0.42 });
const noise = param("Air Noise", { min: 0.0, max: 0.15, default: 0.025 });
const vibrato = param("Vibrato", { min: 0.0, max: 0.08, default: 0.01 });
const room = param("Room", { min: 0.0, max: 0.85, default: 0.35 });
const volume = param("Volume", { min: 0.0, max: 1.0, default: 0.48 });

function processBlock(inputs, outputs, frames, midi, midiCount) {
  __nativeAcoustic(6, frames, midiCount,
    breath.value, embouchure.value, noise.value,
    vibrato.value, room.value, volume.value);
}
