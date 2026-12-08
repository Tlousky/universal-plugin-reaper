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
const hat = { amp: 0, dec: 0.06, last: 0 };
const clap = { amp: 0, t: 0 };
const tom = { amp: 0, phase: 0, freq: 110 };

function processBlock(inputs, outputs, frames, midi, midiCount) {
  const outL = outputs[0], outR = outputs[1];
  const sr = sampleRate, invSr = 1 / sr;
  const twoPi = 2 * Math.PI;
  const kDecC = Math.exp(-invSr / Math.max(0.02, kickDecay.value));
  const kPitchC = Math.exp(-invSr / 0.022);
  const sToneC = Math.exp(-invSr / 0.06);
  const sAmpC = Math.exp(-invSr / 0.14);
  const cAmpC = Math.exp(-invSr / 0.16);
  const tAmpC = Math.exp(-invSr / 0.24);
  const sSnap = snareSnap.value * 0.7;
  const kTone = kickTone.value;
  const hDecBase = hatDecay.value;
  const gain = drive.value * level.value;

  let mi = 0;
  for (let i = 0; i < frames; i++) {
    while (mi < midiCount) {
      const o = mi * 8;
      if ((midi[o] | (midi[o + 1] << 8)) > i) break;
      const st = midi[o + 3] & 0xF0, note = midi[o + 4], velocity = midi[o + 5];
      mi++;
      if (st !== 0x90 || velocity <= 0) continue;
      const v = 0.35 + 0.65 * (velocity / 127);
      if (note === 36) { kick.amp = v; kick.pEnv = 1; kick.phase = 0; kick.freq = kTone; }
      else if (note === 38) { snare.amp = v; snare.toneAmp = v; snare.phase = 0; }
      else if (note === 39) { clap.amp = v; clap.t = 0; }
      else if (note === 42) { hat.amp = v * 0.7; hat.dec = hDecBase; }
      else if (note === 46) { hat.amp = v * 0.75; hat.dec = hDecBase * 4.5; }
      else if (note === 43) { tom.amp = v; tom.phase = 0; tom.freq = 115; }
      else {
        kick.amp = v; kick.pEnv = 1; kick.phase = 0;
        let f = 440 * Math.pow(2, (note - 69) / 12) * 0.25;
        if (f < 36) f = 36; else if (f > 180) f = 180;
        kick.freq = f;
      }
    }

    let sum = 0;
    if (kick.amp > 1e-4) {
      const f = kick.freq + kick.pEnv * 190;
      kick.phase += f * invSr;
      if (kick.phase >= 1) kick.phase -= 1;
      sum += Math.sin(kick.phase * twoPi) * kick.amp;
      kick.pEnv *= kPitchC;
      kick.amp *= kDecC;
    }

    if (snare.amp > 1e-4) {
      snare.phase += 185 * invSr;
      if (snare.phase >= 1) snare.phase -= 1;
      const tone = Math.sin(snare.phase * twoPi) * snare.toneAmp * 0.5;
      const noise = (Math.random() * 2 - 1) * snare.amp * sSnap;
      sum += tone + noise;
      snare.toneAmp *= sToneC;
      snare.amp *= sAmpC;
    }

    if (clap.amp > 1e-4) {
      clap.t += invSr;
      const burst = (clap.t < 0.032 && (Math.floor(clap.t * 100) % 2 === 0)) ? 1.0 : 0.45;
      sum += (Math.random() * 2 - 1) * clap.amp * burst * 0.6;
      clap.amp *= cAmpC;
    }

    if (hat.amp > 1e-4) {
      const n = Math.random() * 2 - 1;
      const hp = n - hat.last;
      hat.last = n;
      sum += hp * hat.amp * 0.45;
      hat.amp *= Math.exp(-invSr / Math.max(0.015, hat.dec));
    }

    if (tom.amp > 1e-4) {
      tom.phase += tom.freq * invSr;
      if (tom.phase >= 1) tom.phase -= 1;
      sum += Math.sin(tom.phase * twoPi) * tom.amp * 0.7;
      tom.amp *= tAmpC;
    }

    const out = Math.tanh(sum * gain);
    outL[i] = out;
    outR[i] = out;
  }
}
