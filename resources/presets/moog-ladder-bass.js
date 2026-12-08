// Moog Ladder Sub Bass — 4-pole cascaded resonant ladder filter (MIT)
const detune = param("Detune", { min: 0, max: 25, default: 6, unit: "ct" });
const subMix = param("Sub Osc", { min: 0, max: 1, default: 0.55 });
const cutoff = param("Cutoff", { min: 60, max: 10000, default: 900, unit: "Hz", curve: "log" });
const reso = param("Resonance", { min: 0, max: 3.6, default: 1.4 });
const envAmt = param("Filter Env", { min: 0, max: 7000, default: 2600, unit: "Hz" });
const decay = param("Decay", { min: 0.04, max: 2.0, default: 0.32, unit: "s", curve: "log" });
const drive = param("Drive", { min: 1, max: 5, default: 1.8 });
const level = param("Level", { min: 0, max: 0.8, default: 0.35 });

let activeNote = -1, gate = 0, vel = 0;
let curFreq = 110, targetFreq = 110;
let ph1 = 0, ph2 = 0, phSub = 0;
let ampEnv = 0, fltEnv = 0;
let s1 = 0, s2 = 0, s3 = 0, s4 = 0;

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
  const slideC = 1 - Math.exp(-invSr / 0.02);
  const twoPiInvSr = 2 * Math.PI * invSr;
  const maxFc = sr * 0.38;

  let mi = 0;
  for (let i = 0; i < frames; i++) {
    while (mi < midiCount) {
      const o = mi * 8;
      if ((midi[o] | (midi[o + 1] << 8)) > i) break;
      const st = midi[o + 3] & 0xF0, n = midi[o + 4], v = midi[o + 5];
      if (st === 0x90 && v > 0) {
        const f = 440 * Math.pow(2, (n - 69) / 12);
        if (gate === 0) curFreq = f;
        targetFreq = f;
        activeNote = n;
        gate = 1;
        vel = v / 127;
        fltEnv = 1;
      } else if (st === 0x80 || (st === 0x90 && v === 0)) {
        if (n === activeNote) gate = 0;
      }
      mi++;
    }

    if (ampEnv < 1e-5 && gate === 0) {
      outL[i] = 0; outR[i] = 0;
      continue;
    }

    curFreq += (targetFreq - curFreq) * slideC;
    ph1 += curFreq * invSr; if (ph1 >= 1) ph1 -= 1;
    ph2 += curFreq * detMul * invSr; if (ph2 >= 1) ph2 -= 1;
    phSub += curFreq * 0.5 * invSr; if (phSub >= 1) phSub -= 1;

    if (gate) {
      ampEnv += (ampEnv < 0.99 ? (1 - ampEnv) * atkC : (0.55 - ampEnv) * (1 - decC));
      fltEnv = 0.05 + (fltEnv - 0.05) * decC;
    } else {
      ampEnv *= relC;
      fltEnv *= relC;
    }

    const osc1 = ph1 * 2 - 1;
    const osc2 = ph2 * 2 - 1;
    const sub = phSub < 0.5 ? 1 : -1;
    const x = (osc1 * 0.45 + osc2 * 0.45 + sub * subM) * drv;

    let fc = baseCut + fltEnv * envA;
    if (fc < 40) fc = 40;
    else if (fc > maxFc) fc = maxFc;

    let g = 1 - Math.exp(-twoPiInvSr * fc);
    if (g > 0.82) g = 0.82;

    const u = Math.tanh(x - res * Math.tanh(s4));
    s1 += g * (u - s1);
    s2 += g * (s1 - s2);
    s3 += g * (s2 - s3);
    s4 += g * (s3 - s4);

    const out = Math.tanh(s4 * ampEnv * lvl * (0.4 + 0.6 * vel));
    outL[i] = out;
    outR[i] = out;
  }
}
