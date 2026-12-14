// Orchestral Brass (Trumpet & French Horn) — 4-voice polyphonic lip-reed + waveguide bore
// Adapted from wustep/instruments (packages/engine/src/core/brass.ts, lipcone.ts)
// Original work Copyright (c) 2026 Stephen Wu — MIT License
// Source: https://github.com/wustep/instruments

const brassType = param("Instrument", { min: 0, max: 1, default: 0, step: 1, choices: ["Trumpet", "French Horn"] });
const breath = param("Breath", { min: 0.4, max: 1.4, default: 0.95 });
const lipTune = param("Lip Tension", { min: -0.5, max: 0.5, default: 0.0, unit: "st" });
const bellBright = param("Bell Bright", { min: 600, max: 5500, default: 2200, unit: "Hz", curve: "log" });
const vibDepth = param("Vibrato", { min: 0, max: 20, default: 5, unit: "ct" });
const level = param("Level", { min: 0, max: 0.8, default: 0.42 });

const MAX_VOICES = 4;
const MAX_DELAY = 1024;
const voices = Array.from({ length: MAX_VOICES }, () => ({
  active: false, gate: false, note: 0, age: 0, vel: 0, freq: 349.23,
  boreBuf: new Float32Array(MAX_DELAY), boreIdx: 0,
  lipY1: 0, lipY2: 0, bellLp: 0, dcX: 0, dcY: 0,
  breathEnv: 0, vibPh: 0, noteAge: 0, panL: 0.5, panR: 0.5
}));
let serial = 0;

function allocVoice(note, vel) {
  let v = voices.find(x => x.active && x.note === note) ||
          voices.find(x => !x.active) ||
          voices.reduce((a, b) => a.age < b.age ? a : b);
  v.active = true; v.gate = true; v.note = note; v.age = ++serial;
  v.vel = vel;
  v.freq = 440 * Math.pow(2, (note - 69) / 12);
  v.noteAge = 0;
  v.vibPh = (serial * 0.19) % 1;
  const pan = clamp((note - 45) / 40, 0.2, 0.8);
  v.panL = Math.cos(pan * Math.PI * 0.5);
  v.panR = Math.sin(pan * Math.PI * 0.5);
}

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
  const lvl = level.value;
  const twoPi = 2 * Math.PI;
  const rLip = 0.985;
  const a2 = rLip * rLip;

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

      v.vibPh += 5.2 * invSr; if (v.vibPh >= 1) v.vibPh -= 1;
      const vibOn = clamp((v.noteAge - 0.28) / 0.4, 0, 1);
      const fPlay = v.freq * Math.pow(2, (Math.sin(v.vibPh * twoPi) * vibCt * vibOn) / 1200);

      const dBore = clamp(sr / Math.max(55, fPlay) - 2.0, 5, MAX_DELAY - 6);
      const bI = Math.floor(dBore), bF = dBore - bI;
      const br0 = (v.boreIdx - bI + MAX_DELAY) & (MAX_DELAY - 1);
      const br1 = (br0 - 1 + MAX_DELAY) & (MAX_DELAY - 1);
      const boreOut = v.boreBuf[br0] + bF * (v.boreBuf[br1] - v.boreBuf[br0]);

      v.bellLp += bellCoef * (boreOut - v.bellLp);
      const reflected = v.bellLp * (isHorn ? 0.94 : 0.92);

      const fLip = fPlay * Math.pow(2, (lipOffset - 0.3) / 12);
      const wLip = twoPi * Math.min(fLip, sr * 0.4) * invSr;
      const a1 = -2 * rLip * Math.cos(wLip);

      const pMouth = v.breathEnv * brScale * (0.45 + 0.55 * v.vel);
      const lipPos = clamp(0.032 * (pMouth - reflected) - a1 * v.lipY1 - a2 * v.lipY2, -1.5, 1.5);
      v.lipY2 = v.lipY1; v.lipY1 = lipPos;

      const open = lipPos > 0 ? lipPos : 0;
      const flow = Math.tanh(open * open * 3.8 + open * 0.45) * pMouth;
      const airNoise = (Math.random() * 2 - 1) * 0.015 * pMouth;

      v.boreBuf[v.boreIdx] = clamp(reflected + flow + airNoise, -2.5, 2.5);
      v.boreIdx = (v.boreIdx + 1) & (MAX_DELAY - 1);

      // DC-block the full combined bell + bore output
      const rawTone = isHorn ? ((boreOut - v.bellLp) * 0.95 + v.bellLp * 0.32) : ((boreOut - v.bellLp) * 1.35 + v.bellLp * 0.16);
      const clean = rawTone - v.dcX + 0.992 * v.dcY;
      v.dcX = rawTone; v.dcY = clean;

      mixL += clean * v.panL;
      mixR += clean * v.panR;
    }

    outL[i] = Math.tanh(mixL * lvl);
    outR[i] = Math.tanh(mixR * lvl);
  }
}
