// Concert Grand Piano — waveguide strings + bipolar strike-point hammer + soundboard + hall room
// Adapted from wustep/instruments (packages/engine/src/core/piano-core.ts, voice.ts, soundboard.ts, post.ts)
// Original work Copyright (c) 2026 Stephen Wu — MIT License
// Source: https://github.com/wustep/instruments

const hardness = param("Hammer Felt", { min: 0.2, max: 1.0, default: 0.65 });
const unisonDetune = param("Unison", { min: 0, max: 6, default: 1.4, unit: "ct" });
const brightness = param("Lid Open", { min: 0.15, max: 1.0, default: 0.78 });
const decayTime = param("Sustain", { min: 0.4, max: 4.5, default: 2.6, unit: "s", curve: "log" });
const damperRate = param("Damper", { min: 0.03, max: 0.6, default: 0.15, unit: "s", curve: "log" });
const roomMix = param("Room", { min: 0, max: 0.75, default: 0.35 });
const level = param("Level", { min: 0, max: 0.85, default: 0.55 });

const MAX_VOICES = 6;
const MAX_DELAY = 2048;
const voices = Array.from({ length: MAX_VOICES }, () => ({
  active: false, gate: false, note: 0, age: 0,
  bufA: new Float32Array(MAX_DELAY), bufB: new Float32Array(MAX_DELAY),
  idxA: 0, idxB: 0, lenA: 100, lenB: 100, fracA: 0, fracB: 0,
  lpA: 0, lpB: 0, dcXa: 0, dcYa: 0, dcXb: 0, dcYb: 0,
  env: 0, panL: 0.5, panR: 0.5, energy: 0
}));
let serial = 0;

// 3 modal soundboard resonances (118 Hz, 265 Hz, 540 Hz)
let sb1y1 = 0, sb1y2 = 0, sb2y1 = 0, sb2y2 = 0, sb3y1 = 0, sb3y2 = 0;

// 4-line Hadamard FDN concert-hall Room (adapted from post.ts)
const R_LENS = [1151, 1453, 1789, 2113];
const rBufs = R_LENS.map(n => new Float32Array(n));
const rIdx = new Int32Array(4);
const rLp = new Float64Array(4);

