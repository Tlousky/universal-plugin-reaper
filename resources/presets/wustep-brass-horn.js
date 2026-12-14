// Orchestral Brass (Trumpet & French Horn) — lip-reed valve + waveguide bore
// Adapted from wustep/instruments (packages/engine/src/core/brass.ts, lipcone.ts)
// Original work Copyright (c) 2026 Stephen Wu — MIT License
// Source: https://github.com/wustep/instruments

const brassType = param("Instrument", { min: 0, max: 1, default: 0, step: 1, choices: ["Trumpet", "French Horn"] });
const breath = param("Breath", { min: 0.4, max: 1.4, default: 0.95 });
const lipTune = param("Lip Tension", { min: -0.5, max: 0.5, default: 0.0, unit: "st" });
const bellBright = param("Bell Bright", { min: 600, max: 5500, default: 2200, unit: "Hz", curve: "log" });
const vibDepth = param("Vibrato", { min: 0, max: 20, default: 5, unit: "ct" });
const level = param("Level", { min: 0, max: 0.8, default: 0.42 });

const MAX_DELAY = 2048;
const boreBuf = new Float32Array(MAX_DELAY);
let boreIdx = 0;
let lipY1 = 0, lipY2 = 0;
let bellLp = 0, dcX = 0, dcY = 0;

let activeNote = -1, gate = 0, vel = 0;
let curFreq = 349.23, targetFreq = 349.23;
let breathEnv = 0, vibPh = 0, noteAge = 0;

function processBlock(inputs, outputs, frames, midi, midiCount) {
  const outL = outputs[0], outR = outputs[1];
  const sr = sampleRate, invSr = 1 / sr;
  const isHorn = brassType.value >= 0.5;
  const brScale = breath.value;
  const lipOffset = lipTune.value;
  const bellFc = isHorn ? Math.min(bellBright.value, 1800) : bellBright.value;
  const bellCoef = clamp(1 - Math.exp(-2 * Math.PI * bellFc * invSr), 0.04, 0.88);
  const vibCt = vibDepth.value;
  const atkC = 1 - Math.exp(-invSr / (isHorn ? 0.036 : 0.022));
  const relC = Math.exp(-invSr / 0.055);
  const slideC = 1 - Math.exp(-invSr / 0.015);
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
    vibPh += 5.2 * invSr; if (vibPh >= 1) vibPh -= 1;
    const vibOn = clamp((noteAge - 0.28) / 0.4, 0, 1);
    const fPlay = curFreq * Math.pow(2, (Math.sin(vibPh * twoPi) * vibCt * vibOn) / 1200);

    // Bore waveguide round trip
    const dBore = clamp(sr / Math.max(55, fPlay) - 2.0, 5, MAX_DELAY - 6);
    const bI = Math.floor(dBore), bF = dBore - bI;
    const br0 = (boreIdx - bI + MAX_DELAY) & (MAX_DELAY - 1);
    const br1 = (br0 - 1 + MAX_DELAY) & (MAX_DELAY - 1);
    const boreOut = boreBuf[br0] + bF * (boreBuf[br1] - boreBuf[br0]);

    // Bell reflects lows back into the bore and radiates highs
    bellLp += bellCoef * (boreOut - bellLp);
    const reflected = bellLp * (isHorn ? 0.94 : 0.92);

    // Mass-spring lip resonator tuned slightly below the note (LIP_BELOW = 0.3 st)
    const fLip = fPlay * Math.pow(2, (lipOffset - 0.3) / 12);
    const rLip = 0.985;
    const wLip = twoPi * Math.min(fLip, sr * 0.4) * invSr;
    const a1 = -2 * rLip * Math.cos(wLip);
    const a2 = rLip * rLip;

    const pMouth = breathEnv * brScale * (0.45 + 0.55 * vel);
    const pDiff = pMouth - reflected;
    const lipPos = clamp(0.032 * pDiff - a1 * lipY1 - a2 * lipY2, -1.5, 1.5);
    lipY2 = lipY1; lipY1 = lipPos;

    // Squared lip-opening flow law (louder = brighter naturally)
    const open = lipPos > 0 ? lipPos : 0;
    const flow = Math.tanh(open * open * 3.8 + open * 0.45) * pMouth;
    const airNoise = (Math.random() * 2 - 1) * 0.015 * pMouth;

    boreBuf[boreIdx] = clamp(reflected + flow + airNoise, -2.5, 2.5);
    boreIdx = (boreIdx + 1) & (MAX_DELAY - 1);

    // Radiated bell output (high-pass complement + warm bore body)
    const bellRad = boreOut - bellLp;
    const clean = bellRad - dcX + 0.99 * dcY;
    dcX = bellRad; dcY = clean;

    const tone = isHorn ? (clean * 0.95 + bellLp * 0.32) : (clean * 1.35 + bellLp * 0.16);
    const out = Math.tanh(tone * lvl * 1.15);
    outL[i] = out;
    outR[i] = out;
  }
}
