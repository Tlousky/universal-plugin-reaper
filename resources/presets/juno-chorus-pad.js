// Juno-106 Chorus Pad — 6-voice DCO + stereo BBD chorus (fast processBlock, MIT)
const pwmRate = param("PWM Rate", { min: 0.1, max: 6, default: 0.6, unit: "Hz", curve: "log" });
const pwmDepth = param("PWM Depth", { min: 0, max: 0.4, default: 0.25 });
const subMix = param("Sub Level", { min: 0, max: 1, default: 0.35 });
const cutoff = param("Cutoff", { min: 120, max: 12000, default: 2400, unit: "Hz", curve: "log" });
const reso = param("Resonance", { min: 0.5, max: 5, default: 1.1 });
const attack = param("Attack", { min: 0.01, max: 2.5, default: 0.35, unit: "s", curve: "log" });
const release = param("Release", { min: 0.05, max: 4.0, default: 1.1, unit: "s", curve: "log" });
const chorusMix = param("Chorus", { min: 0, max: 1, default: 0.65 });
const level = param("Level", { min: 0, max: 0.5, default: 0.18 });

const MAX_VOICES = 6;
const voices = Array.from({ length: MAX_VOICES }, () => ({
  active: false, gate: false, note: 0, vel: 0, dt: 0, env: 0, age: 0, p: 0, subP: 0, lp: 0, bp: 0
}));
const bufLen = Math.ceil(sampleRate * 0.04) + 4;
const chBuf = new Float32Array(bufLen);
let wr = 0, pwmPh = 0, chPh = 0, serial = 0;

function allocVoice(note, vel) {
  let v = voices.find(x => !x.active) || voices.reduce((a, b) => a.age < b.age ? a : b);
  v.active = true; v.gate = true; v.note = note; v.vel = vel;
  v.dt = (440 * Math.pow(2, (note - 69) / 12)) / sampleRate;
  v.age = ++serial; v.lp = v.bp = 0;
}

function processBlock(inputs, outputs, frames, midi, midiCount) {
  const outL = outputs[0], outR = outputs[1];
  const pwmDt = pwmRate.value / sampleRate, pDepth = pwmDepth.value;
  const subG = subMix.value * 0.4, cBase = cutoff.value, qCoef = 1 / Math.max(0.5, reso.value);
  const atkInc = 1 / Math.max(1, attack.value * sampleRate);
  const relMul = Math.exp(-4.6 / Math.max(1, release.value * sampleRate));
  const cMix = chorusMix.value, lvl = level.value;
  const chDt = 0.48 / sampleRate, sr = sampleRate, twoPi = 2 * Math.PI;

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

    pwmPh += pwmDt; if (pwmPh >= 1) pwmPh -= 1;
    const pw = 0.5 + Math.sin(pwmPh * twoPi) * pDepth;

    let dry = 0;
    for (let k = 0; k < MAX_VOICES; k++) {
      const v = voices[k];
      if (!v.active) continue;
      if (v.gate) { v.env += atkInc; if (v.env > 1) v.env = 1; }
      else { v.env *= relMul; if (v.env < 1e-4) { v.active = false; continue; } }

      v.p += v.dt; if (v.p >= 1) v.p -= 1;
      v.subP += v.dt * 0.5; if (v.subP >= 1) v.subP -= 1;
      const saw = v.p * 2 - 1;
      const pls = (v.p < pw ? 1 : -1) - (2 * pw - 1);
      const sub = v.subP < 0.5 ? 1 : -1;
      const osc = saw * 0.45 + pls * 0.45 + sub * subG;

      const fc = clamp(cBase * (0.35 + 0.85 * v.env), 80, sr * 0.4);
      const fCoef = Math.min(0.85, twoPi * fc / sr);
      v.lp += fCoef * v.bp;
      v.bp += fCoef * (osc - v.lp - qCoef * v.bp);
      dry += v.lp * v.env * lvl * (0.4 + 0.6 * v.vel);
    }

    chBuf[wr] = dry;
    chPh += chDt; if (chPh >= 1) chPh -= 1;
    const dL = (0.008 + 0.0032 * Math.sin(chPh * twoPi)) * sr;
    const dR = (0.009 + 0.0032 * Math.cos(chPh * twoPi)) * sr;
    const iL = Math.floor(dL), fL = dL - iL;
    const pL0 = (wr - iL + bufLen) % bufLen, pL1 = (pL0 - 1 + bufLen) % bufLen;
    const wetL = chBuf[pL0] * (1 - fL) + chBuf[pL1] * fL;
    const iR = Math.floor(dR), fR = dR - iR;
    const pR0 = (wr - iR + bufLen) % bufLen, pR1 = (pR0 - 1 + bufLen) % bufLen;
    const wetR = chBuf[pR0] * (1 - fR) + chBuf[pR1] * fR;
    wr = (wr + 1) % bufLen;

    outL[i] = Math.tanh(dry * (1 - 0.35 * cMix) + wetL * cMix);
    outR[i] = Math.tanh(dry * (1 - 0.35 * cMix) + wetR * cMix);
  }
}
