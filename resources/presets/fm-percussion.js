// FM Metallic Percussion — pitched FM drum/mallet voice (fast processBlock, MIT)
const ratio = param("FM Ratio", { min: 1.0, max: 6.5, default: 2.41 });
const fmIndex = param("FM Index", { min: 0, max: 12, default: 5.5 });
const pitchDrop = param("Pitch Drop", { min: 0, max: 24, default: 7, unit: "st" });
const decay = param("Decay", { min: 0.04, max: 2.0, default: 0.35, unit: "s", curve: "log" });
const clickAmt = param("Click", { min: 0, max: 1, default: 0.25 });
const level = param("Level", { min: 0, max: 0.6, default: 0.3 });

const MAX_VOICES = 6;
const voices = Array.from({ length: MAX_VOICES }, () => ({
  active: false, note: 0, vel: 0, baseDt: 0, pc: 0, pm: 0, env: 0, mEnv: 0, pEnv: 0, age: 0
}));
let serial = 0, rng = 0x51a7b3c9;

function allocVoice(note, vel) {
  let v = voices.find(x => !x.active) || voices.reduce((a, b) => a.age < b.age ? a : b);
  v.active = true; v.note = note; v.vel = vel;
  v.baseDt = (440 * Math.pow(2, (note - 69) / 12)) / sampleRate;
  v.pc = v.pm = 0; v.env = v.mEnv = v.pEnv = 1; v.age = ++serial;
}

function processBlock(inputs, outputs, frames, midi, midiCount) {
  const outL = outputs[0], outR = outputs[1];
  const rat = ratio.value, idx = fmIndex.value, drop = pitchDrop.value / 12;
  const clk = clickAmt.value, lvl = level.value, twoPi = 2 * Math.PI;
  const aDec = Math.exp(-4.6 / Math.max(1, decay.value * sampleRate));
  const mDec = Math.exp(-4.6 / Math.max(1, decay.value * 0.35 * sampleRate));
  const pDec = Math.exp(-4.6 / Math.max(1, 0.035 * sampleRate));

  let mi = 0;
  for (let i = 0; i < frames; i++) {
    while (mi < midiCount) {
      const o = mi * 8;
      if ((midi[o] | (midi[o + 1] << 8)) > i) break;
      const st = midi[o + 3] & 0xF0, n = midi[o + 4], vel = midi[o + 5];
      if (st === 0x90 && vel > 0) allocVoice(n, vel / 127);
      mi++;
    }

    let sum = 0;
    for (let k = 0; k < MAX_VOICES; k++) {
      const v = voices[k];
      if (!v.active) continue;
      v.env *= aDec;
      if (v.env < 1e-4) { v.active = false; continue; }
      v.mEnv *= mDec;
      v.pEnv *= pDec;

      const dt = v.baseDt * (1 + drop * v.pEnv);
      v.pc += dt; if (v.pc >= 1) v.pc -= 1;
      v.pm += dt * rat; if (v.pm >= 1) v.pm -= 1;
      const mod = Math.sin(v.pm * twoPi) * idx * v.mEnv;
      rng ^= rng << 13; rng ^= rng >>> 17; rng ^= rng << 5;
      const nse = ((rng >>> 0) / 2147483648 - 1) * clk * v.pEnv;
      sum += (Math.sin(v.pc * twoPi + mod) + nse) * v.env * lvl * (0.4 + 0.6 * v.vel);
    }
    const y = Math.tanh(sum);
    outL[i] = outR[i] = y;
  }
}
