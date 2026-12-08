// 808 Analog Drum Kit — inspired by Mutable Plaits / classic 808 DSP (MIT)
// MIDI map: C2 (36) Kick, D2 (38) Snare, D#2 (39) Clap, F#2 (42) Closed Hat, A#2 (46) Open Hat, G2 (43) Tom.
// Any other MIDI note triggers the pitched Kick/Tom for easy auditioning.
const kickDecay = param("Kick Decay", { min: 0.08, max: 1.4, default: 0.42, unit: "s", curve: "log" });
const kickTone = param("Kick Punch", { min: 40, max: 180, default: 56, unit: "Hz" });
const snareSnap = param("Snare Snap", { min: 0, max: 1, default: 0.7 });
const hatDecay = param("Hat Decay", { min: 0.02, max: 0.6, default: 0.08, unit: "s", curve: "log" });
const drive = param("Drive", { min: 1, max: 4, default: 1.5 });
const level = param("Level", { min: 0, max: 0.9, default: 0.55 });

const kick = { amp: 0, pEnv: 0, phase: 0, freq: 55 };
const snare = { amp: 0, toneAmp: 0, phase: 0 };
const hat = { amp: 0, dec: 0.06, hp: 0, last: 0 };
const clap = { amp: 0, t: 0 };
const tom = { amp: 0, phase: 0, freq: 110 };

function onMidi(m) {
  if (m.type !== "noteOn" || m.velocity <= 0) return;
  const v = 0.35 + 0.65 * m.velocity;
  if (m.note === 36) { kick.amp = v; kick.pEnv = 1; kick.phase = 0; kick.freq = kickTone.value; }
  else if (m.note === 38) { snare.amp = v; snare.toneAmp = v; snare.phase = 0; }
  else if (m.note === 39) { clap.amp = v; clap.t = 0; }
  else if (m.note === 42) { hat.amp = v * 0.7; hat.dec = hatDecay.value; }
  else if (m.note === 46) { hat.amp = v * 0.75; hat.dec = hatDecay.value * 4.5; }
  else if (m.note === 43) { tom.amp = v; tom.phase = 0; tom.freq = 115; }
  else {
    // Allow any keyboard note (e.g. C4=60) to trigger a pitched 808 sub kick
    kick.amp = v; kick.pEnv = 1; kick.phase = 0;
    kick.freq = clamp(mtof(m.note) * 0.25, 36, 180);
  }
}

function process(inputs, outputs) {
  let sum = 0;

  if (kick.amp > 1e-4) {
    const f = kick.freq + kick.pEnv * 190;
    kick.phase = (kick.phase + f / sampleRate) % 1;
    sum += Math.sin(kick.phase * 2 * Math.PI) * kick.amp;
    kick.pEnv *= Math.exp(-1 / (0.022 * sampleRate));
    kick.amp *= Math.exp(-1 / (kickDecay.value * sampleRate));
  }

  if (snare.amp > 1e-4) {
    snare.phase = (snare.phase + 185 / sampleRate) % 1;
    const tone = Math.sin(snare.phase * 2 * Math.PI) * snare.toneAmp * 0.5;
    const noise = (Math.random() * 2 - 1) * snare.amp * snareSnap.value * 0.7;
    sum += tone + noise;
    snare.toneAmp *= Math.exp(-1 / (0.06 * sampleRate));
    snare.amp *= Math.exp(-1 / (0.14 * sampleRate));
  }

  if (clap.amp > 1e-4) {
    clap.t += 1 / sampleRate;
    const burst = (clap.t < 0.032 && (Math.floor(clap.t * 100) % 2 === 0)) ? 1.0 : 0.45;
    sum += (Math.random() * 2 - 1) * clap.amp * burst * 0.6;
    clap.amp *= Math.exp(-1 / (0.16 * sampleRate));
  }

  if (hat.amp > 1e-4) {
    const n = Math.random() * 2 - 1;
    const hp = n - hat.last;
    hat.last = n;
    sum += hp * hat.amp * 0.45;
    hat.amp *= Math.exp(-1 / (Math.max(0.015, hat.dec) * sampleRate));
  }

  if (tom.amp > 1e-4) {
    tom.phase = (tom.phase + tom.freq / sampleRate) % 1;
    sum += Math.sin(tom.phase * 2 * Math.PI) * tom.amp * 0.7;
    tom.amp *= Math.exp(-1 / (0.24 * sampleRate));
  }

  const out = Math.tanh(sum * drive.value * level.value);
  outputs[0] = outputs[1] = out;
}
