// FM Metallic Percussion — pitched FM drum/mallet voice (MIT)
const ratio = param("FM Ratio", { min: 1.0, max: 6.5, default: 2.41 });
const fmIndex = param("FM Index", { min: 0, max: 12, default: 5.5 });
const pitchDrop = param("Pitch Drop", { min: 0, max: 24, default: 7, unit: "st" });
const decay = param("Decay", { min: 0.04, max: 2.0, default: 0.35, unit: "s", curve: "log" });
const clickAmt = param("Click", { min: 0, max: 1, default: 0.25 });
const level = param("Level", { min: 0, max: 0.8, default: 0.4 });

class FMPercVoice extends Voice {
  constructor() {
    super();
    this.env = new ADSR(0.001, decay, 0.0, 0.08);
    this.modEnv = new ADSR(0.001, () => decay.value * 0.35, 0.0, 0.04);
    this.pEnv = new ADSR(0.001, 0.035, 0.0, 0.02);
    this.pc = 0; this.pm = 0;
    this.outL = signal(() => {
      const f = this.freq() * Math.pow(2, (pitchDrop.value * this.pEnv.value) / 12);
      const dt = f / sampleRate;
      this.pc = (this.pc + dt) % 1;
      this.pm = (this.pm + dt * ratio.value) % 1;
      const mod = Math.sin(this.pm * 2 * Math.PI) * fmIndex.value * this.modEnv.value;
      const body = Math.sin(this.pc * 2 * Math.PI + mod);
      const click = (Math.random() * 2 - 1) * clickAmt.value * this.pEnv.value;
      return (body + click) * this.env.value * level.value * (0.4 + 0.6 * this.velocity);
    });
  }
}

const synth = new Synth({ voice: FMPercVoice, maxVoices: 6 });
const out = synth.limit();

function onMidi(m) { synth.onMidi(m); }
function process(inputs, outputs) {
  outputs[0] = outputs[1] = out.value;
}
