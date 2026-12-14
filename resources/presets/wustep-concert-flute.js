// Concert Flute — air-jet waveguide bore with overblow and breath vibrato
// Adapted from wustep/instruments (packages/engine/src/core/flute.ts)
// Original work Copyright (c) 2026 Stephen Wu — MIT License
// Source: https://github.com/wustep/instruments

const breath = param("Breath", { min: 0.4, max: 1.5, default: 0.95 });
const embouchure = param("Embouchure", { min: 0.65, max: 1.45, default: 1.0 });
const noiseAmt = param("Air Noise", { min: 0, max: 0.25, default: 0.06 });
const vibDepth = param("Vibrato", { min: 0, max: 0.16, default: 0.05 });
const vibRate = param("Vib Rate", { min: 3.5, max: 7.0, default: 4.9, unit: "Hz" });
const level = param("Level", { min: 0, max: 0.8, default: 0.45 });

const MAX_DELAY = 2048;
const boreBuf = new Float32Array(MAX_DELAY);
const jetBuf = new Float32Array(MAX_DELAY);
let boreIdx = 0, jetIdx = 0;
let lpBore = 0, dcX = 0, dcY = 0;

let activeNote = -1, gate = 0, vel = 0;
let curFreq = 523.25, targetFreq = 523.25;
let breathEnv = 0, vibPh = 0, noteAge = 0;

function processBlock(inputs, outputs, frames, midi, midiCount) {
  const outL = outputs[0], outR = outputs[1];
  const sr = sampleRate, invSr = 1 / sr;
  const brScale = breath.value;
  const emb = embouchure.value;
  const nAmt = noiseAmt.value;
  const vDepth = vibDepth.value;
  const vInc = vibRate.value * invSr;
  const atkC = 1 - Math.exp(-invSr / 0.032);
  const relC = Math.exp(-invSr / 0.055);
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
        // Keep within concert flute range C4..C7 (MIDI 60..96) if too low
        let p = n;
        while (p < 55) p += 12;
        const f = 440 * Math.pow(2, (p - 69) / 12);
        if (gate === 0) { curFreq = f; noteAge = 0; }
        targetFreq = f; activeNote = n; gate = 1; vel = v / 127;
      } else if (st === 0x80 || (st === 0x90 && v === 0)) {
        if (n === activeNote) gate = 0;
      }
      mi++;
    }

    if (gate) {
      breathEnv += (1 - breathEnv) * atkC;
      noteAge += invSr;
    } else {
      breathEnv *= relC;
    }

    if (breathEnv < 1e-4 && gate === 0) {
      outL[i] = 0; outR[i] = 0;
      continue;
    }

    curFreq += (targetFreq - curFreq) * slideC;
    vibPh += vInc; if (vibPh >= 1) vibPh -= 1;
    const vibOn = clamp((noteAge - 0.25) / 0.45, 0, 1);
    const vib = Math.sin(vibPh * twoPi) * vDepth * vibOn;

    const dBore = clamp(sr / Math.max(120, curFreq) - 2.0, 6, MAX_DELAY - 6);
    const bI = Math.floor(dBore), bF = dBore - bI;
    const br0 = (boreIdx - bI + MAX_DELAY) & (MAX_DELAY - 1);
    const br1 = (br0 - 1 + MAX_DELAY) & (MAX_DELAY - 1);
    const boreOut = boreBuf[br0] + bF * (boreBuf[br1] - boreBuf[br0]);

    // Foot end reflection with wall/radiation low-pass loss
    lpBore += 0.48 * (boreOut - lpBore);
    const reflected = lpBore * 0.96;

    // Air jet convection delay tau_j ~ 0.5 * period * embouchure (open-open flute tube)
    const dJet = clamp(dBore * 0.5 * emb, 2, MAX_DELAY - 6);
    const jI = Math.floor(dJet), jF = dJet - jI;
    const jr0 = (jetIdx - jI + MAX_DELAY) & (MAX_DELAY - 1);
    const jr1 = (jr0 - 1 + MAX_DELAY) & (MAX_DELAY - 1);
    const jetDelayed = jetBuf[jr0] + jF * (jetBuf[jr1] - jetBuf[jr0]);

    // Breath pressure + turbulence noise
    const pBreath = breathEnv * brScale * (0.68 + 0.32 * vel) * (1 + vib);
    const turb = (Math.random() * 2 - 1) * nAmt * pBreath;

    // Jet excitation into delay line (air jet deflected by acoustic bore flow)
    const jetIn = pBreath + turb - reflected * 0.55;
    jetBuf[jetIdx] = clamp(jetIn, -2.5, 2.5);
    jetIdx = (jetIdx + 1) & (MAX_DELAY - 1);

    // Saturating labium jet-split law (self-oscillating flute nonlinearity)
    const jd = clamp(jetDelayed, -1.5, 1.5);
    const jetFlow = jd - jd * jd * jd;
    const boreIn = clamp(0.92 * reflected + 0.55 * jetFlow, -2.2, 2.2);
    boreBuf[boreIdx] = boreIn;
    boreIdx = (boreIdx + 1) & (MAX_DELAY - 1);

    // Open-end radiation (high-pass / derivative)
    const rad = boreOut - dcX + 0.985 * dcY;
    dcX = boreOut; dcY = rad;

    const out = Math.tanh((rad * 0.75 + turb * 0.22) * lvl);
    outL[i] = out;
    outR[i] = out;
  }
}
