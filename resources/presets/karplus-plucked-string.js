// Karplus-Strong Plucked String — inspired by STK waveguide synthesis (fast processBlock, MIT)
const damping = param("Damping", { min: 0.90, max: 0.998, default: 0.986 });
const brightness = param("Pick Bright", { min: 0.1, max: 0.95, default: 0.65 });
const pickPos = param("Pick Softness", { min: 0.002, max: 0.02, default: 0.006, unit: "s" });
const level = param("Level", { min: 0, max: 0.6, default: 0.25 });

const MAX_VOICES = 6;
const maxLen = Math.ceil(sampleRate / 35) + 4;
const voices = Array.from({ length: MAX_VOICES }, () => ({
  active: false, gate: false, note: 0, vel: 0, period: 100, idx: 0, lp: 0, excLeft: 0, env: 0, age: 0,
  buf: new Float32Array(maxLen)
}));
let serial = 0, rng = 0x12345678;

function allocVoice(note, vel) {
  let v = voices.find(x => !x.active) || voices.reduce((a, b) => a.age < b.age ? a : b);
  v.active = true; v.gate = true; v.note = note; v.vel = vel;
  const freq = Math.max(40, 440 * Math.pow(2, (note - 69) / 12));
  v.period = clamp(sampleRate / freq, 4, maxLen - 2);
  v.idx = 0; v.lp = 0; v.env = 1; v.age = ++serial;
  v.excLeft = Math.max(8, Math.floor(pickPos.value * sampleRate));
  v.buf.fill(0);
}

function processBlock(inputs, outputs, frames, midi, midiCount) {
  const outL = outputs[0], outR = outputs[1];
  const damp = damping.value, br = brightness.value, br1 = 1 - br, lvl = level.value;
  const dec = Math.exp(-4.6 / Math.max(1, 2.8 * sampleRate));
  const rel = Math.exp(-4.6 / Math.max(1, 0.25 * sampleRate));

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
      v.env *= v.gate ? dec : rel;
      if (v.env < 1e-4) { v.active = false; continue; }

      const pInt = Math.floor(v.period), frac = v.period - pInt;
      const r0 = (v.idx - pInt + maxLen) % maxLen;
      const r1 = (r0 - 1 + maxLen) % maxLen;
      const delayed = v.buf[r0] * (1 - frac) + v.buf[r1] * frac;
      v.lp = delayed * br + v.lp * br1;
      let excite = 0;
      if (v.excLeft > 0) {
        rng ^= rng << 13; rng ^= rng >>> 17; rng ^= rng << 5;
        excite = ((rng >>> 0) / 2147483648 - 1) * (0.4 + 0.6 * v.vel);
        v.excLeft--;
      }
      const next = v.lp * damp + excite;
      v.buf[v.idx] = next;
      v.idx = (v.idx + 1) % maxLen;
      sum += next * v.env * lvl;
    }
    const y = Math.tanh(sum);
    outL[i] = outR[i] = y;
  }
}
