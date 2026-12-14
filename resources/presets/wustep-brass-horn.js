// Orchestral Brass (Trumpet, French Horn, Trombone, Tuba) — 6-voice lip-brass + bell formant + 16-line Room
// Adapted from wustep/instruments (packages/engine/src/core/brass.ts, horn.ts, trombone.ts, tuba.ts, post.ts)
// Original work Copyright (c) 2026 Stephen Wu — MIT License
// Source: https://github.com/wustep/instruments

const inst = param("Instrument", { min: 0, max: 3, default: 0, step: 1, choices: ["Trumpet", "French Horn", "Trombone", "Tuba"] });
const breath = param("Breath", { min: 0.3, max: 1.3, default: 0.9 });
const lipBright = param("Lip Bright", { min: 0.4, max: 2.0, default: 1.0 });
const vibrato = param("Vibrato", { min: 0, max: 20, default: 6, unit: "ct" });
const room = param("Room", { min: 0.0, max: 0.85, default: 0.38 });
const volume = param("Volume", { min: 0.0, max: 1.0, default: 0.48 });

function processBlock(inputs, outputs, frames, midi, midiCount) {
  __nativeAcoustic(7, frames, midiCount,
    inst.value, breath.value, lipBright.value,
    vibrato.value, room.value, volume.value);
}
