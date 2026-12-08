// Ambient Shimmer Reverb — 4-line modulated FDN stereo reverb (MIT)
const size = param("Room Size", { min: 0.4, max: 1.8, default: 1.0 });
const decay = param("Decay", { min: 0.2, max: 0.94, default: 0.78 });
const damp = param("Damping", { min: 800, max: 12000, default: 4200, unit: "Hz", curve: "log" });
const modAmt = param("Modulation", { min: 0, max: 0.003, default: 0.001, unit: "s" });
const mix = param("Mix", { min: 0, max: 1, default: 0.45 });

const TIMES = [0.0297, 0.0371, 0.0411, 0.0437];
const bufLen = Math.ceil(sampleRate * 0.16) + 4;
const bufs = TIMES.map(() => new Float32Array(bufLen));
const lp = [0, 0, 0, 0];
let wr = 0, ph = 0;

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
  const mono = (inL + inR) * 0.5;
  ph = (ph + 0.42 / sampleRate) % 1;
  const a = 1 - Math.exp(-2 * Math.PI * damp.value / sampleRate);

  const mods = [
    Math.sin(ph * 2 * Math.PI) * modAmt.value,
    Math.cos(ph * 2 * Math.PI) * modAmt.value,
    -Math.sin(ph * 2 * Math.PI) * modAmt.value,
    -Math.cos(ph * 2 * Math.PI) * modAmt.value
  ];

  for (let i = 0; i < 4; i++) {
    const tap = readTap(bufs[i], TIMES[i] * size.value + mods[i]);
    lp[i] += a * (tap - lp[i]);
  }

  // Hadamard 4x4 orthogonal feedback matrix
  const x0 = lp[0], x1 = lp[1], x2 = lp[2], x3 = lp[3];
  const g = decay.value * 0.5;
  bufs[0][wr] = mono + (x0 + x1 + x2 + x3) * g;
  bufs[1][wr] = mono + (x0 - x1 + x2 - x3) * g;
  bufs[2][wr] = mono + (x0 + x1 - x2 - x3) * g;
  bufs[3][wr] = mono + (x0 - x1 - x2 + x3) * g;
  wr = (wr + 1) % bufLen;

  const wetL = Math.tanh((lp[0] + lp[2]) * 0.65);
  const wetR = Math.tanh((lp[1] + lp[3]) * 0.65);
  const m = mix.value;
  outputs[0] = inL * (1 - m * 0.4) + wetL * m;
  outputs[1] = inR * (1 - m * 0.4) + wetR * m;
}
