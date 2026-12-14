// Orchestral Glockenspiel — 6-family steel bar modal synthesis
// Adapted from wustep/instruments (packages/engine/src/core/glockenspiel.ts, GLOCK_VOICE)
// Original work Copyright (c) 2026 Stephen Wu — MIT License
// Source: https://github.com/wustep/instruments

const mallet = param("Mallet", { min: 0, max: 1, default: 0.55 });
const damp = param("Damp on Off", { min: 0, max: 1, default: 0.08 });
const shimmer = param("Overtone Mix", { min: 0.2, max: 1.5, default: 1.0 });
const ring = param("Ring Time", { min: 0.4, max: 2.0, default: 1.0 });
const roomMix = param("Room", { min: 0, max: 0.75, default: 0.36 });
const level = param("Level", { min: 0, max: 0.8, default: 0.44 });

const R_LENS = [1129, 1447, 1759, 2099];
const rBufs = R_LENS.map(n => new Float32Array(n));
const rIdx = new Int32Array(4);
const rLp = new Float64Array(4);

// Fitted GLOCK_VOICE constants from wustep/instruments (University of Iowa MIS Bells)
const RATIO = [1, 3.1111, 3.8311, 6.2469, 8.0338, 14.0426];
const RATIO_OCT = [0, 0.0849, 0.2418, 0.192, 0.559, 0.1815];
const LEVEL_DB = [0, -14.92, -33.43, -4.01, -20.85, -28.35];
const LEVEL_OCT = [1.94, -2.51, 1.34, -18.27, -11.84, 4.74];
const LEVEL_BRASS = [0, 3.5, 0, 7.37, 0, 12];
const DECAY_DB = [4.83, 92.43, 13.89, 218.28, 44.52, 59.96];
const DECAY_OCT = [1.292, 1.117, 4.113, 0.401, 1.172, 1.727];

const MAX_VOICES = 6;
const NUM_MODES = 6;
const voices = Array.from({ length: MAX_VOICES }, () => ({
  active: false, gate: false, note: 0, age: 0,
  c: new Float64Array(NUM_MODES),
  r2: new Float64Array(NUM_MODES),
  y1: new Float64Array(NUM_MODES),
  y2: new Float64Array(NUM_MODES),
  kY1: 0, kY2: 0, kC: 0, kR2: 0,
  dampScale: 1.0, panL: 0.5, panR: 0.5, energy: 0
}));
let serial = 0;

function dbToLin(db) { return Math.pow(10, db / 20); }

function allocVoice(note, vel, mal, shim, ringScale) {
  let v = voices.find(x => !x.active) || voices.reduce((a, b) => a.age < b.age ? a : b);
  v.active = true; v.gate = true; v.note = note; v.age = ++serial;
  v.dampScale = 1.0;

  // Sound 1 octave above written pitch across full keyboard without octave folding
  const p = clamp(Math.round(note) + 12, 36, 114);
  const f0 = 440 * Math.pow(2, (p - 69) / 12);
  const oct = clamp((p - 84) / 12, -2, 2);
  const sr = sampleRate, invSr = 1 / sr;
  const brass = (mal - 0.5) * 2; // -1 rubber, 0 plastic, +1 brass
  const dynGain = 0.2 + 0.8 * vel * vel;

  for (let m = 0; m < NUM_MODES; m++) {
    const fn = f0 * RATIO[m] * Math.pow(2, -RATIO_OCT[m] * oct);
    if (fn >= sr * 0.46) {
      v.c[m] = 0; v.r2[m] = 0; v.y1[m] = 0; v.y2[m] = 0;
      continue;
    }
    const decDb = (DECAY_DB[m] * Math.pow(DECAY_OCT[m], oct)) / Math.max(0.25, ringScale);
    const tau = 8.6858896 / Math.max(1.0, decDb);
    const r = Math.exp(-invSr / tau);
    const w = 2 * Math.PI * fn * invSr;
    v.c[m] = 2 * r * Math.cos(w);
    v.r2[m] = r * r;

    let db = LEVEL_DB[m] + LEVEL_OCT[m] * oct + LEVEL_BRASS[m] * brass;
    if (m > 0 && db > 6) db = 6;
    const amp = dbToLin(db) * (m === 0 ? 1 : shim) * dynGain * 0.28;
    v.y1[m] = amp * Math.sin(w);
    v.y2[m] = 0;
  }

  // Mallet knock resonance at 3200 Hz (GLOCK_VOICE.knockF / knockTau)
  const kr = Math.exp(-invSr / 0.004);
  const kw = 2 * Math.PI * 3200 * invSr;
  v.kC = 2 * kr * Math.cos(kw);
  v.kR2 = kr * kr;
  v.kY1 = 0.14 * (0.3 + 0.7 * mal) * dynGain * Math.sin(kw);
  v.kY2 = 0;

  v.energy = 1.0;
  const pan = clamp((p - 79) / 29, 0.15, 0.85);
  v.panL = Math.cos(pan * Math.PI * 0.5);
  v.panR = Math.sin(pan * Math.PI * 0.5);
}

