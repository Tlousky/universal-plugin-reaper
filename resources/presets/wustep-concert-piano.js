// Concert Grand Piano — waveguide strings + nonlinear felt hammer + soundboard
// Adapted from wustep/instruments (packages/engine/src/core/piano-core.ts, voice.ts, soundboard.ts)
// Original work Copyright (c) 2026 Stephen Wu — MIT License
// Source: https://github.com/wustep/instruments

const hardness = param("Hammer Felt", { min: 0.2, max: 1.0, default: 0.62 });
const unisonDetune = param("Unison", { min: 0, max: 6, default: 1.4, unit: "ct" });
const brightness = param("Lid Open", { min: 0.15, max: 1.0, default: 0.78 });
const decayTime = param("Sustain", { min: 0.4, max: 4.5, default: 2.2, unit: "s", curve: "log" });
const damperRate = param("Damper", { min: 0.03, max: 0.6, default: 0.14, unit: "s", curve: "log" });
const bodyMix = param("Soundboard", { min: 0, max: 0.6, default: 0.28 });
const level = param("Level", { min: 0, max: 0.8, default: 0.45 });

const MAX_VOICES = 6;
const MAX_DELAY = 2048;
const voices = Array.from({ length: MAX_VOICES }, () => ({
  active: false, gate: false, note: 0, age: 0,
  bufA: new Float32Array(MAX_DELAY), bufB: new Float32Array(MAX_DELAY),
  idxA: 0, idxB: 0, lenA: 100, lenB: 100, fracA: 0, fracB: 0,
  lpA: 0, lpB: 0, apA: 0, apB: 0,
  hPos: 0, hVel: 0, hContact: false,
  env: 0, panL: 0.5, panR: 0.5, energy: 0
}));
let serial = 0;

// 3 modal soundboard resonances (Hz, Q)
let sb1y1 = 0, sb1y2 = 0, sb2y1 = 0, sb2y2 = 0, sb3y1 = 0, sb3y2 = 0;

function allocVoice(note, vel, detCt, hard) {
  let v = voices.find(x => !x.active) || voices.reduce((a, b) => a.age < b.age ? a : b);
  v.active = true; v.gate = true; v.note = note; v.age = ++serial;
  const f0 = 440 * Math.pow(2, (note - 69) / 12);
  const f1 = f0 * Math.pow(2, detCt / 1200);
  const dA = clamp(sampleRate / f0 - 0.5, 4, MAX_DELAY - 4);
  const dB = clamp(sampleRate / f1 - 0.5, 4, MAX_DELAY - 4);
  v.lenA = Math.floor(dA); v.fracA = dA - v.lenA;
  v.lenB = Math.floor(dB); v.fracB = dB - v.lenB;
  v.idxA = 0; v.idxB = 0;
  v.lpA = 0; v.lpB = 0; v.apA = 0; v.apB = 0;
  v.bufA.fill(0, 0, v.lenA + 3);
  v.bufB.fill(0, 0, v.lenB + 3);
  // Stulov nonlinear felt hammer initial state
  v.hPos = 0.0001;
  v.hVel = (0.25 + 2.4 * Math.pow(vel, 1.35)) * (0.65 + 0.6 * hard);
  v.hContact = true;
  v.env = 1.0;
  v.energy = 1.0;
  const pan = clamp((note - 36) / 60, 0.15, 0.85);
  v.panL = Math.cos(pan * Math.PI * 0.5);
  v.panR = Math.sin(pan * Math.PI * 0.5);
}

