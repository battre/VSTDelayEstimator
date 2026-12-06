// dsp.js — schematic DSP primitives used by the detector charts.
// Real implementations live in audio_plugin/measure/*.cpp; these are
// stripped-down copies that operate on the synthetic envelopes.

(function (root) {
  'use strict';

  // RMS envelope: treats `env` as an already-rectified amplitude curve
  // and applies a moving-average over `windowSamples`.  Plenty for an
  // illustration; the real pipeline runs on the actual audio.
  function smoothRms (env, windowSamples = 10) {
    const out = new Float32Array (env.length);
    let sum = 0;
    let count = 0;
    for (let i = 0; i < env.length; ++i) {
      sum += env[i] * env[i];
      count++;
      if (i >= windowSamples) {
        sum -= env[i - windowSamples] * env[i - windowSamples];
        count--;
      }
      out[i] = Math.sqrt (sum / Math.max (1, count));
    }
    return out;
  }

  // Half-wave-rectified first difference of a curve.
  function halfWaveDerivative (curve) {
    const out = new Float32Array (curve.length);
    for (let i = 1; i < curve.length; ++i) {
      const d = curve[i] - curve[i - 1];
      out[i] = d > 0 ? d : 0;
    }
    return out;
  }

  // Find the maximum value + its index.
  function findPeak (curve) {
    let v = -Infinity;
    let idx = 0;
    for (let i = 0; i < curve.length; ++i) {
      if (curve[i] > v) { v = curve[i]; idx = i; }
    }
    return { value: v, index: idx };
  }

  // First index where curve[i] >= threshold.
  function firstAbove (curve, threshold) {
    for (let i = 0; i < curve.length; ++i)
      if (curve[i] >= threshold) return i;
    return -1;
  }

  // First index where curve[i] >= threshold AND gate[i] >= gateThreshold.
  // Used by RMS-derivative to require the cell to be loud enough at the
  // moment of detection.
  function firstAboveGated (curve, threshold, gate, gateThreshold) {
    for (let i = 0; i < curve.length; ++i)
      if (curve[i] >= threshold && gate[i] >= gateThreshold) return i;
    return -1;
  }

  // Walk *backwards* from `peakIdx` until amplitude drops below `level`.
  // Returns the first index reaching the level (i.e. the index just
  // before the peak crosses `level`).  Used by Peak-relative.
  function walkBackToLevel (env, peakIdx, level) {
    for (let i = peakIdx; i >= 0; --i)
      if (env[i] < level) return i + 1;
    return 0;
  }

  // dBFS / linear conversions.
  function linearToDbfs (x) {
    if (x <= 0) return -200;
    return 20 * Math.log10 (x);
  }
  function dbfsToLinear (db) { return Math.pow (10, db / 20); }

  // Rolling mean of the previous `lookback` samples (excluding the
  // current one).  Mirrors the lookback the real spectral-flux + HFC
  // detectors apply (OnsetDetector.cpp lines 437-454 / 520-555): the
  // novelty threshold tracks a slow-moving baseline, so a gentle
  // build-up doesn't trigger the detector just because the global
  // mean is small.
  function rollingMean (curve, lookback) {
    const out = new Float32Array (curve.length);
    let sum = 0, count = 0;
    for (let i = 0; i < curve.length; ++i) {
      out[i] = count > 0 ? sum / count : 0;
      sum += curve[i];
      count++;
      if (count > lookback) {
        sum -= curve[i - lookback];
        count--;
      }
    }
    return out;
  }

  // Mean of a curve (skipping NaNs).
  function mean (curve) {
    let s = 0, n = 0;
    for (let i = 0; i < curve.length; ++i) {
      const v = curve[i];
      if (!Number.isNaN (v)) { s += v; n++; }
    }
    return n > 0 ? s / n : 0;
  }

  // Pitch slope: |Δcents per ms|.  Returns NaN where source is NaN.
  function pitchSlope (cents, hopMs = 1) {
    const out = new Float32Array (cents.length);
    out[0] = 0;
    for (let i = 1; i < cents.length; ++i) {
      const a = cents[i - 1];
      const b = cents[i];
      if (Number.isNaN (a) || Number.isNaN (b)) { out[i] = 0; continue; }
      out[i] = Math.abs (b - a) / hopMs;
    }
    // Light smoothing so the chart looks like a curve, not a sawtooth.
    return smoothRms (out, 8);
  }

  // First frame where pitch is inside [target - tol, target + tol]
  // and stays inside for `sustainSamples` consecutive samples.
  function firstSustainedInBand (cents, target, tolCents, sustainSamples) {
    let count = 0;
    let arrivedAt = -1;
    for (let i = 0; i < cents.length; ++i) {
      const v = cents[i];
      if (!Number.isNaN (v) && Math.abs (v - target) <= tolCents) {
        if (count === 0) arrivedAt = i;
        count++;
        if (count >= sustainSamples) return arrivedAt;
      } else {
        count = 0;
        arrivedAt = -1;
      }
    }
    return -1;
  }

  // First frame whose pitch is *outside* the source band, after the
  // source band has been seen for at least `confirmSamples`.
  function firstDepartureFromBand (cents, source, tolCents, confirmSamples) {
    let inBand = 0;
    for (let i = 0; i < cents.length; ++i) {
      const v = cents[i];
      const within = !Number.isNaN (v) && Math.abs (v - source) <= tolCents;
      if (within) inBand++;
      else if (inBand >= confirmSamples) return i;
    }
    return -1;
  }

  // First frame whose pitch is closer to note2 than note1 (geometric
  // midpoint crossing).
  function firstMidpointCrossing (cents, note1, note2) {
    const mid = (note1 + note2) / 2;
    const direction = note2 > note1 ? 1 : -1;
    for (let i = 0; i < cents.length; ++i) {
      const v = cents[i];
      if (!Number.isNaN (v) && direction * (v - mid) > 0) return i;
    }
    return -1;
  }

  // Symmetric moving average with half-width `radius` (clamped at edges).
  // Zero-phase for symmetric windows; mirrors SustainOnsetDetector.cpp's
  // ~25 ms envelope smoother.
  function smoothMovingAverage (values, radius = 12) {
    const n = values.length;
    if (n <= 1 || radius <= 0) return new Float32Array (values);
    const out = new Float32Array (n);
    for (let i = 0; i < n; ++i) {
      const lo = Math.max (0, i - radius);
      const hi = Math.min (n - 1, i + radius);
      let sum = 0;
      for (let j = lo; j <= hi; ++j) sum += values[j];
      out[i] = sum / (hi - lo + 1);
    }
    return out;
  }

  // Map a rise-factor knob (range [1.1, 10.0]) to a peak-fraction
  // threshold in [0.05, 0.95].  Mirrors OnsetDetector.cpp's
  // `riseFactorToPeakFraction`.
  function riseFactorToPeakFraction (riseFactor) {
    const clamped = Math.max (1.05, riseFactor);
    return Math.min (0.95, Math.max (0.05, 1 - 1 / clamped));
  }

  // Median of a curve starting at `startIdx`.
  function median (curve, startIdx = 0) {
    const vals = [];
    for (let i = startIdx; i < curve.length; ++i)
      if (!Number.isNaN (curve[i])) vals.push (curve[i]);
    if (!vals.length) return 0;
    vals.sort ((a, b) => a - b);
    return vals[Math.floor (vals.length / 2)];
  }

  // Gordon (1987) Perceptual Attack Time: compresses RMS into log
  // loudness L(t) = log(1 + 100 * rms(t)), isolates the rising attack
  // region up to `stopFraction * peakRms` (1.0 for Short, 0.9 for
  // Sustain), gates by `floorDb` below peak RMS, and computes the time
  // centroid weighted by squared positive loudness slope max(0, ΔL)².
  function perceptualAttackTime (rms, { floorDb = -20, stopFraction = 1.0 } = {}) {
    const n = rms.length;
    const peak = findPeak (rms);
    const peakRms = peak.value;
    const peakIdx = peak.index;
    let attackEndIdx = peakIdx;
    if (stopFraction < 1.0 && peakRms > 0) {
      const minFirstPeak = 0.25 * peakRms;
      const stopLevel = stopFraction * peakRms;
      let runningMax = 0;
      let runningMaxIdx = 0;
      for (let i = 0; i <= peakIdx; ++i) {
        if (rms[i] > runningMax) { runningMax = rms[i]; runningMaxIdx = i; }
        if (runningMax >= minFirstPeak && rms[i] <= 0.95 * runningMax) {
          attackEndIdx = runningMaxIdx;
          break;
        }
        if (rms[i] >= stopLevel) { attackEndIdx = i; break; }
      }
    }
    const floorLin = peakRms * dbfsToLinear (floorDb);
    const invPeak = (stopFraction < 1.0 && peakRms > 0) ? (1.0 / peakRms) : 1.0;
    const loudness = new Float32Array (n);
    for (let i = 0; i < n; ++i)
      loudness[i] = Math.log1p (100 * Math.max (0, rms[i]) * invPeak);

    const weights = new Float32Array (n);
    let weightedSum = 0;
    let weightTotal = 0;
    for (let i = 1; i <= attackEndIdx; ++i) {
      if (rms[i] < floorLin) continue;
      const dL = Math.max (0, loudness[i] - loudness[i - 1]);
      const w = dL * dL;
      weights[i] = w;
      weightedSum += i * w;
      weightTotal += w;
    }
    const centroidIdx = weightTotal > 0 ? Math.round (weightedSum / weightTotal) : peakIdx;
    return { centroidIdx, peakIdx, attackEndIdx, floorLin, loudness, weights };
  }

  // Public API.
  root.Dsp = {
    smoothRms, smoothMovingAverage, halfWaveDerivative, findPeak,
    firstAbove, firstAboveGated, walkBackToLevel,
    linearToDbfs, dbfsToLinear, mean, median, rollingMean,
    riseFactorToPeakFraction, perceptualAttackTime,
    pitchSlope, firstSustainedInBand, firstDepartureFromBand, firstMidpointCrossing,
  };
})(window);
