// Karplus-Strong Plucked String — inspired by STK waveguide synthesis (MIT)
const damping = param("Damping", { min: 0.90, max: 0.998, default: 0.986 });
const brightness = param("Pick Bright", { min: 0.1, max: 0.95, default: 0.65 });
const pickPos = param("Pick Softness", { min: 0.002, max: 0.02, default: 0.006, unit: "s" });
const level = param("Level", { min: 0, max: 0.8, default: 0.35 });

class PluckVoice extends Voice {
  constructor() {
    super();
    const maxLen = Math.ceil(sampleRate / 35) + 4;
    this.buf = new Float32Array(maxLen);
    this.idx = 0;
    this.lp = 0;
    this.excLeft = Math.max(8, Math.floor(pickPos.value * sampleRate));
    this.env = new ADSR(0.001, 2.6, 0.0, 0.25);
    this.outL = signal(() => {
      const period = clamp(sampleRate / Math.max(40, this.freq()), 4, this.buf.length - 2);
      const pInt = Math.floor(period);
      const frac = period - pInt;
      const r0 = (this.idx - pInt + this.buf.length) % this.buf.length;
      const r1 = (r0 - 1 + this.buf.length) % this.buf.length;
      let delayed = this.buf[r0] * (1 - frac) + this.buf[r1] * frac;
      const b = brightness.value;
      this.lp = delayed * b + this.lp * (1 - b);
      let excite = 0;
      if (this.excLeft > 0) {
        excite = (Math.random() * 2 - 1) * (0.4 + 0.6 * this.velocity);
        this.excLeft--;
      }
      const next = (this.lp * damping.value) + excite;
      this.buf[this.idx] = next;
      this.idx = (this.idx + 1) % this.buf.length;
      return next * this.env.value * level.value;
    });
  }
}

const synth = new Synth({ voice: PluckVoice, maxVoices: 6 });
const out = synth.limit();

function onMidi(m) { synth.onMidi(m); }
function process(inputs, outputs) {
  outputs[0] = outputs[1] = out.value;
}
