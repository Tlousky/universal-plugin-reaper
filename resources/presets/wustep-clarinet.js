// Bb Clarinet — 4-voice polyphonic single-reed valve + quarter-wave cylindrical bore
// Adapted from wustep/instruments (packages/engine/src/core/clarinet.ts)
// Original work Copyright (c) 2026 Stephen Wu — MIT License
// Source: https://github.com/wustep/instruments

const breath = param("Breath", { min: 0.45, max: 1.15, default: 0.78 });
const embouchure = param("Reed Stiff", { min: 0.2, max: 0.75, default: 0.42 });
const toneCutoff = param("Tone Holes", { min: 800, max: 3500, default: 1550, unit: "Hz", curve: "log" });
const noiseAmt = param("Breath Noise", { min: 0, max: 0.15, default: 0.025 });
const vibDepth = param("Vibrato", { min: 0, max: 0.08, default: 0.015 });
const roomMix = param("Room", { min: 0, max: 0.75, default: 0.35 });
const level = param("Level", { min: 0, max: 0.8, default: 0.45 });

const R_LENS = [1163, 1471, 1787, 2129];
const rBufs = R_LENS.map(n => new Float32Array(n));
const rIdx = new Int32Array(4);
const rLp = new Float64Array(4);

const MAX_VOICES = 4;
const MAX_DELAY = 1024;
const voices = Array.from({ length: MAX_VOICES }, () => ({
  active: false, gate: false, note: 0, age: 0, vel: 0, freq: 261.63,
  boreBuf: new Float32Array(MAX_DELAY), boreIdx: 0,
  lpRef: 0, radPrev: 0, dcX: 0, dcY: 0,
  breathEnv: 0, vibPh: 0, panL: 0.5, panR: 0.5
}));
let serial = 0;

function allocVoice(note, vel) {
  let v = voices.find(x => x.active && x.note === note) ||
          voices.find(x => !x.active) ||
          voices.reduce((a, b) => a.age < b.age ? a : b);
  v.active = true; v.gate = true; v.note = note; v.age = ++serial;
  v.vel = vel;
  v.freq = 440 * Math.pow(2, (note - 69) / 12);
  v.vibPh = (serial * 0.27) % 1;
  const pan = clamp((note - 48) / 40, 0.2, 0.8);
  v.panL = Math.cos(pan * Math.PI * 0.5);
  v.panR = Math.sin(pan * Math.PI * 0.5);
}

function processBlock(inputs, outputs, frames, midi, midiCount) {
  const outL = outputs[0], outR = outputs[1];
  const sr = sampleRate, invSr = 1 / sr;
  const brParam = breath.value;
  const zeta = embouchure.value;
  const lpCoef = clamp(1 - Math.exp(-2 * Math.PI * toneCutoff.value * invSr), 0.05, 0.85);
  const nAmt = noiseAmt.value;
  const vDepth = vibDepth.value;
  const rMix = roomMix.value;
  const lpDelay = (1 - lpCoef) / lpCoef;
  const atkC = 1 - Math.exp(-invSr / 0.024);
  const relC = Math.exp(-invSr / 0.042);
  const lvl = level.value;
  const twoPi = 2 * Math.PI;

  let mi = 0;
  for (let i = 0; i < frames; i++) {
    while (mi < midiCount) {
      const o = mi * 8;
      if ((midi[o] | (midi[o + 1] << 8)) > i) break;
      const st = midi[o + 3] & 0xF0, n = midi[o + 4], v = midi[o + 5];
      if (st === 0x90 && v > 0) allocVoice(n, v / 127);
      else if (st === 0x80 || (st === 0x90 && v === 0)) {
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
      if (v.gate) v.breathEnv += (1 - v.breathEnv) * atkC;
      else {
        v.breathEnv *= relC;
        if (v.breathEnv < 1e-4) { v.active = false; continue; }
      }

      v.vibPh += 5.0 * invSr; if (v.vibPh >= 1) v.vibPh -= 1;

      // Quarter-wave cylindrical bore with exact lowpass phase-delay compensation
      const dBore = clamp(sr / (2 * Math.max(80, v.freq)) - lpDelay + 0.45, 4, MAX_DELAY - 6);
      const bI = Math.floor(dBore), bF = dBore - bI;
      const br0 = (v.boreIdx - bI + MAX_DELAY) & (MAX_DELAY - 1);
      const br1 = (br0 - 1 + MAX_DELAY) & (MAX_DELAY - 1);
      const boreInc = v.boreBuf[br0] + bF * (v.boreBuf[br1] - v.boreBuf[br0]);

      v.lpRef += lpCoef * (boreInc - v.lpRef);
      const a = -0.94 * v.lpRef;

      const pm = v.breathEnv * brParam * (0.58 + 0.42 * v.vel) * (1 + Math.sin(v.vibPh * twoPi) * vDepth);
      const turb = (Math.random() * 2 - 1) * nAmt * pm;
      const delta = pm + turb - 2 * a;
      let u = 0;
      if (delta < 1) {
        const x = 1 - delta;
        const ad = Math.abs(delta);
        u = zeta * x * Math.sqrt(ad) * (delta >= 0 ? 1 : -1);
      }
      const pMouthpiece = clamp(2 * a + u, -2.0, 2.0);
      v.boreBuf[v.boreIdx] = pMouthpiece - a;
      v.boreIdx = (v.boreIdx + 1) & (MAX_DELAY - 1);

      const radRaw = boreInc - v.lpRef * 0.94;
      const radDiff = radRaw - v.radPrev;
      v.radPrev = radRaw;
      const sig = radDiff * 2.2 + v.lpRef * 0.45;
      const clean = sig - v.dcX + 0.992 * v.dcY;
      v.dcX = sig; v.dcY = clean;

      mixL += clean * v.panL;
      mixR += clean * v.panR;
    }

    const rIn = (mixL + mixR) * 0.35;
    const d0 = rBufs[0][rIdx[0]], d1 = rBufs[1][rIdx[1]], d2 = rBufs[2][rIdx[2]], d3 = rBufs[3][rIdx[3]];
    const h0 = 0.5 * (d0 + d1 + d2 + d3);
    const h1 = 0.5 * (d0 - d1 + d2 - d3);
    const h2 = 0.5 * (d0 + d1 - d2 - d3);
    const h3 = 0.5 * (d0 - d1 - d2 + d3);
    rLp[0] += 0.42 * (h0 - rLp[0]); rBufs[0][rIdx[0]] = rIn + rLp[0] * 0.76; rIdx[0] = (rIdx[0] + 1) % R_LENS[0];
    rLp[1] += 0.42 * (h1 - rLp[1]); rBufs[1][rIdx[1]] = rIn + rLp[1] * 0.76; rIdx[1] = (rIdx[1] + 1) % R_LENS[1];
    rLp[2] += 0.42 * (h2 - rLp[2]); rBufs[2][rIdx[2]] = rIn + rLp[2] * 0.76; rIdx[2] = (rIdx[2] + 1) % R_LENS[2];
    rLp[3] += 0.42 * (h3 - rLp[3]); rBufs[3][rIdx[3]] = rIn + rLp[3] * 0.76; rIdx[3] = (rIdx[3] + 1) % R_LENS[3];

    outL[i] = Math.tanh((mixL * (1 - 0.25 * rMix) + (d0 + d2) * 0.55 * rMix) * lvl);
    outR[i] = Math.tanh((mixR * (1 - 0.25 * rMix) + (d1 + d3) * 0.55 * rMix) * lvl);
  }
}
