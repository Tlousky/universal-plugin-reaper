// Orchestral Brass (Trumpet & French Horn) — 4-voice polyphonic lip-brass + bell formant + hall room
// Adapted from wustep/instruments (packages/engine/src/core/brass.ts, lipcone.ts, post.ts)
// Original work Copyright (c) 2026 Stephen Wu — MIT License
// Source: https://github.com/wustep/instruments

const brassType = param("Instrument", { min: 0, max: 1, default: 0, step: 1, choices: ["Trumpet", "French Horn"] });
const breath = param("Breath", { min: 0.3, max: 1.3, default: 0.9 });
const bellBright = param("Bell Bright", { min: 700, max: 5200, default: 2100, unit: "Hz", curve: "log" });
const vibDepth = param("Vibrato", { min: 0, max: 20, default: 6, unit: "ct" });
const roomMix = param("Room", { min: 0, max: 0.75, default: 0.38 });
const level = param("Level", { min: 0, max: 0.85, default: 0.48 });

const MAX_VOICES = 4;
const voices = Array.from({ length: MAX_VOICES }, () => ({
  active: false, gate: false, note: 0, age: 0, vel: 0, freq: 349.23,
  ph: 0, env: 0, brEnv: 0, vibPh: 0, noteAge: 0,
  lp1: 0, lp2: 0, bp1: 0, bp2: 0, panL: 0.5, panR: 0.5
}));
let serial = 0;

// 4-line Hadamard FDN concert-hall Room (adapted from post.ts)
const R_LENS = [1187, 1483, 1811, 2131];
const rBufs = R_LENS.map(n => new Float32Array(n));
const rIdx = new Int32Array(4);
const rLp = new Float64Array(4);

function allocVoice(note, vel) {
  let v = voices.find(x => x.active && x.note === note) ||
          voices.find(x => !x.active) ||
          voices.reduce((a, b) => a.age < b.age ? a : b);
  v.active = true; v.gate = true; v.note = note; v.age = ++serial;
  v.vel = vel;
  v.freq = 440 * Math.pow(2, (note - 69) / 12);
  v.noteAge = 0;
  v.brEnv = 0;
  v.vibPh = (serial * 0.21) % 1;
  const pan = clamp((note - 45) / 40, 0.22, 0.78);
  v.panL = Math.cos(pan * Math.PI * 0.5);
  v.panR = Math.sin(pan * Math.PI * 0.5);
}

function processBlock(inputs, outputs, frames, midi, midiCount) {
  const outL = outputs[0], outR = outputs[1];
  const sr = sampleRate, invSr = 1 / sr;
  const isHorn = brassType.value >= 0.5;
  const brScale = breath.value;
  const baseFc = isHorn ? Math.min(bellBright.value, 1450) : bellBright.value;
  const vibCt = vibDepth.value;
  const rMix = roomMix.value;
  const lvl = level.value;
  const twoPi = 2 * Math.PI;

  const atkC = 1 - Math.exp(-invSr / (isHorn ? 0.048 : 0.026));
  const brAtkC = 1 - Math.exp(-invSr / (isHorn ? 0.095 : 0.055));
  const relC = Math.exp(-invSr / 0.075);

  // Bell formant peaking filter (Trumpet ~1350 Hz, French Horn ~520 Hz)
  const fForm = isHorn ? 520 : 1350;
  const fFormC = Math.min(0.8, 2 * Math.sin(Math.PI * fForm * invSr));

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
      if (v.gate) {
        v.env += (1 - v.env) * atkC;
        v.brEnv += (1 - v.brEnv) * brAtkC;
        v.noteAge += invSr;
      } else {
        v.env *= relC;
        v.brEnv *= relC;
        if (v.env < 1e-4) { v.active = false; continue; }
      }

      v.vibPh += 5.1 * invSr; if (v.vibPh >= 1) v.vibPh -= 1;
      const vibOn = clamp((v.noteAge - 0.26) / 0.38, 0, 1);
      // Slight lip-attack pitch scoop settling in 25ms, then exact concert pitch
      const scoop = 1 - 0.004 * Math.exp(-v.noteAge / 0.022);
      const fPlay = v.freq * scoop * Math.pow(2, (Math.sin(v.vibPh * twoPi) * vibCt * vibOn) / 1200);

      v.ph += fPlay * invSr;
      if (v.ph >= 1) v.ph -= 1;

      // Nonlinear brass wave steepening: loud = richer harmonics (exact harmonic series)
      const dyn = v.brEnv * brScale * (0.35 + 0.65 * v.vel);
      const w = v.ph * twoPi;
      const saw = v.ph * 2 - 1;
      const lipWave = Math.sin(w + (isHorn ? 0.9 : 1.35) * dyn * Math.sin(w)) * 0.62 + saw * (0.28 + 0.25 * dyn);
      const breathNoise = (Math.random() * 2 - 1) * 0.018 * v.env * (1 + 1.5 * Math.exp(-v.noteAge / 0.035));
      const src = lipWave + breathNoise;

      // 2-pole dynamic bell lowpass (opens with breath/velocity)
      const fc = clamp(baseFc * (0.28 + 0.95 * dyn), 220, sr * 0.42);
      const a = 1 - Math.exp(-twoPi * fc * invSr);
      v.lp1 += a * (src - v.lp1);
      v.lp2 += a * (v.lp1 - v.lp2);

      // Gentle bell resonance formant
      v.bp1 += fFormC * (v.lp2 - v.bp2 - 0.65 * v.bp1);
      v.bp2 += fFormC * v.bp1;

      const s = (v.lp2 * 0.78 + v.bp1 * (isHorn ? 0.32 : 0.45)) * v.env * (0.45 + 0.55 * v.vel);
      mixL += s * v.panL;
      mixR += s * v.panR;
    }

    // 4-line Hadamard FDN concert-hall Room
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
    const wetL = (d0 + d2) * 0.55, wetR = (d1 + d3) * 0.55;

    outL[i] = Math.tanh((mixL * (1 - 0.3 * rMix) + wetL * rMix) * lvl);
    outR[i] = Math.tanh((mixR * (1 - 0.3 * rMix) + wetR * rMix) * lvl);
  }
}
