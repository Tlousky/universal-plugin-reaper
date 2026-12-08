// Plaits Macro VA & Wavefolder — inspired by Mutable Instruments Plaits (fast processBlock, MIT)
const harmonics = param("Harmonics", { min: 0, max: 1, default: 0.35 });
const timbre = param("Timbre (Fold)", { min: 0, max: 1, default: 0.45 });
const morph = param("Morph", { min: 0, max: 1, default: 0.4 });
const attack = param("Attack", { min: 0.002, max: 1.5, default: 0.015, unit: "s", curve: "log" });
const release = param("Release", { min: 0.03, max: 2.5, default: 0.4, unit: "s", curve: "log" });
const level = param("Level", { min: 0, max: 0.5, default: 0.18 });

const MAX_VOICES = 6;
const voices = Array.from({ length: MAX_VOICES }, () => ({
  active: false, gate: false, note: 0, vel: 0, dt: 0, p1: 0, p2: 0, env: 0, lp: 0, bp: 0, age: 0
}));
let serial = 0;

function allocVoice(note, vel) {
  let v = voices.find(x => !x.active) || voices.reduce((a, b) => a.age < b.age ? a : b);
  v.active = true; v.gate = true; v.note = note; v.vel = vel;
  v.dt = (440 * Math.pow(2, (note - 69) / 12)) / sampleRate;
  v.age = ++serial; v.lp = v.bp = 0;
}

function processBlock(inputs, outputs, frames, midi, midiCount) {
  const outL = outputs[0], outR = outputs[1];
  const det = 1 + harmonics.value * 0.03, timb = timbre.value, m = morph.value;
  const pw = 0.15 + m * 0.7, foldG = 1 + timb * 5.0, lvl = level.value;
  const atkInc = 1 / Math.max(1, attack.value * sampleRate);
  const relMul = Math.exp(-4.6 / Math.max(1, release.value * sampleRate));
  const sr = sampleRate, twoPi = 2 * Math.PI;

  let mi = 0;
  for (let i = 0; i < frames; i++) {
    while (mi < midiCount) {
      const o = mi * 8;
      if ((midi[o] | (midi[o + 1] << 8)) > i) break;
      const st = midi[o + 3] & 0xF0, n = midi[o + 4], vel = midi[o + 5];
      if (st === 0x90 && vel > 0) allocVoice(n, vel / 127);
      else if (st === 0x80 || (st === 0x90 && vel === 0)) {
        for (let k = 0; k < MAX_VOICES; k++) if (voices[k].active && voices[k].note === n) voices[k].gate = false;
      }
      mi++;
    }

    let sum = 0;
    for (let k = 0; k < MAX_VOICES; k++) {
      const v = voices[k];
      if (!v.active) continue;
      if (v.gate) { v.env += atkInc; if (v.env > 1) v.env = 1; }
      else { v.env *= relMul; if (v.env < 1e-4) { v.active = false; continue; } }

      v.p1 += v.dt; if (v.p1 >= 1) v.p1 -= 1;
      v.p2 += v.dt * det; if (v.p2 >= 1) v.p2 -= 1;
      const saw = (v.p1 * 2 - 1) * 0.55 + (v.p2 * 2 - 1) * 0.45;
      const pls = v.p1 < pw ? 1 : -1;
      const raw = saw * (1 - m) + pls * m;
      const y = raw * foldG;
      const folded = (Math.sin(y) + 0.3 * Math.sin(y * 3)) * 0.65;

      const fc = clamp(900 + timb * 6500 * v.env, 120, sr * 0.4);
      const fCoef = Math.min(0.85, twoPi * fc / sr);
      v.lp += fCoef * v.bp;
      v.bp += fCoef * (folded - v.lp - 0.9 * v.bp);
      sum += v.lp * v.env * lvl * (0.4 + 0.6 * v.vel);
    }
    const out = Math.tanh(sum);
    outL[i] = outR[i] = out;
  }
}
