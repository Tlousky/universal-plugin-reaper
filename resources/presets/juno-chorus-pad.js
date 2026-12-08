// Juno-106 Chorus Pad — 6-voice DCO + stereo BBD chorus (MIT)
const pwmRate = param("PWM Rate", { min: 0.1, max: 6, default: 0.6, unit: "Hz", curve: "log" });
const pwmDepth = param("PWM Depth", { min: 0, max: 0.4, default: 0.25 });
const subMix = param("Sub Level", { min: 0, max: 1, default: 0.35 });
const cutoff = param("Cutoff", { min: 120, max: 12000, default: 2400, unit: "Hz", curve: "log" });
const reso = param("Resonance", { min: 0.5, max: 6, default: 1.1 });
const attack = param("Attack", { min: 0.01, max: 2.5, default: 0.35, unit: "s", curve: "log" });
const release = param("Release", { min: 0.05, max: 4.0, default: 1.1, unit: "s", curve: "log" });
const chorusMix = param("Chorus", { min: 0, max: 1, default: 0.65 });
const level = param("Level", { min: 0, max: 0.6, default: 0.22 });

const pwmLfo = new Sine(pwmRate);

class JunoVoice extends Voice {
  constructor() {
    super();
    this.env = new ADSR(attack, 0.4, 0.78, release);
    this.saw = this.pitch.saw();
    this.pls = this.pitch.pulse(() => 0.5 + pwmLfo.value * pwmDepth.value);
    this.sub = new Pulse(() => this.freq() * 0.5, 0.5);
    const mix = signal(() => this.saw.value * 0.5 + this.pls.value * 0.5 + this.sub.value * subMix.value * 0.4);
    const flt = mix.lpf(() => clamp(cutoff.value * (0.4 + 0.9 * this.env.value), 80, sampleRate * 0.42), reso);
    this.outL = flt.mul(this.env).mul(() => level.value * (0.4 + 0.6 * this.velocity));
  }
}

const synth = new Synth({ voice: JunoVoice, maxVoices: 6 });
const bufLen = Math.ceil(sampleRate * 0.05) + 4;
const bufL = new Float32Array(bufLen);
const bufR = new Float32Array(bufLen);
let wr = 0, chPh = 0;

function readTap(buf, sec) {
  const samp = clamp(sec * sampleRate, 1, bufLen - 2);
  const i0 = Math.floor(samp), frac = samp - i0;
  const p0 = (wr - i0 + bufLen) % bufLen;
  const p1 = (p0 - 1 + bufLen) % bufLen;
  return buf[p0] * (1 - frac) + buf[p1] * frac;
}

function onMidi(m) { synth.onMidi(m); }
function process(inputs, outputs) {
  const dry = synth.value;
  bufL[wr] = dry;
  bufR[wr] = dry;
  chPh = (chPh + 0.48 / sampleRate) % 1;
  const lfoL = Math.sin(chPh * 2 * Math.PI);
  const lfoR = Math.cos(chPh * 2 * Math.PI);
  const wetL = readTap(bufL, 0.008 + 0.0035 * lfoL);
  const wetR = readTap(bufR, 0.009 + 0.0035 * lfoR);
  wr = (wr + 1) % bufLen;
  const m = chorusMix.value;
  outputs[0] = Math.tanh(dry * (1 - 0.35 * m) + wetL * m);
  outputs[1] = Math.tanh(dry * (1 - 0.35 * m) + wetR * m);
}
