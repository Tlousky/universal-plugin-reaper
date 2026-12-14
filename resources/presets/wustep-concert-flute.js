// Concert Flute — 4-voice polyphonic air-jet waveguide bore with breath vibrato
// Adapted from wustep/instruments (packages/engine/src/core/flute.ts)
// Original work Copyright (c) 2026 Stephen Wu — MIT License
// Source: https://github.com/wustep/instruments

const breath = param("Breath", { min: 0.4, max: 1.5, default: 0.95 });
const embouchure = param("Embouchure", { min: 0.65, max: 1.45, default: 1.0 });
const noiseAmt = param("Air Noise", { min: 0, max: 0.25, default: 0.06 });
const vibDepth = param("Vibrato", { min: 0, max: 0.16, default: 0.05 });
const vibRate = param("Vib Rate", { min: 3.5, max: 7.0, default: 4.9, unit: "Hz" });
const roomMix = param("Room", { min: 0, max: 0.75, default: 0.38 });
const level = param("Level", { min: 0, max: 0.8, default: 0.42 });

const R_LENS = [1181, 1487, 1801, 2141];
const rBufs = R_LENS.map(n => new Float32Array(n));
const rIdx = new Int32Array(4);
const rLp = new Float64Array(4);

const MAX_VOICES = 4;
const MAX_DELAY = 1024;
const voices = Array.from({ length: MAX_VOICES }, () => ({
  active: false, gate: false, note: 0, age: 0, vel: 0, freq: 523.25,
  boreBuf: new Float32Array(MAX_DELAY), jetBuf: new Float32Array(MAX_DELAY),
  boreIdx: 0, jetIdx: 0, lpBore: 0, dcX: 0, dcY: 0,
  breathEnv: 0, vibPh: 0, noteAge: 0, panL: 0.5, panR: 0.5
}));
let serial = 0;

function allocVoice(note, vel) {
  let v = voices.find(x => x.active && x.note === note) ||
          voices.find(x => !x.active) ||
          voices.reduce((a, b) => a.age < b.age ? a : b);
  v.active = true; v.gate = true; v.note = note; v.age = ++serial;
  v.vel = vel;
  const p = clamp(Math.round(note), 36, 108);
  v.freq = 440 * Math.pow(2, (p - 69) / 12);
  v.noteAge = 0;
  v.vibPh = (serial * 0.31) % 1;
  const pan = clamp((p - 60) / 36, 0.2, 0.8);
  v.panL = Math.cos(pan * Math.PI * 0.5);
  v.panR = Math.sin(pan * Math.PI * 0.5);
}

function processBlock(inputs, outputs, frames, midi, midiCount) {
  const outL = outputs[0], outR = outputs[1];
  const sr = sampleRate, invSr = 1 / sr;
  const brScale = breath.value;
  const emb = embouchure.value;
  const nAmt = noiseAmt.value;
  const vDepth = vibDepth.value;
  const vInc = vibRate.value * invSr;
  const rMix = roomMix.value;
  const atkC = 1 - Math.exp(-invSr / 0.032);
  const relC = Math.exp(-invSr / 0.055);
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
      if (v.gate) { v.breathEnv += (1 - v.breathEnv) * atkC; v.noteAge += invSr; }
      else {
        v.breathEnv *= relC;
        if (v.breathEnv < 1e-4) { v.active = false; continue; }
      }

      v.vibPh += vInc; if (v.vibPh >= 1) v.vibPh -= 1;
      const vibOn = clamp((v.noteAge - 0.25) / 0.45, 0, 1);
      const vib = Math.sin(v.vibPh * twoPi) * vDepth * vibOn;

      // Exact one-pole phase-delay compensation for lpBore (a=0.48 -> (1-a)/a = 1.08 samples)
      const dBore = clamp(sr / Math.max(120, v.freq) - 1.08, 6, MAX_DELAY - 6);
      const bI = Math.floor(dBore), bF = dBore - bI;
      const br0 = (v.boreIdx - bI + MAX_DELAY) & (MAX_DELAY - 1);
      const br1 = (br0 - 1 + MAX_DELAY) & (MAX_DELAY - 1);
      const boreOut = v.boreBuf[br0] + bF * (v.boreBuf[br1] - v.boreBuf[br0]);

      v.lpBore += 0.48 * (boreOut - v.lpBore);
      const reflected = v.lpBore * 0.96;

      const dJet = clamp(dBore * 0.5 * emb, 2, MAX_DELAY - 6);
      const jI = Math.floor(dJet), jF = dJet - jI;
      const jr0 = (v.jetIdx - jI + MAX_DELAY) & (MAX_DELAY - 1);
      const jr1 = (jr0 - 1 + MAX_DELAY) & (MAX_DELAY - 1);
      const jetDelayed = v.jetBuf[jr0] + jF * (v.jetBuf[jr1] - v.jetBuf[jr0]);

      const pBreath = v.breathEnv * brScale * (0.68 + 0.32 * v.vel) * (1 + vib);
      const turb = (Math.random() * 2 - 1) * nAmt * pBreath;

      v.jetBuf[v.jetIdx] = clamp(pBreath + turb - reflected * 0.55, -2.5, 2.5);
      v.jetIdx = (v.jetIdx + 1) & (MAX_DELAY - 1);

      const jd = clamp(jetDelayed, -1.5, 1.5);
      const jetFlow = jd - jd * jd * jd;
      v.boreBuf[v.boreIdx] = clamp(0.92 * reflected + 0.55 * jetFlow, -2.2, 2.2);
      v.boreIdx = (v.boreIdx + 1) & (MAX_DELAY - 1);

      const rad = boreOut - v.dcX + 0.985 * v.dcY;
      v.dcX = boreOut; v.dcY = rad;

      const s = (rad * 0.65 + turb * 0.2) * v.breathEnv;
      mixL += s * v.panL;
      mixR += s * v.panR;
    }

    const rIn = (mixL + mixR) * 0.35;
    const d0 = rBufs[0][rIdx[0]], d1 = rBufs[1][rIdx[1]], d2 = rBufs[2][rIdx[2]], d3 = rBufs[3][rIdx[3]];
    const h0 = 0.5 * (d0 + d1 + d2 + d3);
    const h1 = 0.5 * (d0 - d1 + d2 - d3);
    const h2 = 0.5 * (d0 + d1 - d2 - d3);
    const h3 = 0.5 * (d0 - d1 - d2 + d3);
    rLp[0] += 0.42 * (h0 - rLp[0]); rBufs[0][rIdx[0]] = rIn + rLp[0] * 0.78; rIdx[0] = (rIdx[0] + 1) % R_LENS[0];
    rLp[1] += 0.42 * (h1 - rLp[1]); rBufs[1][rIdx[1]] = rIn + rLp[1] * 0.78; rIdx[1] = (rIdx[1] + 1) % R_LENS[1];
    rLp[2] += 0.42 * (h2 - rLp[2]); rBufs[2][rIdx[2]] = rIn + rLp[2] * 0.78; rIdx[2] = (rIdx[2] + 1) % R_LENS[2];
    rLp[3] += 0.42 * (h3 - rLp[3]); rBufs[3][rIdx[3]] = rIn + rLp[3] * 0.78; rIdx[3] = (rIdx[3] + 1) % R_LENS[3];

    outL[i] = Math.tanh((mixL * (1 - 0.28 * rMix) + (d0 + d2) * 0.55 * rMix) * lvl);
    outR[i] = Math.tanh((mixR * (1 - 0.28 * rMix) + (d1 + d3) * 0.55 * rMix) * lvl);
  }
}
