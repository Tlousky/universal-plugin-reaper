// DX 4-Op Electric Piano — inspired by Cycfi Q / Dexter FM (MIT)
const tineAmt = param("Tine", { min: 0, max: 6, default: 2.6 });
const tineRatio = param("Tine Ratio", { min: 2, max: 14, default: 7, step: 1 });
const warmth = param("Body Warmth", { min: 0, max: 3, default: 1.1 });
const decay = param("Decay", { min: 0.3, max: 5.0, default: 2.2, unit: "s", curve: "log" });
const release = param("Release", { min: 0.05, max: 1.5, default: 0.3, unit: "s", curve: "log" });
const tremRate = param("Tremolo Hz", { min: 0.5, max: 9, default: 4.2, unit: "Hz" });
const tremDepth = param("Tremolo", { min: 0, max: 0.8, default: 0.35 });
const level = param("Level", { min: 0, max: 0.7, default: 0.28 });

const tremLfo = new Sine(tremRate);

class DXEPVoice extends Voice {
  constructor() {
    super();
    this.bodyEnv = new ADSR(0.002, decay, 0.0, release);
    this.tineEnv = new ADSR(0.001, 0.18, 0.0, 0.08);
    this.warmEnv = new ADSR(0.002, 0.9, 0.15, 0.25);
    this.p1 = 0; this.p2 = 0; this.p3 = 0; this.p4 = 0;
    this.outL = signal(() => {
      const f = this.freq();
      const dt = f / sampleRate;
      this.p1 = (this.p1 + dt) % 1;
      this.p2 = (this.p2 + dt) % 1;
      this.p3 = (this.p3 + dt) % 1;
      this.p4 = (this.p4 + dt * tineRatio.value) % 1;
      const twoPi = 2 * Math.PI;
      // Pair A: warm fundamental carrier + 1:1 modulator
      const modWarm = Math.sin(this.p2 * twoPi) * warmth.value * this.warmEnv.value * (0.4 + 0.6 * this.velocity);
      const body = Math.sin(this.p1 * twoPi + modWarm);
      // Pair B: glassy tine bell carrier + high-ratio modulator
      const modTine = Math.sin(this.p4 * twoPi) * tineAmt.value * this.tineEnv.value * this.velocity;
      const tine = Math.sin(this.p3 * twoPi + modTine) * 0.45 * this.tineEnv.value;
      return (body * this.bodyEnv.value + tine) * level.value * (0.35 + 0.65 * this.velocity);
    });
  }
}

const synth = new Synth({ voice: DXEPVoice, maxVoices: 6 });

function onMidi(m) { synth.onMidi(m); }
function process(inputs, outputs) {
  const s = synth.value;
  const t = tremLfo.value * tremDepth.value * 0.5;
  outputs[0] = Math.tanh(s * (1 + t));
  outputs[1] = Math.tanh(s * (1 - t));
}
