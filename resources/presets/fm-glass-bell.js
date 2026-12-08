// FM Glass Bell — Chowning / DX inharmonic FM bell (fast processBlock, MIT)
const ratio = param("Mod Ratio", { min: 0.5, max: 8.0, default: 2.756 });
const index = param("FM Index", { min: 0, max: 10, default: 4.5 });
const feedback = param("Feedback", { min: 0, max: 1.5, default: 0.25 });
const decay = param("Bell Decay", { min: 0.2, max: 6.0, default: 2.8, unit: "s", curve: "log" });
const brightness = param("Index Decay", { min: 0.05, max: 3.0, default: 0.85, unit: "s", curve: "log" });
const level = param("Level", { min: 0, max: 0.5, default: 0.18 });

const MAX_VOICES = 6;
const voices = Array.from({ length: MAX_VOICES }, () => ({
  active: false, gate: false, note: 0, vel: 0, dt: 0, pc: 0, pm: 0, lastMod: 0,
  aEnv: 0, mEnv: 0, age: 0
}));
let serial = 0;

function allocVoice(note, vel) {
  let v = voices.find(x => !x.active) || voices.reduce((a, b) => a.age < b.age ? a : b);
  v.active = true; v.gate = true; v.note = note; v.vel = vel;
  v.dt = (440 * Math.pow(2, (note - 69) / 12)) / sampleRate;
  v.pc = v.pm = v.lastMod = 0; v.aEnv = v.mEnv = 1; v.age = ++serial;
}

function processBlock(inputs, outputs, frames, midi, midiCount) {
  const outL = outputs[0], outR = outputs[1];
  const rat = ratio.value, idx = index.value, fb = feedback.value, lvl = level.value;
  const aDec = Math.exp(-4.6 / Math.max(1, decay.value * sampleRate));
  const aRel = Math.exp(-4.6 / Math.max(1, 0.5 * sampleRate));
  const mDec = Math.exp(-4.6 / Math.max(1, brightness.value * sampleRate));
  const twoPi = 2 * Math.PI;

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
      v.aEnv *= v.gate ? aDec : aRel;
      if (v.aEnv < 1e-4) { v.active = false; continue; }
      v.mEnv *= mDec;

      v.pc += v.dt; if (v.pc >= 1) v.pc -= 1;
      v.pm += v.dt * rat; if (v.pm >= 1) v.pm -= 1;
      const mod = Math.sin(v.pm * twoPi + v.lastMod * fb);
      v.lastMod = mod;
      const car = Math.sin(v.pc * twoPi + mod * idx * v.mEnv * (0.4 + 0.6 * v.vel));
      sum += car * v.aEnv * lvl * (0.4 + 0.6 * v.vel);
    }
    const y = Math.tanh(sum);
    outL[i] = outR[i] = y;
  }
}
