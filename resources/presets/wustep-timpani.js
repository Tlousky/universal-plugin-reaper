// Orchestral Timpani — air-loaded Mylar membrane modal synthesis
// Adapted from wustep/instruments (packages/engine/src/core/timpani.ts, TIMPANI_VOICE)
// Original work Copyright (c) 2026 Stephen Wu — MIT License
// Source: https://github.com/wustep/instruments

const mallet = param("Mallet Felt", { min: 0.2, max: 1.5, default: 0.85 });
const spot = param("Strike Spot", { min: 0.2, max: 0.85, default: 0.63 });
const stretchAmt = param("Pitch Glide", { min: 0, max: 1.5, default: 0.8 });
const damp = param("Damp on Off", { min: 0, max: 1, default: 0.12 });
const decayScale = param("Resonance", { min: 0.4, max: 2.0, default: 1.0 });
const roomMix = param("Room", { min: 0, max: 0.75, default: 0.4 });
const level = param("Level", { min: 0, max: 0.85, default: 0.52 });

const R_LENS = [1201, 1511, 1847, 2179];
const rBufs = R_LENS.map(n => new Float32Array(n));
const rIdx = new Int32Array(4);
const rLp = new Float64Array(4);

// Air-loaded membrane mode ratios from wustep/instruments (Rossing 1982 / VSCO 2 CE):
// (0,1) kettle-stiffened thump, then principal (1,1), (2,1), (3,1), (4,1), (5,1)
const MODE_RATIO = [0.84, 1.00, 1.47, 1.94, 2.42, 2.90];
const MODE_TAU = [0.22, 2.40, 1.65, 1.10, 0.72, 0.45];
const MODE_WT = [0.42, 1.00, 0.58, 0.34, 0.20, 0.12];

const MAX_DRUMS = 4;
const NUM_MODES = 6;
const drums = Array.from({ length: MAX_DRUMS }, () => ({
  active: false, gate: false, note: 0, age: 0,
  freq: 98, glide: 0,
  ph: new Float64Array(NUM_MODES),
  amp: new Float64Array(NUM_MODES),
  dec: new Float64Array(NUM_MODES),
  thump: 0, dampScale: 1.0, panL: 0.5, panR: 0.5
}));
let serial = 0;

function allocDrum(note, vel, mal, stSpot, glideAmt, decScale) {
  // Play true chromatic pitch across keyboard without octave folding
  const p = clamp(Math.round(note), 24, 84);
  const f0 = 440 * Math.pow(2, (p - 69) / 12);

  let d = drums.find(x => x.active && x.note === note) ||
          drums.find(x => !x.active) ||
          drums.reduce((a, b) => a.age < b.age ? a : b);
  d.active = true; d.gate = true; d.note = note; d.age = ++serial;
  d.freq = f0;
  d.dampScale = 1.0;
  // Kirchhoff-Carrier tension pitch glide on loud strokes (settles quickly to concert pitch)
  d.glide = 0.012 * glideAmt * vel * vel;
  d.thump = (0.2 + 0.8 * vel) * mal * 0.22;

  const invSr = 1 / sampleRate;
  const dyn = 0.22 + 0.78 * Math.pow(vel, 0.85);
  for (let m = 0; m < NUM_MODES; m++) {
    // Center mode (0,1) strongest near center; rim modes (1..5,1) peak near spot ~0.63
    const radial = (m === 0)
      ? Math.max(0.08, 1 - stSpot * 1.15)
      : Math.sin(Math.min(1, stSpot * 1.25) * Math.PI * 0.85);
    const bright = Math.pow(mal, m * 0.38) * (0.5 + 0.5 * vel);
    d.amp[m] = MODE_WT[m] * radial * bright * dyn * 0.36;
    d.dec[m] = Math.exp(-invSr / (MODE_TAU[m] * decScale));
  }

  // American timpani layout: largest (low) left, smallest (high) right
  const pan = clamp((p - 36) / 21, 0.15, 0.85);
  d.panL = Math.cos(pan * Math.PI * 0.5);
  d.panR = Math.sin(pan * Math.PI * 0.5);
}

