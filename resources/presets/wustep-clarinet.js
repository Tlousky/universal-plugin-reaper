// Bb Clarinet — single-reed nonlinear valve + quarter-wave cylindrical bore
// Adapted from wustep/instruments (packages/engine/src/core/clarinet.ts)
// Original work Copyright (c) 2026 Stephen Wu — MIT License
// Source: https://github.com/wustep/instruments

const breath = param("Breath", { min: 0.45, max: 1.15, default: 0.78 });
const embouchure = param("Reed Stiff", { min: 0.2, max: 0.75, default: 0.42 });
const toneCutoff = param("Tone Holes", { min: 800, max: 3500, default: 1550, unit: "Hz", curve: "log" });
const noiseAmt = param("Breath Noise", { min: 0, max: 0.15, default: 0.025 });
const vibDepth = param("Vibrato", { min: 0, max: 0.08, default: 0.015 });
const level = param("Level", { min: 0, max: 0.8, default: 0.42 });

const MAX_DELAY = 2048;
const boreBuf = new Float32Array(MAX_DELAY);
let boreIdx = 0;
let lpRef = 0, radPrev = 0, dcX = 0, dcY = 0;

let activeNote = -1, gate = 0, vel = 0;
let curFreq = 261.63, targetFreq = 261.63;
let breathEnv = 0, vibPh = 0;

function processBlock(inputs, outputs, frames, midi, midiCount) {
  const outL = outputs[0], outR = outputs[1];
  const sr = sampleRate, invSr = 1 / sr;
  const brParam = breath.value;
  const zeta = embouchure.value;
  const lpCoef = clamp(1 - Math.exp(-2 * Math.PI * toneCutoff.value * invSr), 0.05, 0.85);
  const nAmt = noiseAmt.value;
  const vDepth = vibDepth.value;
  const atkC = 1 - Math.exp(-invSr / 0.024);
  const relC = Math.exp(-invSr / 0.042);
  const slideC = 1 - Math.exp(-invSr / 0.012);
  const lvl = level.value;
  const twoPi = 2 * Math.PI;

  let mi = 0;
  for (let i = 0; i < frames; i++) {
    while (mi < midiCount) {
      const o = mi * 8;
      if ((midi[o] | (midi[o + 1] << 8)) > i) break;
      const st = midi[o + 3] & 0xF0, n = midi[o + 4], v = midi[o + 5];
      if (st === 0x90 && v > 0) {
        const f = 440 * Math.pow(2, (n - 69) / 12);
        if (gate === 0) curFreq = f;
        targetFreq = f; activeNote = n; gate = 1; vel = v / 127;
      } else if (st === 0x80 || (st === 0x90 && v === 0)) {
        if (n === activeNote) gate = 0;
      }
      mi++;
    }

    if (gate) breathEnv += (1 - breathEnv) * atkC;
    else breathEnv *= relC;

    if (breathEnv < 1e-4 && gate === 0) {
      outL[i] = 0; outR[i] = 0;
      continue;
    }

    curFreq += (targetFreq - curFreq) * slideC;
    vibPh += 5.0 * invSr; if (vibPh >= 1) vibPh -= 1;

    // Quarter-wave cylindrical bore round trip = 0.5 * period (inverted reflection -> odd harmonics)
    const dBore = clamp(sr / (2 * Math.max(80, curFreq)) - 1.5, 4, MAX_DELAY - 6);
    const bI = Math.floor(dBore), bF = dBore - bI;
    const br0 = (boreIdx - bI + MAX_DELAY) & (MAX_DELAY - 1);
    const br1 = (br0 - 1 + MAX_DELAY) & (MAX_DELAY - 1);
    const boreInc = boreBuf[br0] + bF * (boreBuf[br1] - boreBuf[br0]);

    // Inverted reflection through open-hole lattice low-pass (~1.5 kHz, Benade 1960)
    lpRef += lpCoef * (boreInc - lpRef);
    const a = -0.94 * lpRef;

    // Quasi-static single reed characteristic (Dalmont, Gilbert & Ollivier 2003):
    // x = max(0, 1 - delta), u = zeta * x * sqrt(|delta|) * sgn(delta)
    const pm = breathEnv * brParam * (0.58 + 0.42 * vel) * (1 + Math.sin(vibPh * twoPi) * vDepth);
    const turb = (Math.random() * 2 - 1) * nAmt * pm;
    const delta = pm + turb - 2 * a;
    let u = 0;
    if (delta < 1) {
      const x = 1 - delta;
      const ad = Math.abs(delta);
      u = zeta * x * Math.sqrt(ad) * (delta >= 0 ? 1 : -1);
    }
    const pMouthpiece = clamp(2 * a + u, -2.0, 2.0);
    const outgoing = pMouthpiece - a;

    boreBuf[boreIdx] = outgoing;
    boreIdx = (boreIdx + 1) & (MAX_DELAY - 1);

    // Radiated wave from open tone holes (incident - reflected, differentiated)
    const radRaw = boreInc - lpRef * 0.94;
    const radDiff = radRaw - radPrev;
    radPrev = radRaw;
    const clean = radDiff - dcX + 0.99 * dcY;
    dcX = radDiff; dcY = clean;

    const out = Math.tanh((clean * 2.4 + lpRef * 0.55) * lvl);
    outL[i] = out;
    outR[i] = out;
  }
}
