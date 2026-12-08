// DX 4-Op Electric Piano — inspired by Cycfi Q / Dexter FM (fast processBlock, MIT)
const tineAmt = param("Tine", { min: 0, max: 6, default: 2.6 });
const tineRatio = param("Tine Ratio", { min: 2, max: 14, default: 7, step: 1 });
const warmth = param("Body Warmth", { min: 0, max: 3, default: 1.1 });
const decay = param("Decay", { min: 0.3, max: 5.0, default: 2.2, unit: "s", curve: "log" });
const release = param("Release", { min: 0.05, max: 1.5, default: 0.3, unit: "s", curve: "log" });
const tremRate = param("Tremolo Hz", { min: 0.5, max: 9, default: 4.2, unit: "Hz" });
const tremDepth = param("Tremolo", { min: 0, max: 0.8, default: 0.35 });
const level = param("Level", { min: 0, max: 0.5, default: 0.2 });

const MAX_VOICES = 6;
const voices = Array.from({ length: MAX_VOICES }, () => ({
  active: false, gate: false, note: 0, vel: 0, dt: 0, p1: 0, p4: 0,
  bEnv: 0, tEnv: 0, wEnv: 0, age: 0
}));
let serial = 0, tremPh = 0;

function allocVoice(note, vel) {
  let v = voices.find(x => !x.active) || voices.reduce((a, b) => a.age < b.age ? a : b);
  v.active = true; v.gate = true; v.note = note; v.vel = vel;
  v.dt = (440 * Math.pow(2, (note - 69) / 12)) / sampleRate;
  v.p1 = v.p4 = 0; v.bEnv = v.tEnv = v.wEnv = 1; v.age = ++serial;
}

function processBlock(inputs, outputs, frames, midi, midiCount) {
  const outL = outputs[0], outR = outputs[1];
  const tAmt = tineAmt.value, tRat = tineRatio.value, wAmt = warmth.value, lvl = level.value;
  const bDec = Math.exp(-4.6 / Math.max(1, decay.value * sampleRate));
  const bRel = Math.exp(-4.6 / Math.max(1, release.value * sampleRate));
  const tDec = Math.exp(-4.6 / Math.max(1, 0.18 * sampleRate));
  const wDec = Math.exp(-4.6 / Math.max(1, 0.9 * sampleRate));
  const tremDt = tremRate.value / sampleRate, tremD = tremDepth.value * 0.5, twoPi = 2 * Math.PI;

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
      v.bEnv *= v.gate ? bDec : bRel;
      if (v.bEnv < 1e-4) { v.active = false; continue; }
      v.tEnv *= tDec;
      v.wEnv *= wDec;

      v.p1 += v.dt; if (v.p1 >= 1) v.p1 -= 1;
      v.p4 += v.dt * tRat; if (v.p4 >= 1) v.p4 -= 1;
      const ph1 = v.p1 * twoPi;
      const modWarm = Math.sin(ph1) * wAmt * v.wEnv * (0.4 + 0.6 * v.vel);
      const body = Math.sin(ph1 + modWarm);
      const modTine = Math.sin(v.p4 * twoPi) * tAmt * v.tEnv * v.vel;
      const tine = Math.sin(ph1 + modTine) * 0.42 * v.tEnv;
      sum += (body * v.bEnv + tine) * lvl * (0.35 + 0.65 * v.vel);
    }

    tremPh += tremDt; if (tremPh >= 1) tremPh -= 1;
    const t = Math.sin(tremPh * twoPi) * tremD;
    outL[i] = Math.tanh(sum * (1 + t));
    outR[i] = Math.tanh(sum * (1 - t));
  }
}
