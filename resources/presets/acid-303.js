// Acid 303 Bassline — inspired by Robin Schmidt's Open303 (MIT)
const wave = param("Waveform", { min: 0, max: 1, default: 0, step: 1, choices: ["Saw", "Square"] });
const cutoff = param("Cutoff", { min: 80, max: 8000, default: 650, unit: "Hz", curve: "log" });
const reso = param("Resonance", { min: 0.6, max: 12, default: 5.5, curve: "log" });
const envMod = param("Env Mod", { min: 0, max: 6000, default: 2800, unit: "Hz" });
const decay = param("Decay", { min: 0.04, max: 1.2, default: 0.28, unit: "s", curve: "log" });
const accent = param("Accent", { min: 0, max: 1, default: 0.55 });
const glide = param("Slide", { min: 0.001, max: 0.15, default: 0.025, unit: "s", curve: "log" });
const drive = param("Drive", { min: 1, max: 8, default: 2.2 });
const level = param("Level", { min: 0, max: 0.8, default: 0.35 });

let activeNote = -1, gate = 0, vel = 0;
let curFreq = 110, targetFreq = 110, phase = 0;
let ampEnv = 0, fltEnv = 0;
let ic1 = 0, ic2 = 0;

function processBlock(inputs, outputs, frames, midi, midiCount) {
  const outL = outputs[0], outR = outputs[1];
  const sr = sampleRate, invSr = 1 / sr;
  const isSq = wave.value >= 0.5;
  const baseCut = cutoff.value, modAmt = envMod.value;
  const k = 1 / Math.max(0.5, reso.value);
  const decC = Math.exp(-invSr / Math.max(0.01, decay.value));
  const ampDecC = Math.exp(-invSr / Math.max(0.01, decay.value * 1.15));
  const relC = Math.exp(-invSr / 0.035);
  const slideC = 1 - Math.exp(-invSr / Math.max(0.001, glide.value));
  const accAmt = accent.value;
  const drv = drive.value, invTanhDrv = 1 / Math.tanh(drv);
  const lvl = level.value;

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
        ampEnv = 1;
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
    phase += curFreq * invSr;
    if (phase >= 1) phase -= 1;

    const osc = isSq ? (phase < 0.45 ? 1 : -1) : (phase * 2 - 1);

    if (gate) {
      ampEnv = 0.08 + (ampEnv - 0.08) * ampDecC;
      fltEnv *= decC;
    } else {
      ampEnv *= relC;
      fltEnv *= relC;
    }

    const acc = vel > 0.78 ? (1 + accAmt) : 1;
    let fc = baseCut + fltEnv * modAmt * acc;
    if (fc < 50) fc = 50;
    else if (fc > sr * 0.42) fc = sr * 0.42;

    const g = Math.tan(Math.PI * fc * invSr);
    const a1 = 1 / (1 + g * (g + k));
    const a2 = g * a1;
    const a3 = g * a2;
    const v3 = osc - ic2;
    const v1 = a1 * ic1 + a2 * v3;
    const v2 = ic2 + a2 * ic1 + a3 * v3;
    ic1 = 2 * v1 - ic1;
    ic2 = 2 * v2 - ic2;

    const sat = Math.tanh(v2 * drv) * invTanhDrv;
    const s = sat * ampEnv * lvl * (0.5 + 0.5 * vel);
    outL[i] = s;
    outR[i] = s;
  }
}
