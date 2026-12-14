// Bowed Violin & Cello — 4-voice polyphonic stick-slip friction waveguide + modal body
// Adapted from wustep/instruments (packages/engine/src/core/bowed.ts)
// Original work Copyright (c) 2026 Stephen Wu — MIT License
// Source: https://github.com/wustep/instruments

const bodyType = param("Instrument", { min: 0, max: 1, default: 0, step: 1, choices: ["Violin", "Cello"] });
const bowPos = param("Bow Position", { min: 0.05, max: 0.24, default: 0.12 });
const bowForce = param("Bow Pressure", { min: 0.2, max: 1.0, default: 0.58 });
const vibDepth = param("Vibrato", { min: 0, max: 35, default: 12, unit: "ct" });
const vibRate = param("Vib Rate", { min: 3.5, max: 7.5, default: 5.4, unit: "Hz" });
const attack = param("Bow Attack", { min: 0.02, max: 0.35, default: 0.08, unit: "s", curve: "log" });
const release = param("Release", { min: 0.05, max: 0.8, default: 0.22, unit: "s", curve: "log" });
const roomMix = param("Room", { min: 0, max: 0.75, default: 0.38 });
const level = param("Level", { min: 0, max: 0.8, default: 0.44 });

const R_LENS = [1171, 1481, 1783, 2137];
const rBufs = R_LENS.map(n => new Float32Array(n));
const rIdx = new Int32Array(4);
const rLp = new Float64Array(4);

const MAX_VOICES = 4;
const MAX_DELAY = 1024;
const voices = Array.from({ length: MAX_VOICES }, () => ({
  active: false, gate: false, note: 0, age: 0, vel: 0, freq: 440,
  nutBuf: new Float32Array(MAX_DELAY), brgBuf: new Float32Array(MAX_DELAY),
  nutIdx: 0, brgIdx: 0, lpState: 0, dcX: 0, dcY: 0,
  bowEnv: 0, vibPh: 0, noteAge: 0, panL: 0.5, panR: 0.5
}));
let serial = 0;

// Shared 3 signature body modes (A0 air, B1- and B1+ wood modes)
let m1y1 = 0, m1y2 = 0, m2y1 = 0, m2y2 = 0, m3y1 = 0, m3y2 = 0;

function allocVoice(note, vel) {
  let v = voices.find(x => x.active && x.note === note) ||
          voices.find(x => !x.active) ||
          voices.reduce((a, b) => a.age < b.age ? a : b);
  v.active = true; v.gate = true; v.note = note; v.age = ++serial;
  v.vel = vel;
  v.freq = 440 * Math.pow(2, (note - 69) / 12);
  v.noteAge = 0;
  v.vibPh = (serial * 0.23) % 1;
  const pan = clamp((note - 43) / 42, 0.2, 0.8);
  v.panL = Math.cos(pan * Math.PI * 0.5);
  v.panR = Math.sin(pan * Math.PI * 0.5);
}

