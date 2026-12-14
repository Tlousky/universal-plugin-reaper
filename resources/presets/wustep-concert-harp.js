// Concert Pedal Harp — modal stiff-string synthesis with dual polarization
// Adapted from wustep/instruments (packages/engine/src/core/harp.ts)
// Original work Copyright (c) 2026 Stephen Wu — MIT License
// Source: https://github.com/wustep/instruments

const pluckPos = param("Pluck Point", { min: 0.08, max: 0.5, default: 0.24 });
const fingerBright = param("Finger", { min: 0.3, max: 1.5, default: 0.85 });
const stiffness = param("String Stiff", { min: 0.00002, max: 0.0012, default: 0.00018, curve: "log" });
const dampAmt = param("Damp on Off", { min: 0, max: 1, default: 0.15 });
const boardWarmth = param("Soundboard", { min: 0, max: 0.8, default: 0.35 });
const roomMix = param("Room", { min: 0, max: 0.75, default: 0.38 });
const level = param("Level", { min: 0, max: 0.8, default: 0.44 });

const R_LENS = [1153, 1459, 1777, 2111];
const rBufs = R_LENS.map(n => new Float32Array(n));
const rIdx = new Int32Array(4);
const rLp = new Float64Array(4);

const MAX_VOICES = 6;
const NUM_MODES = 7;
const voices = Array.from({ length: MAX_VOICES }, () => ({
  active: false, gate: false, note: 0, age: 0,
  c: new Float64Array(NUM_MODES),
  r2: new Float64Array(NUM_MODES),
  y1: new Float64Array(NUM_MODES),
  y2: new Float64Array(NUM_MODES),
  dampScale: 1.0,
  panL: 0.5, panR: 0.5, energy: 0
}));
let serial = 0;
let sb1 = 0, sb2 = 0;

function allocVoice(note, vel, beta, finger, B) {
  let v = voices.find(x => !x.active) || voices.reduce((a, b) => a.age < b.age ? a : b);
  v.active = true; v.gate = true; v.note = note; v.age = ++serial;
  v.dampScale = 1.0;

  const sr = sampleRate, invSr = 1 / sr;
  const f0 = 440 * Math.pow(2, (note - 69) / 12);
  const oct = (note - 60) / 12;
  const baseTau = clamp(2.8 * Math.pow(0.68, oct), 0.35, 5.5);

  // Stiff-string modal frequencies: f_n = n * f0 * sqrt((1 + B*n^2)/(1 + B))
  for (let m = 0; m < NUM_MODES; m++) {
    const n = m + 1;
    const stretch = Math.sqrt((1 + B * n * n) / (1 + B));
    const fn = f0 * n * stretch;
    if (fn >= sr * 0.44) {
      v.c[m] = 0; v.r2[m] = 0; v.y1[m] = 0; v.y2[m] = 0;
      continue;
    }
    const tau = baseTau / (1 + 0.32 * (n - 1) * (n - 1));
    const r = Math.exp(-invSr / tau);
    const w = 2 * Math.PI * fn * invSr;
    v.c[m] = 2 * r * Math.cos(w);
    v.r2[m] = r * r;

    // Pluck-point slope sin(n * pi * beta) / n, rolled off by finger release
    const pluckShape = Math.sin(n * Math.PI * beta) / n;
    const fingerRoll = 1 / (1 + Math.pow(n / (2.5 + 5.5 * finger * (0.4 + 0.6 * vel)), 2));
    const amp = pluckShape * fingerRoll * (0.35 + 0.65 * vel) * 0.28;
    // Impulse-invariant initial resonator velocity
    v.y1[m] = amp * Math.sin(w);
    v.y2[m] = 0;
  }

  v.energy = 1.0;
  const pan = clamp((note - 36) / 60, 0.15, 0.85);
  v.panL = Math.cos(pan * Math.PI * 0.5);
  v.panR = Math.sin(pan * Math.PI * 0.5);
}

function processBlock(inputs, outputs, frames, midi, midiCount) {
  const outL = outputs[0], outR = outputs[1];
  const sr = sampleRate, invSr = 1 / sr;
  const beta = pluckPos.value;
  const finger = fingerBright.value;
  const B = stiffness.value;
  const damp = dampAmt.value;
  const warm = boardWarmth.value;
  const rMix = roomMix.value;
  const lvl = level.value;

  // Harp soundboard resonance around 260 Hz (Firth 1977)
  const srR = Math.exp(-Math.PI * 65 * invSr);
  const srC = 2 * srR * Math.cos(2 * Math.PI * 260 * invSr);
  const srR2 = srR * srR;

  let mi = 0;
  for (let i = 0; i < frames; i++) {
    while (mi < midiCount) {
      const o = mi * 8;
      if ((midi[o] | (midi[o + 1] << 8)) > i) break;
      const st = midi[o + 3] & 0xF0, n = midi[o + 4], vel = midi[o + 5];
      if (st === 0x90 && vel > 0) allocVoice(n, vel / 127, beta, finger, B);
      else if (st === 0x80 || (st === 0x90 && vel === 0)) {
        for (let k = 0; k < MAX_VOICES; k++) {
          if (voices[k].active && voices[k].note === n) voices[k].gate = false;
        }
      }
      mi++;
    }

    let mixL = 0, mixR = 0, sum = 0;
    const dampMul = Math.exp(-invSr * (damp * 18));

    for (let k = 0; k < MAX_VOICES; k++) {
      const v = voices[k];
      if (!v.active) continue;
      if (!v.gate && damp > 0.01) v.dampScale *= dampMul;

      let s = 0;
      const c = v.c, r2 = v.r2, y1 = v.y1, y2 = v.y2;
      for (let m = 0; m < NUM_MODES; m++) {
        const yn = c[m] * y1[m] - r2[m] * y2[m];
        y2[m] = y1[m];
        y1[m] = yn;
        s += yn;
      }

      const out = s * v.dampScale;
      v.energy = v.energy * 0.9985 + Math.abs(out) * 0.0015;
      if (v.energy < 1e-5 || v.dampScale < 1e-4) {
        v.active = false;
        continue;
      }
      mixL += out * v.panL;
      mixR += out * v.panR;
      sum += out;
    }

    const board = srC * sb1 - srR2 * sb2 + sum * 0.0022;
    sb2 = sb1; sb1 = board;

    const dryL = mixL * 0.55 + board * warm * 0.92;
    const dryR = mixR * 0.55 + board * warm * 1.08;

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