function processBlock(inputs, outputs, frames, midi, midiCount) {
  const outL = outputs[0], outR = outputs[1];
  const sr = sampleRate, invSr = 1 / sr;
  const twoPi = 2 * Math.PI;
  const mal = mallet.value, stSpot = spot.value, glAmt = stretchAmt.value;
  const dmp = damp.value, decScale = decayScale.value, rMix = roomMix.value, lvl = level.value;
  const glideDec = Math.exp(-invSr / 0.045);
  const thumpDec = Math.exp(-invSr / 0.012);
  const dampMul = Math.exp(-invSr * (dmp * 18));

  let mi = 0;
  for (let i = 0; i < frames; i++) {
    while (mi < midiCount) {
      const o = mi * 8;
      if ((midi[o] | (midi[o + 1] << 8)) > i) break;
      const st = midi[o + 3] & 0xF0, n = midi[o + 4], vel = midi[o + 5];
      if (st === 0x90 && vel > 0) allocDrum(n, vel / 127, mal, stSpot, glAmt, decScale);
      else if (st === 0x80 || (st === 0x90 && vel === 0)) {
        for (let k = 0; k < MAX_DRUMS; k++) {
          if (drums[k].active && drums[k].note === n) drums[k].gate = false;
        }
      }
      mi++;
    }

    let mixL = 0, mixR = 0;
    for (let k = 0; k < MAX_DRUMS; k++) {
      const d = drums[k];
      if (!d.active) continue;
      if (!d.gate && dmp > 0.01) d.dampScale *= dampMul;

      const fNow = d.freq * (1 + d.glide);
      d.glide *= glideDec;

      let s = 0, maxA = 0;
      const ph = d.ph, amp = d.amp, dec = d.dec;
      for (let m = 0; m < NUM_MODES; m++) {
        const a = amp[m];
        if (a > 1e-5) {
          ph[m] += fNow * MODE_RATIO[m] * invSr;
          if (ph[m] >= 1) ph[m] -= 1;
          s += Math.sin(ph[m] * twoPi) * a;
          amp[m] = a * dec[m];
          if (a > maxA) maxA = a;
        }
      }

      if (d.thump > 1e-4) {
        s += (Math.random() * 2 - 1) * d.thump;
        d.thump *= thumpDec;
      }

      const out = s * d.dampScale;
      if (maxA < 1e-4 || d.dampScale < 1e-4) {
        d.active = false;
        continue;
      }
      mixL += out * d.panL;
      mixR += out * d.panR;
    }

    const rIn = (mixL + mixR) * 0.35;
    const d0 = rBufs[0][rIdx[0]], d1 = rBufs[1][rIdx[1]], d2 = rBufs[2][rIdx[2]], d3 = rBufs[3][rIdx[3]];
    const h0 = 0.5 * (d0 + d1 + d2 + d3);
    const h1 = 0.5 * (d0 - d1 + d2 - d3);
    const h2 = 0.5 * (d0 + d1 - d2 - d3);
    const h3 = 0.5 * (d0 - d1 - d2 + d3);
    rLp[0] += 0.38 * (h0 - rLp[0]); rBufs[0][rIdx[0]] = rIn + rLp[0] * 0.78; rIdx[0] = (rIdx[0] + 1) % R_LENS[0];
    rLp[1] += 0.38 * (h1 - rLp[1]); rBufs[1][rIdx[1]] = rIn + rLp[1] * 0.78; rIdx[1] = (rIdx[1] + 1) % R_LENS[1];
    rLp[2] += 0.38 * (h2 - rLp[2]); rBufs[2][rIdx[2]] = rIn + rLp[2] * 0.78; rIdx[2] = (rIdx[2] + 1) % R_LENS[2];
    rLp[3] += 0.38 * (h3 - rLp[3]); rBufs[3][rIdx[3]] = rIn + rLp[3] * 0.78; rIdx[3] = (rIdx[3] + 1) % R_LENS[3];

    outL[i] = Math.tanh((mixL * (1 - 0.25 * rMix) + (d0 + d2) * 0.55 * rMix) * lvl);
    outR[i] = Math.tanh((mixR * (1 - 0.25 * rMix) + (d1 + d3) * 0.55 * rMix) * lvl);
  }
}