function processBlock(inputs, outputs, frames, midi, midiCount) {
  const outL = outputs[0], outR = outputs[1];
  const sr = sampleRate, invSr = 1 / sr;
  const mal = mallet.value, dmp = damp.value, shim = shimmer.value, rng = ring.value;
  const rMix = roomMix.value;
  const lvl = level.value;
  const dampMul = Math.exp(-invSr * (dmp * 28));

  let mi = 0;
  for (let i = 0; i < frames; i++) {
    while (mi < midiCount) {
      const o = mi * 8;
      if ((midi[o] | (midi[o + 1] << 8)) > i) break;
      const st = midi[o + 3] & 0xF0, n = midi[o + 4], vel = midi[o + 5];
      if (st === 0x90 && vel > 0) allocVoice(n, vel / 127, mal, shim, rng);
      else if (st === 0x80 || (st === 0x90 && vel === 0)) {
        for (let k = 0; k < MAX_VOICES; k++) {
          if (voices[k].active && voices[k].note === n) voices[k].gate = false;
        }
      }
      mi++;
    }

    let mixL = 0, mixR = 0;
    for (let k = 0; k < MAX_VOICES; k++) {
      const v = voices[k];
      if (!v.active) continue;
      if (!v.gate && dmp > 0.01) v.dampScale *= dampMul;

      let s = 0;
      const c = v.c, r2 = v.r2, y1 = v.y1, y2 = v.y2;
      for (let m = 0; m < NUM_MODES; m++) {
        const yn = c[m] * y1[m] - r2[m] * y2[m];
        y2[m] = y1[m];
        y1[m] = yn;
        s += yn;
      }

      const kn = v.kC * v.kY1 - v.kR2 * v.kY2;
      v.kY2 = v.kY1; v.kY1 = kn;
      s += kn;

      const out = s * v.dampScale;
      v.energy = v.energy * 0.9985 + Math.abs(out) * 0.0015;
      if (v.energy < 1e-5 || v.dampScale < 1e-4) {
        v.active = false;
        continue;
      }
      mixL += out * v.panL;
      mixR += out * v.panR;
    }

    const rIn = (mixL + mixR) * 0.35;
    const d0 = rBufs[0][rIdx[0]], d1 = rBufs[1][rIdx[1]], d2 = rBufs[2][rIdx[2]], d3 = rBufs[3][rIdx[3]];
    const h0 = 0.5 * (d0 + d1 + d2 + d3);
    const h1 = 0.5 * (d0 - d1 + d2 - d3);
    const h2 = 0.5 * (d0 + d1 - d2 - d3);
    const h3 = 0.5 * (d0 - d1 - d2 + d3);
    rLp[0] += 0.45 * (h0 - rLp[0]); rBufs[0][rIdx[0]] = rIn + rLp[0] * 0.78; rIdx[0] = (rIdx[0] + 1) % R_LENS[0];
    rLp[1] += 0.45 * (h1 - rLp[1]); rBufs[1][rIdx[1]] = rIn + rLp[1] * 0.78; rIdx[1] = (rIdx[1] + 1) % R_LENS[1];
    rLp[2] += 0.45 * (h2 - rLp[2]); rBufs[2][rIdx[2]] = rIn + rLp[2] * 0.78; rIdx[2] = (rIdx[2] + 1) % R_LENS[2];
    rLp[3] += 0.45 * (h3 - rLp[3]); rBufs[3][rIdx[3]] = rIn + rLp[3] * 0.78; rIdx[3] = (rIdx[3] + 1) % R_LENS[3];

    outL[i] = Math.tanh((mixL * (1 - 0.25 * rMix) + (d0 + d2) * 0.52 * rMix) * lvl);
    outR[i] = Math.tanh((mixR * (1 - 0.25 * rMix) + (d1 + d3) * 0.52 * rMix) * lvl);
  }
}
