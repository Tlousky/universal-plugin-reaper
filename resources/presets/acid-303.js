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

class AcidVoice extends Voice {
  constructor() {
    super();
    this.ampEnv = new ADSR(0.002, () => decay.value * 1.15, 0.08, 0.04);
    this.fltEnv = new ADSR(0.002, decay, 0, 0.03);
    this.saw = this.pitch.saw();
    this.sq = this.pitch.pulse(0.45);
    const osc = signal(() => (wave.value < 0.5 ? this.saw.value : this.sq.value));
    const fc = () => {
      const acc = this.velocity > 0.78 ? 1 + accent.value : 1;
      return clamp(cutoff.value + this.fltEnv.value * envMod.value * acc, 50, sampleRate * 0.42);
    };
    const flt = osc.lpf(fc, reso);
    this.outL = signal(() => {
      const sat = Math.tanh(flt.value * drive.value) / Math.tanh(drive.value);
      return sat * this.ampEnv.value * level.value * (0.5 + 0.5 * this.velocity);
    });
  }
}

const synth = new Synth({ voice: AcidVoice, mode: "mono", glide: () => glide.value });
const out = synth.limit();

function onMidi(m) { synth.onMidi(m); }
function process(inputs, outputs) {
  outputs[0] = outputs[1] = out.value;
}
