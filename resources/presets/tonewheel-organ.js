// Tonewheel Drawbar Organ — additive 5-drawbar organ with rotary speaker (MIT)
const d16 = param("16' Sub", { min: 0, max: 1, default: 0.7 });
const d8 = param("8' Fund", { min: 0, max: 1, default: 1.0 });
const d4 = param("4' Oct", { min: 0, max: 1, default: 0.65 });
const d223 = param("2 2/3' 5th", { min: 0, max: 1, default: 0.35 });
const d2 = param("2' Super", { min: 0, max: 1, default: 0.25 });
const rotaryHz = param("Rotary Hz", { min: 0.4, max: 7.5, default: 1.2, unit: "Hz", curve: "log" });
const rotaryAmt = param("Rotary Depth", { min: 0, max: 1, default: 0.45 });
const drive = param("Overdrive", { min: 1, max: 4, default: 1.4 });
const level = param("Level", { min: 0, max: 0.6, default: 0.22 });

const rotLfo = new Sine(rotaryHz);
const rotLfoR = new Sine(() => rotaryHz.value * 1.03);

class OrganVoice extends Voice {
  constructor() {
    super();
    this.env = new ADSR(0.004, 0.02, 1.0, 0.035);
    this.p = 0;
    this.outL = signal(() => {
      const dt = this.freq() / sampleRate;
      this.p = (this.p + dt) % 1;
      const w = this.p * 2 * Math.PI;
      const s = Math.sin(w * 0.5) * d16.value +
                Math.sin(w) * d8.value +
                Math.sin(w * 2) * d4.value +
                Math.sin(w * 3) * d223.value +
                Math.sin(w * 4) * d2.value;
      return (s * 0.28) * this.env.value * level.value;
    });
  }
}

const synth = new Synth({ voice: OrganVoice, maxVoices: 6 });

function onMidi(m) { synth.onMidi(m); }
function process(inputs, outputs) {
  const dry = Math.tanh(synth.value * drive.value) / Math.tanh(drive.value);
  const amt = rotaryAmt.value * 0.45;
  outputs[0] = Math.tanh(dry * (1 + rotLfo.value * amt));
  outputs[1] = Math.tanh(dry * (1 - rotLfoR.value * amt));
}
