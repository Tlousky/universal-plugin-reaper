// Tape Echo & Warmth — modulated stereo tape delay with saturation (MIT)
const time = param("Time", { min: 0.04, max: 1.0, default: 0.32, unit: "s", curve: "log" });
const feedback = param("Feedback", { min: 0, max: 0.92, default: 0.48 });
const wow = param("Wow & Flutter", { min: 0, max: 0.005, default: 0.0014, unit: "s" });
const tone = param("Tape Tone", { min: 500, max: 10000, default: 3200, unit: "Hz", curve: "log" });
const drive = param("Saturation", { min: 1, max: 4, default: 1.5 });
const mix = param("Mix", { min: 0, max: 1, default: 0.4 });

const bufLen = Math.ceil(sampleRate * 1.2) + 4;
const bufL = new Float32Array(bufLen);
const bufR = new Float32Array(bufLen);
let wr = 0, lpL = 0, lpR = 0, lfo = 0;

function readTap(buf, sec) {
  const samp = clamp(sec * sampleRate, 1, bufLen - 2);
  const i0 = Math.floor(samp), frac = samp - i0;
  const p0 = (wr - i0 + bufLen) % bufLen;
  const p1 = (p0 - 1 + bufLen) % bufLen;
  return buf[p0] * (1 - frac) + buf[p1] * frac;
}

function process(inputs, outputs) {
  const inL = inputs[0] || 0;
  const inR = inputs[1] !== undefined ? inputs[1] : inL;
  lfo = (lfo + 0.7 / sampleRate) % 1;
  const mod = Math.sin(lfo * 2 * Math.PI) * wow.value;
  const tapL = readTap(bufL, time.value + mod);
  const tapR = readTap(bufR, time.value * 1.02 - mod);
  const a = 1 - Math.exp(-2 * Math.PI * tone.value / sampleRate);
  lpL += a * (tapL - lpL);
  lpR += a * (tapR - lpR);

  const satL = Math.tanh((inL + lpR * feedback.value) * drive.value) / Math.tanh(drive.value);
  const satR = Math.tanh((inR + lpL * feedback.value) * drive.value) / Math.tanh(drive.value);
  bufL[wr] = satL;
  bufR[wr] = satR;
  wr = (wr + 1) % bufLen;

  const m = mix.value;
  outputs[0] = inL * (1 - m * 0.4) + lpL * m;
  outputs[1] = inR * (1 - m * 0.4) + lpR * m;
}
