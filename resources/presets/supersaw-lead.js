// Supersaw Swarm Lead — 7-oscillator detuned stereo supersaw (MIT)
const detune = param("Detune", { min: 0, max: 50, default: 22, unit: "ct" });
const mixSide = param("Swarm Mix", { min: 0, max: 1, default: 0.75 });
const cutoff = param("Cutoff", { min: 200, max: 14000, default: 5200, unit: "Hz", curve: "log" });
const reso = param("Resonance", { min: 0.5, max: 6, default: 1.2 });
const attack = param("Attack", { min: 0.002, max: 0.8, default: 0.01, unit: "s", curve: "log" });
const release = param("Release", { min: 0.04, max: 2.5, default: 0.35, unit: "s", curve: "log" });
const level = param("Level", { min: 0, max: 0.6, default: 0.22 });

const OFFSETS = [-1.0, -0.62, -0.28, 0.0, 0.28, 0.62, 1.0];

class SupersawVoice extends Voice {
  constructor() {
    super();
    this.env = new ADSR(attack, 0.2, 0.8, release);
    this.phases = OFFSETS.map((_, i) => (i * 0.137) % 1);
    this.curR = 0;
    const rawL = signal(() => {
      const f = this.freq();
      const d = detune.value;
      const side = mixSide.value;
      let sumL = 0, sumR = 0;
      for (let i = 0; i < 7; i++) {
        const ratio = Math.pow(2, (OFFSETS[i] * d) / 1200);
        this.phases[i] = (this.phases[i] + (f * ratio) / sampleRate) % 1;
        const s = (this.phases[i] * 2 - 1) * (i === 3 ? 1.0 : side * 0.55);
        const pan = 0.5 + OFFSETS[i] * 0.42;
        sumL += s * (1 - pan);
        sumR += s * pan;
      }
      this.curR = sumR;
      return sumL;
    });
    const rawR = signal(() => this.curR);
    const fc = () => clamp(cutoff.value, 120, sampleRate * 0.42);
    const gain = () => this.env.value * level.value * (0.4 + 0.6 * this.velocity) * 0.4;
    this.outL = rawL.lpf(fc, reso).mul(gain);
    this.outR = rawR.lpf(fc, reso).mul(gain);
  }
}

const synth = new Synth({ voice: SupersawVoice, maxVoices: 6 });

function onMidi(m) { synth.onMidi(m); }
function process(inputs, outputs) {
  outputs[0] = Math.tanh(synth.left);
  outputs[1] = Math.tanh(synth.right);
}
