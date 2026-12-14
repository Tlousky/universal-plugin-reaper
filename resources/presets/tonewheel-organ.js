// Tonewheel Drawbar Organ — additive 5-drawbar organ with rotary speaker (fast processBlock, MIT)
const d16 = param("16' Sub", { min: 0, max: 1, default: 0.7 });
const d8 = param("8' Fund", { min: 0, max: 1, default: 1.0 });
const d4 = param("4' Oct", { min: 0, max: 1, default: 0.65 });
const d223 = param("2 2/3' 5th", { min: 0, max: 1, default: 0.35 });
const d2 = param("2' Super", { min: 0, max: 1, default: 0.25 });
const rotaryHz = param("Rotary Hz", { min: 0.4, max: 7.5, default: 1.2, unit: "Hz", curve: "log" });
const rotaryAmt = param("Rotary Depth", { min: 0, max: 1, default: 0.45 });
const drive = param("Overdrive", { min: 1, max: 4, default: 1.4 });
const level = param("Level", { min: 0, max: 0.5, default: 0.18 });

const MAX_VOICES = 6;
const voices = Array.from({ length: MAX_VOICES }, () => ({
  active: false, gate: false, note: 0, dt: 0, p: 0, pSub: 0, env: 0, age: 0
}));
let serial = 0, rotL = 0, rotR = 0;

function allocVoice(note) {
  let v = voices.find(x => !x.active) || voices.reduce((a, b) => a.age < b.age ? a : b);
  v.active = true; v.gate = true; v.note = note;
  v.dt = (440 * Math.pow(2, (note - 69) / 12)) / sampleRate;
  v.age = ++serial;
}

function processBlock(inputs, outputs, frames, midi, midiCount) {
  const outL = outputs[0], outR = outputs[1];
  const g16 = d16.value, g8 = d8.value, g4 = d4.value, g3 = d223.value, g2 = d2.value;
  const rDtL = rotaryHz.value / sampleRate, rDtR = (rotaryHz.value * 1.03) / sampleRate;
  const rAmt = rotaryAmt.value * 0.45, drv = drive.value, invTanh = 1 / Math.tanh(drv);
  const lvl = level.value * 0.25, twoPi = 2 * Math.PI;
  const atk = 1 / Math.max(1, 0.004 * sampleRate), rel = Math.exp(-4.6 / Math.max(1, 0.035 * sampleRate));

  let mi = 0;
  for (let i = 0; i < frames; i++) {
    while (mi < midiCount) {
      const o = mi * 8;
      if ((midi[o] | (midi[o + 1] << 8)) > i) break;
      const st = midi[o + 3] & 0xF0, n = midi[o + 4], vel = midi[o + 5];
      if (st === 0x90 && vel > 0) allocVoice(n);
      else if (st === 0x80 || (st === 0x90 && vel === 0)) {
        for (let k = 0; k < MAX_VOICES; k++) if (voices[k].active && voices[k].note === n) voices[k].gate = false;
      }
      mi++;
    }

    let sum = 0;
    for (let k = 0; k < MAX_VOICES; k++) {
      const v = voices[k];
      if (!v.active) continue;
      if (v.gate) { v.env += atk; if (v.env > 1) v.env = 1; }
      else { v.env *= rel; if (v.env < 1e-4) { v.active = false; continue; } }

      v.p += v.dt; if (v.p >= 1) v.p -= 1;
      v.pSub += v.dt * 0.5; if (v.pSub >= 1) v.pSub -= 1;
      const w = v.p * twoPi;
      sum += (Math.sin(v.pSub * twoPi) * g16 + Math.sin(w) * g8 + Math.sin(w * 2) * g4 +
              Math.sin(w * 3) * g3 + Math.sin(w * 4) * g2) * v.env * lvl;
    }

    const dry = Math.tanh(sum * drv) * invTanh;
    rotL += rDtL; if (rotL >= 1) rotL -= 1;
    rotR += rDtR; if (rotR >= 1) rotR -= 1;
    outL[i] = Math.tanh(dry * (1 + Math.sin(rotL * twoPi) * rAmt));
    outR[i] = Math.tanh(dry * (1 - Math.sin(rotR * twoPi) * rAmt));
  }
}