function processBlock(inputs, outputs, frames, midi, midiCount) {
  const outL = outputs[0], outR = outputs[1];
  const sr = sampleRate, invSr = 1 / sr;
  const hard = hardness.value;
  const det = unisonDetune.value;
  const bright = brightness.value;
  const lpCoef = clamp(0.18 + 0.72 * bright, 0.15, 0.92);
  const baseDecay = Math.exp(-invSr / Math.max(0.2, decayTime.value));
  const dampDecay = Math.exp(-invSr / Math.max(0.015, damperRate.value));
  const sbAmt = bodyMix.value;
  const lvl = level.value * 0.42;

  // Soundboard modal resonators at 118 Hz, 265 Hz, 540 Hz
  const r1 = Math.exp(-Math.PI * 18 * invSr), c1 = 2 * r1 * Math.cos(2 * Math.PI * 118 * invSr), r1sq = r1 * r1;
  const r2 = Math.exp(-Math.PI * 28 * invSr), c2 = 2 * r2 * Math.cos(2 * Math.PI * 265 * invSr), r2sq = r2 * r2;
  const r3 = Math.exp(-Math.PI * 45 * invSr), c3 = 2 * r3 * Math.cos(2 * Math.PI * 540 * invSr), r3sq = r3 * r3;

  const hStiff = 180000 * (0.3 + 2.2 * hard * hard);
  const hMassInv = 1 / (0.0085 - 0.0025 * hard);

  let mi = 0;
  for (let i = 0; i < frames; i++) {
    while (mi < midiCount) {
      const o = mi * 8;
      if ((midi[o] | (midi[o + 1] << 8)) > i) break;
      const st = midi[o + 3] & 0xF0, n = midi[o + 4], vel = midi[o + 5];
      if (st === 0x90 && vel > 0) allocVoice(n, vel / 127, det, hard);
      else if (st === 0x80 || (st === 0x90 && vel === 0)) {
        for (let k = 0; k < MAX_VOICES; k++) {
          if (voices[k].active && voices[k].note === n) voices[k].gate = false;
        }
      }
      mi++;
    }

    let mixL = 0, mixR = 0, bridgeSum = 0;
    for (let k = 0; k < MAX_VOICES; k++) {
      const v = voices[k];
      if (!v.active) continue;

      const lA = v.lenA, lB = v.lenB;
      const rA0 = (v.idxA - lA + MAX_DELAY) & (MAX_DELAY - 1);
      const rA1 = (rA0 - 1 + MAX_DELAY) & (MAX_DELAY - 1);
      const sA = v.bufA[rA0] + v.fracA * (v.bufA[rA1] - v.bufA[rA0]);

      const rB0 = (v.idxB - lB + MAX_DELAY) & (MAX_DELAY - 1);
      const rB1 = (rB0 - 1 + MAX_DELAY) & (MAX_DELAY - 1);
      const sB = v.bufB[rB0] + v.fracB * (v.bufB[rB1] - v.bufB[rB0]);

      // Nonlinear felt hammer contact force F = K * delta^2.2
      let fHammer = 0;
      if (v.hContact) {
        const sAvg = 0.5 * (sA + sB);
        const comp = v.hPos - sAvg * 0.002;
        if (comp > 0) {
          fHammer = hStiff * comp * comp * Math.sqrt(comp);
          if (fHammer > 120) fHammer = 120;
          v.hVel -= fHammer * hMassInv * invSr;
          v.hPos += v.hVel * invSr;
        } else {
          v.hContact = false;
        }
      }

      // Pitch-dependent loop damping (higher strings decay faster)
      const noteFactor = 1 - clamp((v.note - 21) / 88, 0, 1) * 0.0022;
      const loss = (v.gate ? 0.9985 : 0.965) * noteFactor;

      v.lpA += lpCoef * (sA - v.lpA);
      v.lpB += lpCoef * (sB - v.lpB);

      const exc = fHammer * 0.018;
      const wA = v.lpA * loss + exc;
      const wB = v.lpB * loss + exc * 0.96;

      v.bufA[v.idxA] = wA;
      v.bufB[v.idxB] = wB;
      v.idxA = (v.idxA + 1) & (MAX_DELAY - 1);
      v.idxB = (v.idxB + 1) & (MAX_DELAY - 1);

      v.env *= v.gate ? baseDecay : dampDecay;
      const out = (wA + wB) * 0.5 * v.env;
      v.energy = v.energy * 0.998 + Math.abs(out) * 0.002;
      if (!v.hContact && (v.env < 1e-4 || v.energy < 1e-5)) {
        v.active = false;
        continue;
      }

      mixL += out * v.panL;
      mixR += out * v.panR;
      bridgeSum += out;
    }

    // Modal soundboard coupling (scaled for unit-peak resonant gain)
    const b1 = c1 * sb1y1 - r1sq * sb1y2 + bridgeSum * 0.0005;
    sb1y2 = sb1y1; sb1y1 = b1;
    const b2 = c2 * sb2y1 - r2sq * sb2y2 + bridgeSum * 0.0006;
    sb2y2 = sb2y1; sb2y1 = b2;
    const b3 = c3 * sb3y1 - r3sq * sb3y2 + bridgeSum * 0.0008;
    sb3y2 = sb3y1; sb3y1 = b3;
    const board = (b1 + b2 + b3) * sbAmt;

    outL[i] = Math.tanh((mixL * 1.15 + board * 0.95) * lvl);
    outR[i] = Math.tanh((mixR * 1.15 + board * 1.05) * lvl);
  }
}