function processBlock(inputs, outputs, frames, midi, midiCount) {
  const outL = outputs[0], outR = outputs[1];
  const sr = sampleRate, invSr = 1 / sr;
  const isCello = bodyType.value >= 0.5;
  const beta = bowPos.value;
  const force = bowForce.value;
  const vibCents = vibDepth.value;
  const vibInc = vibRate.value * invSr;
  const atkC = 1 - Math.exp(-invSr / Math.max(0.01, attack.value));
  const relC = Math.exp(-invSr / Math.max(0.02, release.value));
  const rMix = roomMix.value;
  const lvl = level.value;

  const fA0 = isCello ? 102 : 275;
  const fB1 = isCello ? 178 : 460;
  const fB2 = isCello ? 218 : 535;
  const r1 = Math.exp(-Math.PI * (fA0 * 0.11) * invSr), c1 = 2 * r1 * Math.cos(2 * Math.PI * fA0 * invSr), r1sq = r1 * r1;
  const r2 = Math.exp(-Math.PI * (fB1 * 0.14) * invSr), c2 = 2 * r2 * Math.cos(2 * Math.PI * fB1 * invSr), r2sq = r2 * r2;
  const r3 = Math.exp(-Math.PI * (fB2 * 0.16) * invSr), c3 = 2 * r3 * Math.cos(2 * Math.PI * fB2 * invSr), r3sq = r3 * r3;

  const muD = 0.25, muS = 0.82, v0 = 0.12;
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

    let brgSumL = 0, brgSumR = 0, brgTotal = 0;
    for (let k = 0; k < MAX_VOICES; k++) {
      const v = voices[k];
      if (!v.active) continue;
      if (v.gate) { v.bowEnv += (1 - v.bowEnv) * atkC; v.noteAge += invSr; }
      else {
        v.bowEnv *= relC;
        if (v.bowEnv < 1e-4) { v.active = false; continue; }
      }

      v.vibPh += vibInc; if (v.vibPh >= 1) v.vibPh -= 1;
      const vibOnset = clamp((v.noteAge - 0.2) / 0.35, 0, 1);
      const fMod = v.freq * Math.pow(2, (Math.sin(v.vibPh * twoPi) * vibCents * vibOnset) / 1200);

      // Exact one-pole phase-delay compensation for lpState (a=0.42 -> (1-a)/a = 1.38 samples)
      const totalDelay = clamp(sr / Math.max(52, fMod) - 1.38, 8, MAX_DELAY - 8);
      const dBridge = Math.max(2, totalDelay * beta);
      const dNut = Math.max(2, totalDelay - dBridge);

      const nI0 = Math.floor(dNut), nF = dNut - nI0;
      const bI0 = Math.floor(dBridge), bF = dBridge - bI0;

      const nr0 = (v.nutIdx - nI0 + MAX_DELAY) & (MAX_DELAY - 1);
      const nr1 = (nr0 - 1 + MAX_DELAY) & (MAX_DELAY - 1);
      const vNut = -(v.nutBuf[nr0] + nF * (v.nutBuf[nr1] - v.nutBuf[nr0]));

      const br0 = (v.brgIdx - bI0 + MAX_DELAY) & (MAX_DELAY - 1);
      const br1 = (br0 - 1 + MAX_DELAY) & (MAX_DELAY - 1);
      const vBrgRaw = -(v.brgBuf[br0] + bF * (v.brgBuf[br1] - v.brgBuf[br0]));

      v.lpState += 0.42 * (vBrgRaw - v.lpState);
      const vBrg = v.lpState * 0.992;

      const vBow = v.bowEnv * (0.28 + 0.52 * v.vel);
      const dv = vBow - (vNut + vBrg);
      const mu = muD + (muS - muD) * v0 / (v0 + Math.abs(dv));
      const bowDrive = Math.tanh(dv * (1.8 + 4.2 * force * v.bowEnv)) * mu * force * v.bowEnv * 0.55;
      const rosinNoise = (Math.random() * 2 - 1) * 0.008 * v.bowEnv;

      v.nutBuf[v.nutIdx] = clamp(vBrg + bowDrive + rosinNoise, -2.5, 2.5);
      v.brgBuf[v.brgIdx] = clamp(vNut + bowDrive, -2.5, 2.5);
      v.nutIdx = (v.nutIdx + 1) & (MAX_DELAY - 1);
      v.brgIdx = (v.brgIdx + 1) & (MAX_DELAY - 1);

      const bf = vBrg - v.dcX + 0.995 * v.dcY;
      v.dcX = vBrg; v.dcY = bf;
      const out = bf * v.bowEnv;

      brgSumL += out * v.panL;
      brgSumR += out * v.panR;
      brgTotal += out;
    }

    const y1 = c1 * m1y1 - r1sq * m1y2 + brgTotal * 0.004;
    m1y2 = m1y1; m1y1 = y1;
    const y2 = c2 * m2y1 - r2sq * m2y2 + brgTotal * 0.003;
    m2y2 = m2y1; m2y1 = y2;
    const y3 = c3 * m3y1 - r3sq * m3y2 + brgTotal * 0.0024;
    m3y2 = m3y1; m3y1 = y3;

    const dryL = brgSumL * 0.32 + y1 * 0.5 + y2 * 0.45 + y3 * 0.35;
    const dryR = brgSumR * 0.32 + y1 * 0.45 + y2 * 0.4 + y3 * 0.45;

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

    outL[i] = Math.tanh((dryL * (1 - 0.25 * rMix) + (d0 + d2) * 0.55 * rMix) * lvl);
    outR[i] = Math.tanh((dryR * (1 - 0.25 * rMix) + (d1 + d3) * 0.55 * rMix) * lvl);
  }
}
