// Moog Ladder Sub Bass — 4-pole cascaded resonant ladder filter (MIT)
const detune = param("Detune", { min: 0, max: 25, default: 6, unit: "ct" });
const subMix = param("Sub Osc", { min: 0, max: 1, default: 0.55 });
const cutoff = param("Cutoff", { min: 60, max: 10000, default: 900, unit: "Hz", curve: "log" });
const reso = param("Resonance", { min: 0, max: 3.6, default: 1.4 });
const envAmt = param("Filter Env", { min: 0, max: 7000, default: 2600, unit: "Hz" });
const decay = param("Decay", { min: 0.04, max: 2.0, default: 0.32, unit: "s", curve: "log" });
const drive = param("Drive", { min: 1, max: 5, default: 1.8 });
const level = param("Level", { min: 0, max: 0.8, default: 0.35 });

class LadderVoice extends Voice {
  constructor() {
    super();
    this.ampEnv = new ADSR(0.004, decay, 0.55, 0.12);
    this.fltEnv = new ADSR(0.003, decay, 0.05, 0.12);
    this.osc1 = this.pitch.saw();
    this.osc2 = new Saw(() => this.freq() * Math.pow(2, detune.value / 1200));
    this.sub = new Pulse(() => this.freq() * 0.5, 0.5);
    this.s1 = 0; this.s2 = 0; this.s3 = 0; this.s4 = 0;
    this.outL = signal(() => {
      const x = (this.osc1.value * 0.45 + this.osc2.value * 0.45 + this.sub.value * subMix.value * 0.5) * drive.value;
      const fc = clamp(cutoff.value + this.fltEnv.value * envAmt.value, 40, sampleRate * 0.38);
      const g = Math.min(0.82, 1 - Math.exp(-2 * Math.PI * fc / sampleRate));
      const fb = reso.value * Math.tanh(this.s4);
      const u = Math.tanh(x - fb);
      this.s1 += g * (u - this.s1);
      this.s2 += g * (this.s1 - this.s2);
      this.s3 += g * (this.s2 - this.s3);
      this.s4 += g * (this.s3 - this.s4);
      return this.s4 * this.ampEnv.value * level.value * (0.4 + 0.6 * this.velocity);
    });
  }
}

const synth = new Synth({ voice: LadderVoice, mode: "mono", glide: 0.02 });
const out = synth.limit();

function onMidi(m) { synth.onMidi(m); }
function process(inputs, outputs) {
  outputs[0] = outputs[1] = out.value;
}
