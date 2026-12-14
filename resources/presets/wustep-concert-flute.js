// Concert Flute — 6-voice air-jet waveguide bore + tongued onset + radiation EQ + 16-line Room
// Adapted from wustep/instruments (packages/engine/src/core/flute.ts, post.ts)
// Original work Copyright (c) 2026 Stephen Wu — MIT License
// Source: https://github.com/wustep/instruments

const breath = param("Breath", { min: 0.4, max: 1.5, default: 0.95 });
const embouchure = param("Embouchure", { min: 0.65, max: 1.45, default: 1.0 });
const noise = param("Air Noise", { min: 0.0, max: 0.25, default: 0.06 });
const vibrato = param("Vibrato", { min: 0.0, max: 0.16, default: 0.06 });
const room = param("Room", { min: 0.0, max: 0.85, default: 0.38 });
const volume = param("Volume", { min: 0.0, max: 1.0, default: 0.44 });

function processBlock(inputs, outputs, frames, midi, midiCount) {
  __nativeAcoustic(5, frames, midiCount,
    breath.value, embouchure.value, noise.value,
    vibrato.value, room.value, volume.value);
}
