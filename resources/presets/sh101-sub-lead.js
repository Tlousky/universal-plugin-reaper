// SH-101 Mono Sub Lead — classic mono/legato subtractive synth (MIT)
const sawLvl = param("Saw", { min: 0, max: 1, default: 0.7 });
const pulseLvl = param("Pulse", { min: 0, max: 1, default: 0.6 });
const subLvl = param("Sub -1 Oct", { min: 0, max: 1, default: 0.45 });
const noiseLvl = param("Noise", { min: 0, max: 0.5, default: 0.05 });
const pw = param("Pulse Width", { min: 0.1, max: 0.9, default: 0.35 });
const cutoff = param("Cutoff", { min: 100, max: 12000, default: 2200, unit: "Hz", curve: "log" });
const reso = param("Resonance", { min: 0.5, max: 8, default: 1.8 });
const envAmt = param("Env Mod", { min: 0, max: 6000, default: 2000, unit: "Hz" });
const glide = param("Portamento", { min: 0.001, max: 0.25, default: 0.03, unit: "s", curve: "log" });
const level = param("Level", { min: 0, max: 0.8, default: 0.3 });

let activeNote = -1, gate = 0, vel = 0;
let curFreq = 220, targetFreq = 220;
let ph = 0, phSub = 0;
let env = 0, stage = 0; // 0=off, 1=atk, 2=dec, 3=rel
let ic1 = 0, ic2 = 0;

function processBlock(inputs, outputs, frames, midi, midiCount) {
  const outL = outputs[0], outR = outputs[1];
  const sr = sampleRate, invSr = 1 / sr;
  const sL = sawLvl.value, pL = pulseLvl.value, subL = subLvl.value, nL = noiseLvl.value;
  const pWidth = pw.value;
  const baseCut = cutoff.value, envA = envAmt.value;
  const k = 1 / Math.max(0.5, reso.value);
  const slideC = 1 - Math.exp(-invSr / Math.max(0.001, glide.value));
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
      if (st === 0x90 && v > 0) {
        const f = 440 * Math.pow(2, (n - 69) / 12);
        if (gate === 0) {
          curFreq = f;
          stage = 1;
        }
        targetFreq = f;
        activeNote = n;
        gate = 1;
        vel = v / 127;
      } else if (st === 0x80 || (st === 0x90 && v === 0)) {
        if (n === activeNote) {
          gate = 0;
          stage = 3;
        }
      }
      mi++;
    }

    if (stage === 0) {
      outL[i] = 0; outR[i] = 0;
      continue;
    }

    if (stage === 1) {
      env += atkStep;
      if (env >= 1) { env = 1; stage = 2; }
    } else if (stage === 2) {
      env = 0.65 + (env - 0.65) * decC;
    } else {
      env *= relC;
      if (env < 1e-5) { env = 0; stage = 0; outL[i] = 0; outR[i] = 0; continue; }
    }

    curFreq += (targetFreq - curFreq) * slideC;
    ph += curFreq * invSr; if (ph >= 1) ph -= 1;
    phSub += curFreq * 0.5 * invSr; if (phSub >= 1) phSub -= 1;

    const saw = ph * 2 - 1;
    const pls = ph < pWidth ? 1 : -1;
    const sub = phSub < 0.5 ? 1 : -1;
    const nse = Math.random() * 2 - 1;
    const mix = (saw * sL + pls * pL + sub * subL + nse * nL) * 0.5;

    let fc = baseCut + env * envA;
    if (fc < 60) fc = 60;
    else if (fc > maxFc) fc = maxFc;

    const g = Math.tan(Math.PI * fc * invSr);
    const a1 = 1 / (1 + g * (g + k));
    const a2 = g * a1;
    const a3 = g * a2;
    const v3 = mix - ic2;
    const v1 = a1 * ic1 + a2 * v3;
    const v2 = ic2 + a2 * ic1 + a3 * v3;
    ic1 = 2 * v1 - ic1;
    ic2 = 2 * v2 - ic2;

    const out = Math.tanh(v2 * env * lvl * (0.4 + 0.6 * vel));
    outL[i] = out;
    outR[i] = out;
  }
}
