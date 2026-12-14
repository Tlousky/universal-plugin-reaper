// SH-101 Sub Lead — 4-voice polyphonic classic subtractive synth (MIT)
const sawLvl = param("Saw", { min: 0, max: 1, default: 0.7 });
const pulseLvl = param("Pulse", { min: 0, max: 1, default: 0.6 });
const subLvl = param("Sub -1 Oct", { min: 0, max: 1, default: 0.45 });
const noiseLvl = param("Noise", { min: 0, max: 0.5, default: 0.05 });
const pw = param("Pulse Width", { min: 0.1, max: 0.9, default: 0.35 });
const cutoff = param("Cutoff", { min: 100, max: 12000, default: 2200, unit: "Hz", curve: "log" });
const reso = param("Resonance", { min: 0.5, max: 8, default: 1.8 });
const envAmt = param("Env Mod", { min: 0, max: 6000, default: 2000, unit: "Hz" });
const level = param("Level", { min: 0, max: 0.8, default: 0.3 });

const MAX_VOICES = 4;
const voices = Array.from({ length: MAX_VOICES }, () => ({
  active: false, gate: false, note: 0, age: 0, vel: 0, freq: 220,
  ph: 0, phSub: 0, env: 0, stage: 0, ic1: 0, ic2: 0
}));
let serial = 0;

function allocVoice(note, vel) {
  let v = voices.find(x => x.active && x.note === note) ||
          voices.find(x => !x.active) ||
          voices.reduce((a, b) => a.age < b.age ? a : b);
  v.active = true; v.gate = true; v.note = note; v.age = ++serial;
  v.vel = vel;
  v.freq = 440 * Math.pow(2, (note - 69) / 12);
  v.stage = 1;
}

function processBlock(inputs, outputs, frames, midi, midiCount) {
  const outL = outputs[0], outR = outputs[1];
  const sr = sampleRate, invSr = 1 / sr;
  const sL = sawLvl.value, pL = pulseLvl.value, subL = subLvl.value, nL = noiseLvl.value;
  const pWidth = pw.value;
  const pwDc = 2 * pWidth - 1;
  const baseCut = cutoff.value, envA = envAmt.value;
  const k = 1 / Math.max(0.5, reso.value);
  const atkStep = invSr / 0.005;
  const decC = Math.exp(-invSr / 0.22);
  const relC = Math.exp(-invSr / 0.18);
  const lvl = level.value;
  const maxFc = sr * 0.42;

  let mi = 0;
  for (let i = 0; i < frames; i++) {
    while (mi < midiCount) {
      const o = mi * 8;
      if ((midi[o] | (midi[o + 1] << 8)) > i) break;
      const st = midi[o + 3] & 0xF0, n = midi[o + 4], v = midi[o + 5];
      if (st === 0x90 && v > 0) allocVoice(n, v / 127);
      else if (st === 0x80 || (st === 0x90 && v === 0)) {
        for (let j = 0; j < MAX_VOICES; j++) {
          if (voices[j].active && voices[j].note === n) { voices[j].gate = false; voices[j].stage = 3; }
        }
      }
      mi++;
    }

    let mix = 0;
    for (let j = 0; j < MAX_VOICES; j++) {
      const v = voices[j];
      if (!v.active) continue;
      if (v.stage === 1) {
        v.env += atkStep;
        if (v.env >= 1) { v.env = 1; v.stage = 2; }
      } else if (v.stage === 2) {
        v.env = 0.65 + (v.env - 0.65) * decC;
      } else {
        v.env *= relC;
        if (v.env < 1e-4) { v.env = 0; v.active = false; continue; }
      }

      v.ph += v.freq * invSr; if (v.ph >= 1) v.ph -= 1;
      v.phSub += v.freq * 0.5 * invSr; if (v.phSub >= 1) v.phSub -= 1;

      const saw = v.ph * 2 - 1;
      const pls = (v.ph < pWidth ? 1 : -1) - pwDc;
      const sub = v.phSub < 0.5 ? 1 : -1;
      const nse = Math.random() * 2 - 1;
      const osc = (saw * sL + pls * pL + sub * subL + nse * nL) * 0.5;

      let fc = baseCut + v.env * envA;
      if (fc < 60) fc = 60; else if (fc > maxFc) fc = maxFc;

      const g = Math.tan(Math.PI * fc * invSr);
      const a1 = 1 / (1 + g * (g + k));
      const a2 = g * a1;
      const a3 = g * a2;
      const v3 = osc - v.ic2;
      const v1 = a1 * v.ic1 + a2 * v3;
      const v2 = v.ic2 + a2 * v.ic1 + a3 * v3;
      v.ic1 = 2 * v1 - v.ic1;
      v.ic2 = 2 * v2 - v.ic2;

      mix += v2 * v.env * (0.4 + 0.6 * v.vel);
    }

    const out = Math.tanh(mix * lvl * 0.65);
    outL[i] = out;
    outR[i] = out;
  }
}
