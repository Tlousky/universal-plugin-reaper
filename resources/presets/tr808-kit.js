// 808 Analog Drum Kit — inspired by Mutable Plaits / classic TR-808 DSP (MIT)
// Mapped by pitch class across every octave (matches GM layout at C2=36, C3=48, C4=60):
//   C: Kick | C#: Rimshot | D/E: Snare | D#: Clap | F/G/A: Low/Mid/High Tom
//   F#: Closed Hat | G#: Cowbell | A#: Open Hat | B: Cymbal
const kickDecay = param("Kick Decay", { min: 0.08, max: 1.4, default: 0.42, unit: "s", curve: "log" });
const kickTone = param("Kick Punch", { min: 40, max: 180, default: 56, unit: "Hz" });
const snareSnap = param("Snare Snap", { min: 0, max: 1, default: 0.72 });
const hatDecay = param("Hat Decay", { min: 0.02, max: 0.6, default: 0.08, unit: "s", curve: "log" });
const drive = param("Drive", { min: 1, max: 4, default: 1.5 });
const level = param("Level", { min: 0, max: 0.9, default: 0.55 });

const kick = { amp: 0, pEnv: 0, phase: 0, freq: 56 };
const snare = { amp: 0, toneAmp: 0, phase: 0, toneFreq: 185 };
const hat = { amp: 0, dec: 0.06, last: 0, last2: 0 };
const clap = { amp: 0, t: 0 };
const tom = { amp: 0, pEnv: 0, phase: 0, freq: 110 };
const cowbell = { amp: 0, ph1: 0, ph2: 0, bp1: 0, bp2: 0 };
const rim = { amp: 0, ph: 0 };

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
  const tPitchC = Math.exp(-invSr / 0.035);
  const cbAmpC = Math.exp(-invSr / 0.18);
  const rimAmpC = Math.exp(-invSr / 0.018);
  const sSnap = snareSnap.value * 0.72;
  const kTone = kickTone.value;
  const hDecBase = hatDecay.value;
  const gain = drive.value * level.value;
  const cbBpF = Math.min(0.6, 2 * Math.sin(Math.PI * 800 * invSr));

  let mi = 0;
  for (let i = 0; i < frames; i++) {
    while (mi < midiCount) {
      const o = mi * 8;
      if ((midi[o] | (midi[o + 1] << 8)) > i) break;
      const st = midi[o + 3] & 0xF0, note = midi[o + 4], velocity = midi[o + 5];
      mi++;
      if (st !== 0x90 || velocity <= 0) continue;
      const v = 0.35 + 0.65 * (velocity / 127);
      const pc = ((note % 12) + 12) % 12;
      if (pc === 0) {
        kick.amp = v; kick.pEnv = 1; kick.phase = 0; kick.freq = kTone;
      } else if (pc === 1) {
        rim.amp = v * 0.9; rim.ph = 0;
      } else if (pc === 2 || pc === 4) {
        snare.amp = v; snare.toneAmp = v; snare.phase = 0;
        snare.toneFreq = pc === 4 ? 225 : 185;
      } else if (pc === 3) {
        clap.amp = v; clap.t = 0;
      } else if (pc === 5) {
        tom.amp = v; tom.pEnv = 1; tom.phase = 0; tom.freq = 86;
      } else if (pc === 6) {
        hat.amp = v * 0.72; hat.dec = hDecBase;
      } else if (pc === 7) {
        tom.amp = v; tom.pEnv = 1; tom.phase = 0; tom.freq = 122;
      } else if (pc === 8) {
        cowbell.amp = v * 0.75; cowbell.ph1 = 0; cowbell.ph2 = 0;
      } else if (pc === 9) {
        tom.amp = v; tom.pEnv = 1; tom.phase = 0; tom.freq = 168;
      } else if (pc === 10) {
        hat.amp = v * 0.78; hat.dec = hDecBase * 4.5;
      } else {
        hat.amp = v * 0.82; hat.dec = hDecBase * 9.0;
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
      snare.phase += snare.toneFreq * invSr;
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
      sum += (Math.random() * 2 - 1) * clap.amp * burst * 0.65;
      clap.amp *= cAmpC;
    }

    if (hat.amp > 1e-4) {
      const n = Math.random() * 2 - 1;
      const hp = n - 1.6 * hat.last + 0.65 * hat.last2;
      hat.last2 = hat.last;
      hat.last = n;
      sum += hp * hat.amp * 0.42;
      hat.amp *= Math.exp(-invSr / Math.max(0.015, hat.dec));
    }

    if (tom.amp > 1e-4) {
      const tf = tom.freq * (1 + tom.pEnv * 0.45);
      tom.phase += tf * invSr;
      if (tom.phase >= 1) tom.phase -= 1;
      sum += Math.sin(tom.phase * twoPi) * tom.amp * 0.72;
      tom.pEnv *= tPitchC;
      tom.amp *= tAmpC;
    }

    if (cowbell.amp > 1e-4) {
      cowbell.ph1 += 540 * invSr; if (cowbell.ph1 >= 1) cowbell.ph1 -= 1;
      cowbell.ph2 += 800 * invSr; if (cowbell.ph2 >= 1) cowbell.ph2 -= 1;
      const raw = ((cowbell.ph1 < 0.5 ? 1 : -1) + (cowbell.ph2 < 0.5 ? 1 : -1)) * 0.5;
      cowbell.bp1 += cbBpF * (raw - cowbell.bp2 - 0.35 * cowbell.bp1);
      cowbell.bp2 += cbBpF * cowbell.bp1;
      sum += cowbell.bp1 * cowbell.amp * 0.65;
      cowbell.amp *= cbAmpC;
    }

    if (rim.amp > 1e-4) {
      rim.ph += 1660 * invSr; if (rim.ph >= 1) rim.ph -= 1;
      sum += (Math.sin(rim.ph * twoPi) * 0.65 + (Math.random() * 2 - 1) * 0.35) * rim.amp;
      rim.amp *= rimAmpC;
    }

    const out = Math.tanh(sum * gain);
    outL[i] = out;
    outR[i] = out;
  }
}
