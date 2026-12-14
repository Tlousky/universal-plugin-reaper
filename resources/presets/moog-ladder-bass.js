// Moog Ladder Synth — 4-voice polyphonic 4-pole cascaded resonant ladder filter (MIT)
const detune = param("Detune", { min: 0, max: 25, default: 6, unit: "ct" });
const subMix = param("Sub Osc", { min: 0, max: 1, default: 0.55 });
const cutoff = param("Cutoff", { min: 60, max: 10000, default: 900, unit: "Hz", curve: "log" });
const reso = param("Resonance", { min: 0, max: 3.6, default: 1.4 });
const envAmt = param("Filter Env", { min: 0, max: 7000, default: 2600, unit: "Hz" });
const decay = param("Decay", { min: 0.04, max: 2.0, default: 0.32, unit: "s", curve: "log" });
const drive = param("Drive", { min: 1, max: 5, default: 1.8 });
const level = param("Level", { min: 0, max: 0.8, default: 0.35 });

const MAX_VOICES = 4;
const voices = Array.from({ length: MAX_VOICES }, () => ({
  active: false, gate: false, note: 0, age: 0, vel: 0, freq: 110,
  ph1: 0, ph2: 0, phSub: 0, ampEnv: 0, fltEnv: 0,
  s1: 0, s2: 0, s3: 0, s4: 0
}));
let serial = 0;

function allocVoice(note, vel) {
  let v = voices.find(x => x.active && x.note === note) ||
          voices.find(x => !x.active) ||
          voices.reduce((a, b) => a.age < b.age ? a : b);
  v.active = true; v.gate = true; v.note = note; v.age = ++serial;
  v.vel = vel;
  v.freq = 440 * Math.pow(2, (note - 69) / 12);
  v.fltEnv = 1;
}

function processBlock(inputs, outputs, frames, midi, midiCount) {
  const outL = outputs[0], outR = outputs[1];
  const sr = sampleRate, invSr = 1 / sr;
  const detMul = Math.pow(2, detune.value / 1200);
  const subM = subMix.value * 0.5;
  const baseCut = cutoff.value, envA = envAmt.value;
  const res = reso.value, drv = drive.value, lvl = level.value;
  const decC = Math.exp(-invSr / Math.max(0.01, decay.value));
  const relC = Math.exp(-invSr / 0.12);
  const atkC = 1 - Math.exp(-invSr / 0.004);
  const twoPiInvSr = 2 * Math.PI * invSr;
  const maxFc = sr * 0.38;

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

    let mix = 0;
    for (let k = 0; k < MAX_VOICES; k++) {
      const v = voices[k];
      if (!v.active) continue;
      if (v.gate) {
        v.ampEnv += (v.ampEnv < 0.99 ? (1 - v.ampEnv) * atkC : (0.55 - v.ampEnv) * (1 - decC));
        v.fltEnv = 0.05 + (v.fltEnv - 0.05) * decC;
      } else {
        v.ampEnv *= relC;
        v.fltEnv *= relC;
        if (v.ampEnv < 1e-4) { v.active = false; continue; }
      }

      v.ph1 += v.freq * invSr; if (v.ph1 >= 1) v.ph1 -= 1;
      v.ph2 += v.freq * detMul * invSr; if (v.ph2 >= 1) v.ph2 -= 1;
      v.phSub += v.freq * 0.5 * invSr; if (v.phSub >= 1) v.phSub -= 1;

      const osc1 = v.ph1 * 2 - 1;
      const osc2 = v.ph2 * 2 - 1;
      const sub = v.phSub < 0.5 ? 1 : -1;
      const x = (osc1 * 0.45 + osc2 * 0.45 + sub * subM) * drv;

      let fc = baseCut + v.fltEnv * envA;
      if (fc < 40) fc = 40; else if (fc > maxFc) fc = maxFc;
      let g = 1 - Math.exp(-twoPiInvSr * fc);
      if (g > 0.82) g = 0.82;

      const u = Math.tanh(x - res * Math.tanh(v.s4));
      v.s1 += g * (u - v.s1);
      v.s2 += g * (v.s1 - v.s2);
      v.s3 += g * (v.s2 - v.s3);
      v.s4 += g * (v.s3 - v.s4);

      mix += v.s4 * v.ampEnv * (0.4 + 0.6 * v.vel);
    }

    const out = Math.tanh(mix * lvl * 0.65);
    outL[i] = out;
    outR[i] = out;
  }
}
