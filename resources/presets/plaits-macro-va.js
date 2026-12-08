// Plaits Macro VA & Wavefolder — inspired by Mutable Instruments Plaits (MIT)
const harmonics = param("Harmonics", { min: 0, max: 1, default: 0.35 });
const timbre = param("Timbre (Fold)", { min: 0, max: 1, default: 0.45 });
const morph = param("Morph", { min: 0, max: 1, default: 0.4 });
const attack = param("Attack", { min: 0.002, max: 1.5, default: 0.015, unit: "s", curve: "log" });
const decay = param("Decay", { min: 0.05, max: 2.5, default: 0.45, unit: "s", curve: "log" });
const sustain = param("Sustain", { min: 0, max: 1, default: 0.6 });
const release = param("Release", { min: 0.03, max: 2.5, default: 0.4, unit: "s", curve: "log" });
const level = param("Level", { min: 0, max: 0.7, default: 0.26 });

function wavefold(x, gain) {
  const y = x * gain;
  return Math.sin(y) + 0.35 * Math.sin(y * 3);
}

class PlaitsVoice extends Voice {
  constructor() {
    super();
    this.env = new ADSR(attack, decay, sustain, release);
    this.saw1 = this.pitch.saw();
    this.saw2 = new Saw(() => this.freq() * (1 + harmonics.value * 0.03));
    this.pls = this.pitch.pulse(() => 0.15 + morph.value * 0.7);
    const folded = signal(() => {
      const m = morph.value;
      const raw = (this.saw1.value * 0.55 + this.saw2.value * 0.45) * (1 - m) + this.pls.value * m;
      return wavefold(raw, 1 + timbre.value * 5.5) * 0.65;
    });
    const tone = folded.lpf(() => clamp(900 + timbre.value * 7000 * this.env.value, 120, sampleRate * 0.42), 1.1);
    this.outL = tone.mul(this.env).mul(() => level.value * (0.4 + 0.6 * this.velocity));
  }
}

const synth = new Synth({ voice: PlaitsVoice, maxVoices: 6 });
const out = synth.limit();

function onMidi(m) { synth.onMidi(m); }
function process(inputs, outputs) {
  outputs[0] = outputs[1] = out.value;
}
