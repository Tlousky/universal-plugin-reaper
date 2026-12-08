// FM Glass Bell — Chowning / DX inharmonic FM bell (MIT)
const ratio = param("Mod Ratio", { min: 0.5, max: 8.0, default: 2.756 });
const index = param("FM Index", { min: 0, max: 10, default: 4.5 });
const feedback = param("Feedback", { min: 0, max: 1.5, default: 0.25 });
const decay = param("Bell Decay", { min: 0.2, max: 6.0, default: 2.8, unit: "s", curve: "log" });
const brightness = param("Index Decay", { min: 0.05, max: 3.0, default: 0.85, unit: "s", curve: "log" });
const level = param("Level", { min: 0, max: 0.7, default: 0.25 });

class BellVoice extends Voice {
  constructor() {
    super();
    this.ampEnv = new ADSR(0.001, decay, 0.0, 0.6);
    this.modEnv = new ADSR(0.001, brightness, 0.0, 0.3);
    this.pc = 0; this.pm = 0; this.lastMod = 0;
    this.outL = signal(() => {
      const f = this.freq();
      const dt = f / sampleRate;
      this.pc = (this.pc + dt) % 1;
      this.pm = (this.pm + dt * ratio.value) % 1;
      const twoPi = 2 * Math.PI;
      const mod = Math.sin(this.pm * twoPi + this.lastMod * feedback.value);
      this.lastMod = mod;
      const car = Math.sin(this.pc * twoPi + mod * index.value * this.modEnv.value * (0.4 + 0.6 * this.velocity));
      return car * this.ampEnv.value * level.value * (0.4 + 0.6 * this.velocity);
    });
  }
}

const synth = new Synth({ voice: BellVoice, maxVoices: 6 });
const out = synth.limit();

function onMidi(m) { synth.onMidi(m); }
function process(inputs, outputs) {
  outputs[0] = outputs[1] = out.value;
}
