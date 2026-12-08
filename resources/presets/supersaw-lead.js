// Supersaw Swarm Lead — 7-oscillator detuned stereo supersaw (fast processBlock, MIT)
const detune = param("Detune", { min: 0, max: 50, default: 22, unit: "ct" });
const mixSide = param("Swarm Mix", { min: 0, max: 1, default: 0.75 });
const cutoff = param("Cutoff", { min: 200, max: 14000, default: 5200, unit: "Hz", curve: "log" });
const reso = param("Resonance", { min: 0.5, max: 5, default: 1.2 });
const attack = param("Attack", { min: 0.002, max: 0.8, default: 0.01, unit: "s", curve: "log" });
const release = param("Release", { min: 0.04, max: 2.5, default: 0.35, unit: "s", curve: "log" });
const level = param("Level", { min: 0, max: 0.5, default: 0.18 });

const MAX_VOICES = 6;
const OFFSETS = [-1.0, -0.62, -0.28, 0.0, 0.28, 0.62, 1.0];
const PAN_L = OFFSETS.map(o => 1 - (0.5 + o * 0.42));
const PAN_R = OFFSETS.map(o => 0.5 + o * 0.42);
const voices = Array.from({ length: MAX_VOICES }, () => ({
  active: false, gate: false, note: 0, vel: 0, freq: 220, env: 0, age: 0,
  ph: new Float64Array(7), lpL: 0, bpL: 0, lpR: 0, bpR: 0
}));
let serial = 0;

function allocVoice(note, vel) {
  let v = voices.find(x => !x.active) || voices.reduce((a, b) => a.age < b.age ? a : b);
  v.active = true; v.gate = true; v.note = note; v.vel = vel;
  v.freq = 440 * Math.pow(2, (note - 69) / 12);
  v.age = ++serial;
  v.lpL = v.bpL = v.lpR = v.bpR = 0;
  for (let i = 0; i < 7; i++) v.ph[i] = (i * 0.137) % 1;
}

function processBlock(inputs, outputs, frames, midi, midiCount) {
  const outL = outputs[0], outR = outputs[1];
  const d = detune.value, side = mixSide.value * 0.55, lvl = level.value * 0.32;
  const fc = clamp(cutoff.value, 120, sampleRate * 0.4);
  const fCoef = Math.min(0.85, 2 * Math.sin(Math.PI * fc / sampleRate));
  const qCoef = 1 / Math.max(0.5, reso.value);
  const atkInc = 1 / Math.max(1, attack.value * sampleRate);
  const relMul = Math.exp(-4.6 / Math.max(1, release.value * sampleRate));
  const ratios = OFFSETS.map(o => Math.pow(2, (o * d) / 1200) / sampleRate);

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

    let mixL = 0, mixR = 0;
    for (let k = 0; k < MAX_VOICES; k++) {
      const v = voices[k];
      if (!v.active) continue;
      if (v.gate) { v.env += atkInc; if (v.env > 1) v.env = 1; }
      else { v.env *= relMul; if (v.env < 1e-4) { v.active = false; continue; } }

      const f = v.freq, ph = v.ph;
      let sL = 0, sR = 0;
      for (let j = 0; j < 7; j++) {
        let p = ph[j] + f * ratios[j];
        if (p >= 1) p -= 1;
        ph[j] = p;
        const s = (p * 2 - 1) * (j === 3 ? 1.0 : side);
        sL += s * PAN_L[j];
        sR += s * PAN_R[j];
      }
      v.lpL += fCoef * v.bpL;
      v.bpL += fCoef * (sL - v.lpL - qCoef * v.bpL);
      v.lpR += fCoef * v.bpR;
      v.bpR += fCoef * (sR - v.lpR - qCoef * v.bpR);

      const g = v.env * lvl * (0.4 + 0.6 * v.vel);
      mixL += v.lpL * g;
      mixR += v.lpR * g;
    }
    outL[i] = Math.tanh(mixL);
    outR[i] = Math.tanh(mixR);
  }
}
