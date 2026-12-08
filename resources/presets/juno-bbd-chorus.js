// Stereo BBD Chorus — dual-delay analog-style stereo chorus effect (MIT)
const rate = param("Rate", { min: 0.1, max: 5.0, default: 0.55, unit: "Hz", curve: "log" });
const depth = param("Depth", { min: 0.0005, max: 0.008, default: 0.0032, unit: "s" });
const delayMs = param("Center Delay", { min: 0.004, max: 0.025, default: 0.010, unit: "s" });
const tone = param("BBD Tone", { min: 800, max: 12000, default: 4800, unit: "Hz", curve: "log" });
const mix = param("Mix", { min: 0, max: 1, default: 0.55 });

const bufLen = Math.ceil(sampleRate * 0.05) + 4;
const bufL = new Float32Array(bufLen);
const bufR = new Float32Array(bufLen);
let wr = 0, ph = 0, lpL = 0, lpR = 0;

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
  bufL[wr] = inL;
  bufR[wr] = inR;
  ph = (ph + rate.value / sampleRate) % 1;
  const lfoL = Math.sin(ph * 2 * Math.PI);
  const lfoR = Math.cos(ph * 2 * Math.PI);
  const rawL = readTap(bufL, delayMs.value + lfoL * depth.value);
  const rawR = readTap(bufR, delayMs.value + lfoR * depth.value);
  wr = (wr + 1) % bufLen;
  const a = 1 - Math.exp(-2 * Math.PI * tone.value / sampleRate);
  lpL += a * (rawL - lpL);
  lpR += a * (rawR - lpR);
  const m = mix.value;
  outputs[0] = inL * (1 - 0.5 * m) + lpL * m;
  outputs[1] = inR * (1 - 0.5 * m) + lpR * m;
}
