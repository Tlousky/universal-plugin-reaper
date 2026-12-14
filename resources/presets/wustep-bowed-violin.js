// Bowed Violin & Cello — stick-slip friction waveguide + modal body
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
const level = param("Level", { min: 0, max: 0.8, default: 0.42 });

const MAX_DELAY = 2048;
const nutBuf = new Float32Array(MAX_DELAY);
const brgBuf = new Float32Array(MAX_DELAY);
let nutIdx = 0, brgIdx = 0;
let lpState = 0, dcX = 0, dcY = 0;

let activeNote = -1, gate = 0, vel = 0;
let targetFreq = 440, curFreq = 440;
let bowEnv = 0, vibPh = 0, noteAge = 0;

// 3 signature body modes (A0 air, B1- and B1+ wood modes)
let m1y1 = 0, m1y2 = 0, m2y1 = 0, m2y2 = 0, m3y1 = 0, m3y2 = 0;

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
  const slideC = 1 - Math.exp(-invSr / 0.018);
  const lvl = level.value;

  // Violin (A0=275, B1-=460, B1+=535 Hz) vs Cello (A0=102, B1-=178, B1+=218 Hz)
  const fA0 = isCello ? 102 : 275;
  const fB1 = isCello ? 178 : 460;
  const fB2 = isCello ? 218 : 535;
  const r1 = Math.exp(-Math.PI * (fA0 * 0.11) * invSr), c1 = 2 * r1 * Math.cos(2 * Math.PI * fA0 * invSr), r1sq = r1 * r1;
  const r2 = Math.exp(-Math.PI * (fB1 * 0.14) * invSr), c2 = 2 * r2 * Math.cos(2 * Math.PI * fB1 * invSr), r2sq = r2 * r2;
  const r3 = Math.exp(-Math.PI * (fB2 * 0.16) * invSr), c3 = 2 * r3 * Math.cos(2 * Math.PI * fB2 * invSr), r3sq = r3 * r3;

  // Hyperbolic stick-slip friction parameters (McIntyre, Schumacher & Woodhouse 1983)
  const muD = 0.25, muS = 0.82, v0 = 0.12;
  const twoPi = 2 * Math.PI;

  let mi = 0;
  for (let i = 0; i < frames; i++) {
    while (mi < midiCount) {
      const o = mi * 8;
      if ((midi[o] | (midi[o + 1] << 8)) > i) break;
      const st = midi[o + 3] & 0xF0, n = midi[o + 4], v = midi[o + 5];
      if (st === 0x90 && v > 0) {
        const f = 440 * Math.pow(2, (n - 69) / 12);
        if (gate === 0) { curFreq = f; noteAge = 0; }
        targetFreq = f; activeNote = n; gate = 1; vel = v / 127;
      } else if (st === 0x80 || (st === 0x90 && v === 0)) {
        if (n === activeNote) gate = 0;
      }
      mi++;
    }

    if (gate) {
      bowEnv += (1 - bowEnv) * atkC;
      noteAge += invSr;
    } else {
      bowEnv *= relC;
    }

    if (bowEnv < 1e-4 && gate === 0) {
      outL[i] = 0; outR[i] = 0;
      continue;
    }

    curFreq += (targetFreq - curFreq) * slideC;
    vibPh += vibInc; if (vibPh >= 1) vibPh -= 1;
    const vibOnset = clamp((noteAge - 0.2) / 0.35, 0, 1);
    const fMod = curFreq * Math.pow(2, (Math.sin(vibPh * twoPi) * vibCents * vibOnset) / 1200);

    const totalDelay = clamp(sr / Math.max(40, fMod) - 1, 8, MAX_DELAY - 8);
    const dBridge = Math.max(2, totalDelay * beta);
    const dNut = Math.max(2, totalDelay - dBridge);

    const nI0 = Math.floor(dNut), nF = dNut - nI0;
    const bI0 = Math.floor(dBridge), bF = dBridge - bI0;

    const nr0 = (nutIdx - nI0 + MAX_DELAY) & (MAX_DELAY - 1);
    const nr1 = (nr0 - 1 + MAX_DELAY) & (MAX_DELAY - 1);
    const vNut = -(nutBuf[nr0] + nF * (nutBuf[nr1] - nutBuf[nr0]));

    const br0 = (brgIdx - bI0 + MAX_DELAY) & (MAX_DELAY - 1);
    const br1 = (br0 - 1 + MAX_DELAY) & (MAX_DELAY - 1);
    const vBrgRaw = -(brgBuf[br0] + bF * (brgBuf[br1] - brgBuf[br0]));

    // String reflection loss at bridge
    lpState += 0.42 * (vBrgRaw - lpState);
    const vBrg = lpState * 0.992;

    // Bow-string stick-slip interaction
    const vBow = bowEnv * (0.28 + 0.52 * vel);
    const vString = vNut + vBrg;
    const dv = vBow - vString;
    const mu = muD + (muS - muD) * v0 / (v0 + Math.abs(dv));
    const bowDrive = Math.tanh(dv * (1.8 + 4.2 * force * bowEnv)) * mu * force * bowEnv * 0.55;
    const rosinNoise = (Math.random() * 2 - 1) * 0.008 * bowEnv;

    nutBuf[nutIdx] = clamp(vBrg + bowDrive + rosinNoise, -2.5, 2.5);
    brgBuf[brgIdx] = clamp(vNut + bowDrive, -2.5, 2.5);
    nutIdx = (nutIdx + 1) & (MAX_DELAY - 1);
    brgIdx = (brgIdx + 1) & (MAX_DELAY - 1);

    // DC block on bridge force
    const brgForce = vBrg - dcX + 0.995 * dcY;
    dcX = vBrg; dcY = brgForce;

    // Modal body radiation (A0 + B1- + B1+ + direct HF bridge hill)
    const y1 = c1 * m1y1 - r1sq * m1y2 + brgForce * 0.06;
    m1y2 = m1y1; m1y1 = y1;
    const y2 = c2 * m2y1 - r2sq * m2y2 + brgForce * 0.045;
    m2y2 = m2y1; m2y1 = y2;
    const y3 = c3 * m3y1 - r3sq * m3y2 + brgForce * 0.035;
    m3y2 = m3y1; m3y1 = y3;

    const sigL = (brgForce * 0.35 + y1 * 0.75 + y2 * 0.65 + y3 * 0.45) * bowEnv;
    const sigR = (brgForce * 0.35 + y1 * 0.65 + y2 * 0.55 + y3 * 0.65) * bowEnv;

    outL[i] = Math.tanh(sigL * lvl * 1.4);
    outR[i] = Math.tanh(sigR * lvl * 1.4);
  }
}
