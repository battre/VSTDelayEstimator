// signals.js — synthetic signal + curve generators used by the detector
// charts.  These produce *illustrative* data — they don't match the app's
// real-audio output bit-for-bit; the point is to give the reader a clear
// picture of what each detector reacts to.

(function (root) {
  'use strict';

  const SR = 48000;          // samples per second
  const HOP = 1;             // ms hop for envelope curves
  const SECS = 1.2;          // total duration of every illustration

  // ── Helpers ──────────────────────────────────────────────────────────

  function zeros (n) { return new Float32Array (n); }

  function lerp (a, b, t) { return a + (b - a) * t; }

  function smoothstep (x) {
    x = Math.max (0, Math.min (1, x));
    return x * x * (3 - 2 * x);
  }

  // Linear-congruential RNG.  The seed is module-private so charts
  // can reset it to a known value at the top of each render() — that
  // way moving a slider gives the same noise pattern every frame
  // instead of shimmering.
  let _rngSeed = 0xdeadbeef;
  function rand () {
    _rngSeed = (_rngSeed * 1664525 + 1013904223) >>> 0;
    return _rngSeed / 0xffffffff;
  }
  function noise () { return rand () * 2 - 1; }
  function setSeed (n) { _rngSeed = (n >>> 0) || 1; }

  // ── Amplitude envelopes (ms → 0..1) ──────────────────────────────────

  // ADSR envelope with attack/decay/release in ms; sustain is the level
  // (0..1) held during the sustain phase.
  function adsr ({ attackMs = 30, decayMs = 80, sustainLevel = 0.55,
                    sustainMs = 600, releaseMs = 250, onsetMs = 200 } = {}) {
    const N = Math.round (SECS * 1000 / HOP);
    const env = zeros (N);
    for (let i = 0; i < N; ++i) {
      const t = i * HOP - onsetMs;
      if (t < 0) { env[i] = 0; continue; }
      if (t < attackMs) { env[i] = t / attackMs; continue; }
      const td = t - attackMs;
      if (td < decayMs) {
        env[i] = lerp (1, sustainLevel, td / decayMs);
        continue;
      }
      const ts = td - decayMs;
      if (ts < sustainMs) { env[i] = sustainLevel; continue; }
      const tr = ts - sustainMs;
      if (tr < releaseMs) {
        env[i] = lerp (sustainLevel, 0, tr / releaseMs);
        continue;
      }
      env[i] = 0;
    }
    return env;
  }

  // Slow swell: silent → linear ramp over `rampMs` → plateau.  Models
  // long-bowed strings or pad swells where the perceptual onset sits far
  // earlier than the 90 %-sustain crossing.
  function swell ({ rampMs = 700, plateau = 0.75,
                     plateauMs = 350, onsetMs = 100 } = {}) {
    const N = Math.round (SECS * 1000 / HOP);
    const env = zeros (N);
    for (let i = 0; i < N; ++i) {
      const t = i * HOP - onsetMs;
      if (t < 0) env[i] = 0;
      else if (t < rampMs) env[i] = plateau * smoothstep (t / rampMs);
      else if (t < rampMs + plateauMs) env[i] = plateau;
      else env[i] = plateau;  // hold; we don't show release
    }
    return env;
  }

  // Percussive hit: short sharp attack, fast decay, no sustain.
  function percussive ({ attackMs = 5, decayMs = 220, onsetMs = 200 } = {}) {
    return adsr ({ attackMs, decayMs, sustainLevel: 0, sustainMs: 0,
                   releaseMs: 0, onsetMs });
  }

  // Add a low-level broadband burst before the actual onset to demonstrate
  // why absolute-threshold detectors mis-fire on natural recordings.
  function withPreAttackNoise (env, { startMs = 50, durMs = 100, level = 0.06 } = {}) {
    const out = new Float32Array (env);
    const i0 = Math.round (startMs / HOP);
    const i1 = Math.min (out.length, Math.round ((startMs + durMs) / HOP));
    for (let i = i0; i < i1; ++i)
      out[i] += level * Math.abs (noise ());
    return out;
  }

  // ── Pitch contours (cents-vs-time relative to some reference note) ──
  //
  // Pitch is expressed in absolute MIDI semitones * 100 (so 6000 = C5).
  // We always return the same length as the envelopes for easy overlay.

  // Stable sustain on `note` (MIDI), with a brief overshoot at the start
  // to show why arrival detectors gate on a sustain window.
  function pitchSustain ({ note = 60, onsetMs = 200, settleMs = 80,
                            overshootCents = 60 } = {}) {
    const N = Math.round (SECS * 1000 / HOP);
    const cents = zeros (N);
    for (let i = 0; i < N; ++i) {
      const t = i * HOP - onsetMs;
      if (t < 0) { cents[i] = NaN; continue; }
      if (t < settleMs) {
        const k = t / settleMs;
        cents[i] = note * 100 + overshootCents * (1 - k) * (1 - k);
      } else {
        // Subtle vibrato on the sustained pitch.
        cents[i] = note * 100 + 4 * Math.sin (2 * Math.PI * 5 * t / 1000);
      }
    }
    return cents;
  }

  // Slur from note1 → note2 with a controlled slide.
  function pitchSlur ({ note1 = 60, note2 = 64,
                         hold1Ms = 250, slideMs = 80,
                         settleMs = 60, onsetMs = 100 } = {}) {
    const N = Math.round (SECS * 1000 / HOP);
    const cents = zeros (N);
    for (let i = 0; i < N; ++i) {
      const t = i * HOP - onsetMs;
      if (t < 0) { cents[i] = NaN; continue; }
      if (t < hold1Ms) {
        cents[i] = note1 * 100 + 3 * Math.sin (2 * Math.PI * 5 * t / 1000);
      } else if (t < hold1Ms + slideMs) {
        const k = (t - hold1Ms) / slideMs;
        // S-curve slide so the slope detector has a clear peak in the middle.
        cents[i] = lerp (note1 * 100, note2 * 100, smoothstep (k));
      } else if (t < hold1Ms + slideMs + settleMs) {
        const k = (t - hold1Ms - slideMs) / settleMs;
        // Slight overshoot of note2 settling back.
        cents[i] = note2 * 100 + 30 * (1 - k) * Math.cos (k * 6);
      } else {
        const tt = t - hold1Ms - slideMs - settleMs;
        cents[i] = note2 * 100 + 3 * Math.sin (2 * Math.PI * 5 * tt / 1000);
      }
    }
    return cents;
  }

  // ── Spectral curves (schematic) ──────────────────────────────────────
  //
  // Real STFT would be expensive in the browser and bigger than the
  // illustration needs.  We synthesise a per-frame spectral magnitude
  // matrix from the amplitude envelope + a few harmonic profiles.

  function spectrogramFromEnv (env, { bins = 48, harmonics = [1, 2, 3, 5, 8],
                                          tilt = 0.55, noiseFloor = 0.04 } = {}) {
    const N = env.length;
    const matrix = new Float32Array (N * bins);
    // Pick a fundamental bin around 12 so harmonics stack nicely upward.
    const fundBin = 6;
    for (let i = 0; i < N; ++i) {
      const a = env[i];
      for (let b = 0; b < bins; ++b)
        matrix[i * bins + b] = noiseFloor * (0.6 + 0.4 * rand ());
      for (const h of harmonics) {
        const idx = fundBin * h;
        if (idx >= bins) break;
        const weight = Math.pow (tilt, h - 1);
        matrix[i * bins + idx] += a * weight;
        if (idx + 1 < bins) matrix[i * bins + idx + 1] += a * weight * 0.4;
        if (idx - 1 >= 0)   matrix[i * bins + idx - 1] += a * weight * 0.4;
      }
    }
    return { matrix, bins, frames: N };
  }

  // Spectral-flux novelty curve: per-frame sum of half-wave-rectified
  // bin-differences.
  function spectralFlux (spec) {
    const { matrix, bins, frames } = spec;
    const flux = zeros (frames);
    for (let i = 1; i < frames; ++i) {
      let s = 0;
      for (let b = 0; b < bins; ++b) {
        const d = matrix[i * bins + b] - matrix[(i - 1) * bins + b];
        if (d > 0) s += d;
      }
      flux[i] = s;
    }
    return flux;
  }

  // SuperFlux novelty curve (Böck & Widmer 2013): log-compressed
  // magnitudes log(1 + 100 * |X|) with a 3-bin frequency max-filter on
  // the previous frame to suppress vibrato-induced false positives.
  function superFlux (spec) {
    const { matrix, bins, frames } = spec;
    const flux = zeros (frames);
    const logMag = new Float32Array (frames * bins);
    for (let i = 0; i < logMag.length; ++i)
      logMag[i] = Math.log1p (100 * Math.max (0, matrix[i]));
    for (let i = 1; i < frames; ++i) {
      let s = 0;
      const curOff  = i * bins;
      const prevOff = (i - 1) * bins;
      for (let b = 0; b < bins; ++b) {
        let prevMax = logMag[prevOff + b];
        if (b > 0)        prevMax = Math.max (prevMax, logMag[prevOff + b - 1]);
        if (b + 1 < bins) prevMax = Math.max (prevMax, logMag[prevOff + b + 1]);
        const d = logMag[curOff + b] - prevMax;
        if (d > 0) s += d;
      }
      flux[i] = s;
    }
    return flux;
  }

  // HFC: frequency-weighted spectral power Σ k·|X[k,n]|².  Spikes on
  // broadband transient bursts.
  function hfc (spec) {
    const { matrix, bins, frames } = spec;
    const out = zeros (frames);
    for (let i = 0; i < frames; ++i) {
      let s = 0;
      for (let b = 0; b < bins; ++b) {
        const m = matrix[i * bins + b];
        s += (b + 1) * m * m;
      }
      out[i] = s;
    }
    return out;
  }

  // ── Public API ───────────────────────────────────────────────────────

  root.Signals = {
    SR, HOP, SECS,
    adsr, swell, percussive, withPreAttackNoise,
    pitchSustain, pitchSlur,
    spectrogramFromEnv, spectralFlux, superFlux, hfc,
    noise, rand, setSeed,
  };
})(window);
