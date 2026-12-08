// SH-101 Mono Sub Lead — classic mono/legato subtractive synth (MIT)
const sawLvl = param("Saw", { min: 0, max: 1, default: 0.7 });
const pulseLvl = param("Pulse", { min: 0, max: 1, default: 0.6 });
const subLvl = param("Sub -1 Oct", { min: 0, max: 1, default: 0.45 });
const noiseLvl = param("Noise", { min: 0, max: 0.5, default: 0.05 });
const pw = param("Pulse Width", { min: 0.1, max: 0.9, default: 0.35 });
const cutoff = param("Cutoff", { min: 100, max: 12000, default: 2200, unit: "Hz", curve: "log" });
const reso = param("Resonance", { min: 0.5, max: 8, default: 1.8 });
const envAmt = param("Env Mod", { min: 0, max: 6000, default: 2000, unit: "Hz" });
const glide = param("Portamento", { min: 0.001, max: 0.25, default: 0.03, unit: "s", curve: "log" });
const level = param("Level", { min: 0, max: 0.8, default: 0.3 });

class SHVoice extends Voice {
  constructor() {
    super();
    this.env = new ADSR(0.005, 0.22, 0.65, 0.18);
    this.saw = this.pitch.saw();
    this.pls = this.pitch.pulse(pw);
    this.sub = new Pulse(() => this.freq() * 0.5, 0.5);
    this.nse = new Noise();
    const mix = signal(() => (
      this.saw.value * sawLvl.value + this.pls.value * pulseLvl.value +
      this.sub.value * subLvl.value + this.nse.value * noiseLvl.value
    ) * 0.5);
    const flt = mix.lpf(() => clamp(cutoff.value + this.env.value * envAmt.value, 60, sampleRate * 0.42), reso);
    this.outL = flt.mul(this.env).mul(() => level.value * (0.4 + 0.6 * this.velocity));
  }
}

const synth = new Synth({ voice: SHVoice, mode: "legato", glide: () => glide.value });
const out = synth.limit();

function onMidi(m) { synth.onMidi(m); }
function process(inputs, outputs) {
  outputs[0] = outputs[1] = out.value;
}