function allocVoice(note, vel, detCt, hard, lpCoef) {
  let v = voices.find(x => !x.active) || voices.reduce((a, b) => a.age < b.age ? a : b);
  v.active = true; v.gate = true; v.note = note; v.age = ++serial;
  const f0 = 440 * Math.pow(2, (note - 69) / 12);
  const f1 = f0 * Math.pow(2, detCt / 1200);
  // Exact one-pole lowpass phase delay compensation: (1 - lpCoef) / lpCoef samples
  const lpDelay = (1 - lpCoef) / lpCoef;
  const dA = clamp(sampleRate / f0 - lpDelay + 1.0, 4, MAX_DELAY - 4);
  const dB = clamp(sampleRate / f1 - lpDelay + 1.0, 4, MAX_DELAY - 4);
  v.lenA = Math.floor(dA); v.fracA = dA - v.lenA;
  v.lenB = Math.floor(dB); v.fracB = dB - v.lenB;
  v.idxA = 0; v.idxB = 0;
  v.lpA = 0; v.lpB = 0;
  v.dcXa = 0; v.dcYa = 0; v.dcXb = 0; v.dcYb = 0;

  const amp = 0.28 + 0.72 * Math.pow(vel, 1.25);
  const bright = 0.25 + 0.75 * hard * (0.4 + 0.6 * vel);
  const maxHarm = Math.min(18, Math.floor((sampleRate * 0.42) / f0));
  const beta = 0.142;

  const nA = v.lenA, nB = v.lenB;
  let meanA = 0, meanB = 0;
  for (let i = 0; i < nA; i++) {
    const ph = i / nA;
    let s = 0;
    for (let h = 1; h <= maxHarm; h++) {
      const w = Math.sin(h * Math.PI * beta) / Math.pow(h, 1.15 - 0.35 * bright);
      s += w * Math.sin(2 * Math.PI * h * ph);
    }
    const imp = (i < 12) ? ((Math.random() * 2 - 1) * 0.16 * bright) : 0;
    const val = (s * 0.58 + imp) * amp;
    v.bufA[(MAX_DELAY - nA + i) & (MAX_DELAY - 1)] = val;
    meanA += val;
  }
  meanA /= nA;
  for (let i = 0; i < nA; i++) v.bufA[(MAX_DELAY - nA + i) & (MAX_DELAY - 1)] -= meanA;

  for (let i = 0; i < nB; i++) {
    const ph = i / nB;
    let s = 0;
    for (let h = 1; h <= maxHarm; h++) {
      const w = Math.sin(h * Math.PI * (beta + 0.008)) / Math.pow(h, 1.18 - 0.35 * bright);
      s += w * Math.sin(2 * Math.PI * h * ph + 0.35);
    }
    const val = s * 0.55 * amp;
    v.bufB[(MAX_DELAY - nB + i) & (MAX_DELAY - 1)] = val;
    meanB += val;
  }
  meanB /= nB;
  for (let i = 0; i < nB; i++) v.bufB[(MAX_DELAY - nB + i) & (MAX_DELAY - 1)] -= meanB;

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
  const lpCoef = clamp(0.24 + 0.70 * brightness.value, 0.2, 0.94);
  const baseDecay = Math.exp(-invSr / Math.max(0.2, decayTime.value));
  const dampDecay = Math.exp(-invSr / Math.max(0.015, damperRate.value));
  const rMix = roomMix.value;
  const lvl = level.value;

  const r1 = Math.exp(-Math.PI * 18 * invSr), c1 = 2 * r1 * Math.cos(2 * Math.PI * 118 * invSr), r1sq = r1 * r1;
  const r2 = Math.exp(-Math.PI * 28 * invSr), c2 = 2 * r2 * Math.cos(2 * Math.PI * 265 * invSr), r2sq = r2 * r2;
  const r3 = Math.exp(-Math.PI * 45 * invSr), c3 = 2 * r3 * Math.cos(2 * Math.PI * 540 * invSr), r3sq = r3 * r3;

  let mi = 0;
  for (let i = 0; i < frames; i++) {
    while (mi < midiCount) {
      const o = mi * 8;
      if ((midi[o] | (midi[o + 1] << 8)) > i) break;
      const st = midi[o + 3] & 0xF0, n = midi[o + 4], vel = midi[o + 5];
      if (st === 0x90 && vel > 0) allocVoice(n, vel / 127, det, hard, lpCoef);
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

      const rA0 = (v.idxA - v.lenA + MAX_DELAY) & (MAX_DELAY - 1);
      const rA1 = (rA0 - 1 + MAX_DELAY) & (MAX_DELAY - 1);
      const sA = v.bufA[rA0] + v.fracA * (v.bufA[rA1] - v.bufA[rA0]);

      const rB0 = (v.idxB - v.lenB + MAX_DELAY) & (MAX_DELAY - 1);
      const rB1 = (rB0 - 1 + MAX_DELAY) & (MAX_DELAY - 1);
      const sB = v.bufB[rB0] + v.fracB * (v.bufB[rB1] - v.bufB[rB0]);

      const noteFactor = 1 - clamp((v.note - 21) / 88, 0, 1) * 0.002;
      const loss = (v.gate ? 0.9992 : 0.965) * noteFactor;

      v.lpA += lpCoef * (sA - v.lpA);
      v.lpB += lpCoef * (sB - v.lpB);

      const dA = v.lpA - v.dcXa + 0.997 * v.dcYa; v.dcXa = v.lpA; v.dcYa = dA;
      const dB = v.lpB - v.dcXb + 0.997 * v.dcYb; v.dcXb = v.lpB; v.dcYb = dB;

      const wA = dA * loss, wB = dB * loss;
      v.bufA[v.idxA] = wA; v.bufB[v.idxB] = wB;
      v.idxA = (v.idxA + 1) & (MAX_DELAY - 1);
      v.idxB = (v.idxB + 1) & (MAX_DELAY - 1);

      v.env *= v.gate ? baseDecay : dampDecay;
      const out = (wA + wB) * 0.5 * v.env;
      v.energy = v.energy * 0.9985 + Math.abs(out) * 0.0015;
      if (v.env < 1e-4 || v.energy < 1e-5) { v.active = false; continue; }

      mixL += out * v.panL;
      mixR += out * v.panR;
      bridgeSum += out;
    }

    const b1 = c1 * sb1y1 - r1sq * sb1y2 + bridgeSum * 0.0005; sb1y2 = sb1y1; sb1y1 = b1;
    const b2 = c2 * sb2y1 - r2sq * sb2y2 + bridgeSum * 0.0006; sb2y2 = sb2y1; sb2y1 = b2;
    const b3 = c3 * sb3y1 - r3sq * sb3y2 + bridgeSum * 0.0008; sb3y2 = sb3y1; sb3y1 = b3;
    const board = (b1 + b2 + b3) * 0.28;
    const dryL = mixL * 0.58 + board * 0.95;
    const dryR = mixR * 0.58 + board * 1.05;

    const rIn = (dryL + dryR) * 0.35;
    const d0 = rBufs[0][rIdx[0]], d1 = rBufs[1][rIdx[1]], d2 = rBufs[2][rIdx[2]], d3 = rBufs[3][rIdx[3]];
    const h0 = 0.5 * (d0 + d1 + d2 + d3);
    const h1 = 0.5 * (d0 - d1 + d2 - d3);
    const h2 = 0.5 * (d0 + d1 - d2 - d3);
    const h3 = 0.5 * (d0 - d1 - d2 + d3);
    rLp[0] += 0.42 * (h0 - rLp[0]); rBufs[0][rIdx[0]] = rIn + rLp[0] * 0.78; rIdx[0] = (rIdx[0] + 1) % R_LENS[0];
    rLp[1] += 0.42 * (h1 - rLp[1]); rBufs[1][rIdx[1]] = rIn + rLp[1] * 0.78; rIdx[1] = (rIdx[1] + 1) % R_LENS[1];
    rLp[2] += 0.42 * (h2 - rLp[2]); rBufs[2][rIdx[2]] = rIn + rLp[2] * 0.78; rIdx[2] = (rIdx[2] + 1) % R_LENS[2];
    rLp[3] += 0.42 * (h3 - rLp[3]); rBufs[3][rIdx[3]] = rIn + rLp[3] * 0.78; rIdx[3] = (rIdx[3] + 1) % R_LENS[3];

    outL[i] = Math.tanh((dryL * (1 - 0.25 * rMix) + (d0 + d2) * 0.52 * rMix) * lvl);
    outR[i] = Math.tanh((dryR * (1 - 0.25 * rMix) + (d1 + d3) * 0.52 * rMix) * lvl);
  }
}
