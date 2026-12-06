// detector-charts.js — one renderer class per onset detector.  Each
// chart works against a synthetic signal (generated in signals.js) and
// reacts to one or two sliders so the reader can build intuition for
// what each detector reacts to.

(function (root) {
  'use strict';

  const S = root.Signals;
  const D = root.Dsp;

  // ── Shared drawing helpers ───────────────────────────────────────────

  const COLOUR = {
    bg:      '#1c1f24',
    grid:    '#2a2f3a',
    border:  '#3d4350',
    textDim: '#9aa0ad',
    text:    '#f0f2f5',
    signal:  '#5cb6ff',
    derived: '#f0b15d',
    thresh:  '#7ddc8d',
    fire:    '#ff5c80',
    band:    'rgba(92, 182, 255, 0.16)',
    band2:   'rgba(125, 220, 141, 0.16)',
    shade:   'rgba(125, 220, 141, 0.12)',
  };

  // High-DPI canvas setup.  Canvas CSS width comes from the parent's
  // layout; we resize the backing store to the device pixel ratio.
  function fitCanvas (canvas, cssHeight) {
    const dpr = window.devicePixelRatio || 1;
    const w = canvas.clientWidth;
    canvas.style.height = cssHeight + 'px';
    canvas.width  = Math.max (1, Math.round (w * dpr));
    canvas.height = Math.max (1, Math.round (cssHeight * dpr));
    const ctx = canvas.getContext ('2d');
    ctx.setTransform (dpr, 0, 0, dpr, 0, 0);
    return { ctx, w, h: cssHeight };
  }

  function clear (ctx, w, h) {
    ctx.fillStyle = COLOUR.bg;
    ctx.fillRect (0, 0, w, h);
  }

  function laneLabel (ctx, x, y, text, colour = COLOUR.textDim) {
    ctx.fillStyle = colour;
    ctx.font = '11px ui-monospace, monospace';
    ctx.textBaseline = 'top';
    ctx.fillText (text, x, y);
  }

  function timeGrid (ctx, lane, totalMs) {
    ctx.strokeStyle = COLOUR.grid;
    ctx.lineWidth = 1;
    const stepMs = 200;
    for (let t = 0; t <= totalMs; t += stepMs) {
      const x = lane.x + (t / totalMs) * lane.w;
      ctx.beginPath ();
      ctx.moveTo (x, lane.y);
      ctx.lineTo (x, lane.y + lane.h);
      ctx.stroke ();
    }
  }

  function drawCurve (ctx, lane, curve, opts = {}) {
    const { colour = COLOUR.signal, lineWidth = 1.5,
            minVal = 0, maxVal = 1, fill = false } = opts;
    const N = curve.length;
    ctx.beginPath ();
    let started = false;
    for (let i = 0; i < N; ++i) {
      const v = curve[i];
      if (Number.isNaN (v)) { started = false; continue; }
      const x = lane.x + (i / (N - 1)) * lane.w;
      const norm = (v - minVal) / (maxVal - minVal);
      const y = lane.y + lane.h - norm * lane.h;
      if (!started) { ctx.moveTo (x, y); started = true; }
      else          ctx.lineTo (x, y);
    }
    ctx.lineWidth = lineWidth;
    ctx.strokeStyle = colour;
    if (fill) {
      ctx.lineTo (lane.x + lane.w, lane.y + lane.h);
      ctx.lineTo (lane.x,          lane.y + lane.h);
      ctx.closePath ();
      ctx.fillStyle = colour;
      ctx.globalAlpha = 0.18;
      ctx.fill ();
      ctx.globalAlpha = 1;
    }
    ctx.stroke ();
  }

  function drawHLine (ctx, lane, value, opts = {}) {
    const { colour = COLOUR.thresh, dash = [4, 4],
            minVal = 0, maxVal = 1, label = null } = opts;
    const norm = (value - minVal) / (maxVal - minVal);
    const y = lane.y + lane.h - norm * lane.h;
    ctx.strokeStyle = colour;
    ctx.lineWidth = 1;
    ctx.setLineDash (dash);
    ctx.beginPath ();
    ctx.moveTo (lane.x, y);
    ctx.lineTo (lane.x + lane.w, y);
    ctx.stroke ();
    ctx.setLineDash ([]);
    if (label) {
      ctx.fillStyle = colour;
      ctx.font = '10px ui-monospace, monospace';
      ctx.textBaseline = 'bottom';
      ctx.fillText (label, lane.x + 4, y - 2);
    }
  }

  function drawVLine (ctx, lane, indexFrac, opts = {}) {
    const { colour = COLOUR.fire, label = null, dash = [] } = opts;
    const x = lane.x + indexFrac * lane.w;
    ctx.strokeStyle = colour;
    ctx.lineWidth = 1.5;
    ctx.setLineDash (dash);
    ctx.beginPath ();
    ctx.moveTo (x, lane.y);
    ctx.lineTo (x, lane.y + lane.h);
    ctx.stroke ();
    ctx.setLineDash ([]);
    if (label) {
      ctx.fillStyle = colour;
      ctx.font = '10px ui-monospace, monospace';
      ctx.textBaseline = 'top';
      ctx.fillText (label, Math.min (x + 4, lane.x + lane.w - 80), lane.y + 4);
    }
  }

  function drawBand (ctx, lane, fromValue, toValue, opts = {}) {
    const { colour = COLOUR.band, minVal = 0, maxVal = 1 } = opts;
    const a = (fromValue - minVal) / (maxVal - minVal);
    const b = (toValue   - minVal) / (maxVal - minVal);
    const y1 = lane.y + lane.h - Math.max (a, b) * lane.h;
    const y2 = lane.y + lane.h - Math.min (a, b) * lane.h;
    ctx.fillStyle = colour;
    ctx.fillRect (lane.x, y1, lane.w, y2 - y1);
  }

  function drawSpectrogram (ctx, lane, spec) {
    const { matrix, bins, frames } = spec;
    const colW = lane.w / frames;
    const rowH = lane.h / bins;
    let maxV = 0;
    for (let i = 0; i < matrix.length; ++i)
      if (matrix[i] > maxV) maxV = matrix[i];
    if (maxV <= 0) maxV = 1;
    for (let i = 0; i < frames; ++i) {
      for (let b = 0; b < bins; ++b) {
        const v = matrix[i * bins + b] / maxV;
        const a = Math.min (1, v * 1.6);
        if (a < 0.02) continue;
        ctx.fillStyle = `rgba(92, 182, 255, ${a.toFixed (3)})`;
        const x = lane.x + i * colW;
        const y = lane.y + lane.h - (b + 1) * rowH;
        ctx.fillRect (x, y, colW + 0.5, rowH + 0.5);
      }
    }
  }

  // Picks a sensible lane layout for `numLanes` lanes given the canvas.
  function makeLanes (w, h, num, opts = {}) {
    const padX = 12;
    const padTop = 14;
    const padBottom = 22;
    const gap = 10;
    const usableH = h - padTop - padBottom;
    const laneH = (usableH - gap * (num - 1)) / num;
    const lanes = [];
    for (let i = 0; i < num; ++i) {
      lanes.push ({
        x: padX,
        y: padTop + i * (laneH + gap),
        w: w - padX * 2,
        h: laneH,
      });
    }
    // Time-axis labels in the bottom margin.
    return { lanes, axisY: padTop + num * (laneH + gap) - gap + 4 };
  }

  function drawTimeAxis (ctx, lanes, axisY, totalMs, w) {
    ctx.fillStyle = COLOUR.textDim;
    ctx.font = '10px ui-monospace, monospace';
    ctx.textBaseline = 'top';
    const stepMs = 200;
    for (let t = 0; t <= totalMs; t += stepMs) {
      const x = lanes[0].x + (t / totalMs) * lanes[0].w;
      ctx.textAlign = t === 0 ? 'left' : (t >= totalMs ? 'right' : 'center');
      ctx.fillText (t + ' ms', x, axisY);
    }
    ctx.textAlign = 'left';
  }

  // Bind one slider element to a parameter; emits change events.
  function bindSlider (sliderEl, valueEl, formatter) {
    const update = () => {
      if (valueEl) valueEl.textContent = formatter (parseFloat (sliderEl.value));
    };
    sliderEl.addEventListener ('input', update);
    update ();
  }

  // ── Base class ───────────────────────────────────────────────────────

  class DetectorChart {
    constructor (canvas, params = {}, controls = {}) {
      this.canvas   = canvas;
      this.params   = params;
      this.controls = controls;
      this.totalMs  = S.SECS * 1000;
      this._wireControls ();
    }
    _wireControls () {
      for (const key of Object.keys (this.controls)) {
        const { slider, value, format } = this.controls[key];
        bindSlider (slider, value, v => format (v));
        slider.addEventListener ('input', () => this.render ());
      }
      window.addEventListener ('resize', () => this.render ());
    }
    _readParam (key) {
      const c = this.controls[key];
      return c ? parseFloat (c.slider.value) : this.params[key];
    }
    render () {
      // overridden
    }
  }

  // ── SHORT-ARTICULATION DETECTORS ──────────────────────────────────────

  // 1. Absolute threshold.
  class AbsoluteThresholdChart extends DetectorChart {
    render () {
      // Reset the module-private RNG to a chart-specific constant so
      // the noise pattern stays put across slider drags instead of
      // shimmering on every re-render.
      S.setSeed (0x4ab50100);
      // Attack starting at the same instant the pre-attack noise
      // ends (175 ms) so dragging the threshold slider walks the
      // firing marker visibly along the rise instead of snapping
      // between "in the noise" and "at the top".
      // The real detector smooths with a 3 ms RMS window before
      // comparing — match that here so the chart's firing matches the
      // app's behaviour.  Noise level lifted to 0.18 so even after RMS
      // smoothing the pre-attack window still sits comfortably above
      // −40 dBFS (the "fires on noise" failure-mode survives).
      const env = S.withPreAttackNoise (
        S.percussive ({ attackMs: 50, decayMs: 280, onsetMs: 175 }),
        { startMs: 60, durMs: 115, level: 0.18 });
      const rms = D.smoothRms (env, 14);
      const thresholdDb = this._readParam ('thresholdDb');
      const thresholdLin = D.dbfsToLinear (thresholdDb);
      const fireIdx = D.firstAbove (rms, thresholdLin);

      const { ctx, w, h } = fitCanvas (this.canvas, 180);
      clear (ctx, w, h);
      const { lanes, axisY } = makeLanes (w, h, 1);
      const lane = lanes[0];
      timeGrid (ctx, lane, this.totalMs);
      laneLabel (ctx, lane.x, lane.y - 12, 'RMS envelope (3 ms window)');

      drawCurve (ctx, lane, rms, { colour: COLOUR.signal, fill: true,
                                       minVal: 0, maxVal: 1 });
      drawHLine (ctx, lane, thresholdLin, {
        colour: COLOUR.thresh, minVal: 0, maxVal: 1,
        label: 'threshold = ' + thresholdDb.toFixed (1) + ' dBFS',
      });
      if (fireIdx >= 0)
        drawVLine (ctx, lane, fireIdx / (env.length - 1), {
          colour: COLOUR.fire, label: 'fires here',
        });
      drawTimeAxis (ctx, lanes, axisY, this.totalMs, w);
    }
  }

  // 2. Peak-relative.
  class PeakRelativeChart extends DetectorChart {
    render () {
      // Slow attack starting at 175 ms so the threshold (peak × dB below)
      // intersects the rising curve at clearly different points as the
      // slider moves.  The real detector computes a 1 ms RMS envelope
      // (eliminating sample-level phase and round-robin jitter) and scans
      // FORWARD from the start of the search window, capped at the peak —
      // not backward from the peak (see OnsetDetector.cpp:155-204).
      const rawEnv = S.percussive ({ attackMs: 250, decayMs: 320, onsetMs: 175 });
      const env = D.smoothRms (rawEnv, 4);
      const peak = D.findPeak (env);
      const dbBelow = this._readParam ('dbBelowPeak');
      const level = peak.value * D.dbfsToLinear (dbBelow);
      // Forward scan, capped at the peak so we never overshoot.
      let fireIdx = -1;
      for (let i = 0; i <= peak.index; ++i) {
        if (env[i] >= level) { fireIdx = i; break; }
      }

      const { ctx, w, h } = fitCanvas (this.canvas, 180);
      clear (ctx, w, h);
      const { lanes, axisY } = makeLanes (w, h, 1);
      const lane = lanes[0];
      timeGrid (ctx, lane, this.totalMs);
      laneLabel (ctx, lane.x, lane.y - 12, '1 ms RMS envelope — forward-scan capped at the peak');

      drawCurve (ctx, lane, env, { colour: COLOUR.signal, fill: true,
                                       minVal: 0, maxVal: 1 });
      drawHLine (ctx, lane, level, {
        colour: COLOUR.thresh, minVal: 0, maxVal: 1,
        label: dbBelow.toFixed (1) + ' dB below peak',
      });
      drawVLine (ctx, lane, peak.index / (env.length - 1), {
        colour: COLOUR.textDim, dash: [2, 4], label: 'peak',
      });
      if (fireIdx >= 0)
        drawVLine (ctx, lane, fireIdx / (env.length - 1), {
          colour: COLOUR.fire, label: 'fires here (first forward window at level)',
        });
      drawTimeAxis (ctx, lanes, axisY, this.totalMs, w);
    }
  }

  // 3. RMS derivative.
  class RmsDerivativeChart extends DetectorChart {
    render () {
      S.setSeed (0x52440300);
      // Smooth-stepped attack from 175 ms (same continuity trick the
      // first two charts use) and slow enough that the d/dt becomes a
      // visible bell — peak in the middle of the rise, gently
      // ascending before, gently descending after.  That way both
      // sliders have somewhere to walk: the peak-fraction slider
      // moves the firing point along the bell's rising flank, and the
      // floor slider visibly raises or lowers the noise gate beneath
      // the RMS curve.
      const env = S.withPreAttackNoise (
        S.swell ({ rampMs: 240, plateau: 0.9, plateauMs: 500, onsetMs: 175 }),
        { startMs: 60, durMs: 115, level: 0.04 });
      const rms = D.smoothRms (env, 14);
      const ddt = D.halfWaveDerivative (rms);
      const peak = D.findPeak (ddt);
      const peakFrac = this._readParam ('peakFrac');
      const floorDb  = this._readParam ('floorDb');
      const ddtThresh = peak.value * peakFrac;
      const rmsFloor = D.findPeak (rms).value * D.dbfsToLinear (floorDb);
      const fireIdx = D.firstAboveGated (ddt, ddtThresh, rms, rmsFloor);

      const { ctx, w, h } = fitCanvas (this.canvas, 260);
      clear (ctx, w, h);
      const { lanes, axisY } = makeLanes (w, h, 2);
      timeGrid (ctx, lanes[0], this.totalMs);
      timeGrid (ctx, lanes[1], this.totalMs);
      laneLabel (ctx, lanes[0].x, lanes[0].y - 12, 'RMS envelope (signal + floor gate)');
      laneLabel (ctx, lanes[1].x, lanes[1].y - 12, 'half-wave d/dt (RMS rise rate)');

      drawCurve (ctx, lanes[0], rms, { colour: COLOUR.signal, fill: true,
                                            minVal: 0, maxVal: D.findPeak (rms).value * 1.05 });
      drawHLine (ctx, lanes[0], rmsFloor, {
        colour: COLOUR.thresh, dash: [3, 3],
        minVal: 0, maxVal: D.findPeak (rms).value * 1.05,
        label: 'floor = ' + floorDb.toFixed (0) + ' dB below peak',
      });

      drawCurve (ctx, lanes[1], ddt, { colour: COLOUR.derived,
                                            minVal: 0, maxVal: peak.value * 1.1 });
      drawHLine (ctx, lanes[1], ddtThresh, {
        colour: COLOUR.thresh,
        minVal: 0, maxVal: peak.value * 1.1,
        label: 'threshold = ' + (peakFrac * 100).toFixed (0) + ' % of peak d/dt',
      });
      drawVLine (ctx, lanes[1], peak.index / (ddt.length - 1), {
        colour: COLOUR.textDim, dash: [2, 4], label: 'peak d/dt',
      });

      if (fireIdx >= 0) {
        const f = fireIdx / (ddt.length - 1);
        drawVLine (ctx, lanes[0], f, { colour: COLOUR.fire, label: 'fires' });
        drawVLine (ctx, lanes[1], f, { colour: COLOUR.fire, label: 'fires' });
      }
      drawTimeAxis (ctx, lanes, axisY, this.totalMs, w);
    }
  }

  // 4. Spectral flux (SuperFlux: log-compressed + 3-bin max-filter + peak-fraction).
  class SpectralFluxChart extends DetectorChart {
    render () {
      S.setSeed (0x5f1c0400);
      // Smooth-stepped attack so the SuperFlux peak has a clear rising
      // flank for the rise-factor slider to walk along.
      const env = S.swell ({ rampMs: 120, plateau: 0.9, plateauMs: 500, onsetMs: 175 });
      const spec = S.spectrogramFromEnv (env, { noiseFloor: 0.0 });
      const flux = D.smoothRms (S.superFlux (spec), 6);
      const riseFactor = this._readParam ('riseFactor');
      // Real detector maps the rise factor to a peak fraction (1 - 1/factor)
      // and gates against an adaptive median floor (OnsetDetector.cpp:634-653).
      const frac = D.riseFactorToPeakFraction (riseFactor);
      const peak = D.findPeak (flux);
      const medianFlux = D.median (flux, 1);
      const thresh = Math.max (peak.value * frac, medianFlux * 2);
      const fireIdx = D.firstAbove (flux, thresh);

      const { ctx, w, h } = fitCanvas (this.canvas, 260);
      clear (ctx, w, h);
      const { lanes, axisY } = makeLanes (w, h, 2);
      timeGrid (ctx, lanes[1], this.totalMs);
      laneLabel (ctx, lanes[0].x, lanes[0].y - 12, 'STFT magnitude (schematic)');
      laneLabel (ctx, lanes[1].x, lanes[1].y - 12,
                  'SuperFlux novelty (log-compressed, 3-bin vibrato max-filter)');

      drawSpectrogram (ctx, lanes[0], spec);

      drawCurve (ctx, lanes[1], flux, { colour: COLOUR.derived,
                                             minVal: 0, maxVal: peak.value * 1.1 });
      drawHLine (ctx, lanes[1], thresh, {
        colour: COLOUR.thresh,
        minVal: 0, maxVal: peak.value * 1.1,
        label: 'threshold = ' + (frac * 100).toFixed (0) + ' % of peak flux (factor × ' + riseFactor.toFixed (2) + ')',
      });
      drawVLine (ctx, lanes[1], peak.index / (flux.length - 1), {
        colour: COLOUR.textDim, dash: [2, 4], label: 'peak flux',
      });
      if (fireIdx >= 0) {
        const f = fireIdx / (flux.length - 1);
        drawVLine (ctx, lanes[0], f, { colour: COLOUR.fire });
        drawVLine (ctx, lanes[1], f, { colour: COLOUR.fire, label: 'fires' });
      }
      drawTimeAxis (ctx, lanes, axisY, this.totalMs, w);
    }
  }

  // 5. HFC.  Power weighted by frequency bin index, with peak-fraction
  // picking (works cleanly after digital silence).
  class HfcChart extends DetectorChart {
    render () {
      S.setSeed (0x68fc0500);
      const env = S.percussive ({ attackMs: 90, decayMs: 280, onsetMs: 175 });
      const spec = S.spectrogramFromEnv (env, { harmonics: [1, 2, 4, 8, 14],
                                                    tilt: 0.7, noiseFloor: 0.0 });
      const hfc = S.hfc (spec);
      const riseFactor = this._readParam ('riseFactor');
      // Peak-fraction picking mapped from the rise-factor knob
      // (OnsetDetector.cpp:524-538).
      const frac = D.riseFactorToPeakFraction (riseFactor);
      const peak = D.findPeak (hfc);
      const thresh = peak.value * frac;
      const fireIdx = D.firstAbove (hfc, thresh);

      const { ctx, w, h } = fitCanvas (this.canvas, 260);
      clear (ctx, w, h);
      const { lanes, axisY } = makeLanes (w, h, 2);
      timeGrid (ctx, lanes[1], this.totalMs);
      laneLabel (ctx, lanes[0].x, lanes[0].y - 12, 'STFT (schematic, weighted by frequency)');
      laneLabel (ctx, lanes[1].x, lanes[1].y - 12,
                  'HFC novelty Σ k·|X[k]|² + peak-fraction threshold');

      drawSpectrogram (ctx, lanes[0], spec);

      drawCurve (ctx, lanes[1], hfc, { colour: COLOUR.derived,
                                            minVal: 0, maxVal: peak.value * 1.1 });
      drawHLine (ctx, lanes[1], thresh, {
        colour: COLOUR.thresh,
        minVal: 0, maxVal: peak.value * 1.1,
        label: 'threshold = ' + (frac * 100).toFixed (0) + ' % of peak HFC (factor × ' + riseFactor.toFixed (2) + ')',
      });
      drawVLine (ctx, lanes[1], peak.index / (hfc.length - 1), {
        colour: COLOUR.textDim, dash: [2, 4], label: 'peak HFC',
      });
      if (fireIdx >= 0) {
        const f = fireIdx / (hfc.length - 1);
        drawVLine (ctx, lanes[0], f, { colour: COLOUR.fire });
        drawVLine (ctx, lanes[1], f, { colour: COLOUR.fire, label: 'fires' });
      }
      drawTimeAxis (ctx, lanes, axisY, this.totalMs, w);
    }
  }

  // 6. High-pass RMS derivative.  Zero-phase forward-backward 2nd-order
  // Butterworth HPF (24 dB/oct, zero group delay), then the full
  // RMS-derivative pipeline — including the peak-fraction threshold and
  // the dB-below-peak floor gate.
  class HpRmsChart extends DetectorChart {
    render () {
      // Low-pitched material: slow first-cycle attack on the broadband
      // envelope; the HP version retains only the sharp transient.
      const broadEnv = S.adsr ({ attackMs: 35, decayMs: 280,
                                     sustainLevel: 0, sustainMs: 0,
                                     releaseMs: 0, onsetMs: 200 });
      const cutoff   = this._readParam ('cutoffHz');
      const peakFrac = this._readParam ('peakFrac');
      const floorDb  = this._readParam ('floorDb');
      // Schematic: the zero-phase 24 dB/oct Butterworth HPF strips
      // low-frequency energy without adding group delay; linear
      // shortening illustrates "less first-cycle smearing → faster rise".
      const attackScale = Math.max (0.05, 1 - (cutoff - 50) / 1200);
      const hpEnv = S.adsr ({
        attackMs: Math.max (3, 35 * attackScale),
        decayMs: 230, sustainLevel: 0, sustainMs: 0,
        releaseMs: 0, onsetMs: 200,
      });
      const rms    = D.smoothRms (broadEnv, 14);
      const rmsHp  = D.smoothRms (hpEnv, 14);
      const ddtHp  = D.halfWaveDerivative (rmsHp);
      const peak   = D.findPeak (ddtHp);
      const rmsHpPeak = D.findPeak (rmsHp).value;
      const ddtThresh = peak.value * peakFrac;
      const rmsFloor  = rmsHpPeak * D.dbfsToLinear (floorDb);
      const fireIdx   = D.firstAboveGated (ddtHp, ddtThresh, rmsHp, rmsFloor);

      const { ctx, w, h } = fitCanvas (this.canvas, 260);
      clear (ctx, w, h);
      const { lanes, axisY } = makeLanes (w, h, 2);
      timeGrid (ctx, lanes[0], this.totalMs);
      timeGrid (ctx, lanes[1], this.totalMs);
      laneLabel (ctx, lanes[0].x, lanes[0].y - 12,
                  'broadband RMS vs zero-phase Butterworth HP RMS (cutoff = '
                    + cutoff.toFixed (0) + ' Hz, schematic)');
      laneLabel (ctx, lanes[1].x, lanes[1].y - 12,
                  'HP-RMS d/dt + floor-gated firing');

      const maxRms = Math.max (D.findPeak (rms).value, rmsHpPeak);
      drawCurve (ctx, lanes[0], rms, { colour: COLOUR.signal, fill: true,
                                            minVal: 0, maxVal: maxRms * 1.05 });
      drawCurve (ctx, lanes[0], rmsHp, { colour: COLOUR.derived,
                                              minVal: 0, maxVal: maxRms * 1.05 });
      drawHLine (ctx, lanes[0], rmsFloor, {
        colour: COLOUR.thresh, dash: [3, 3],
        minVal: 0, maxVal: maxRms * 1.05,
        label: 'floor = ' + floorDb.toFixed (0) + ' dB below HP peak',
      });

      drawCurve (ctx, lanes[1], ddtHp, { colour: COLOUR.derived,
                                              minVal: 0, maxVal: peak.value * 1.1 });
      drawHLine (ctx, lanes[1], ddtThresh, {
        colour: COLOUR.thresh, minVal: 0, maxVal: peak.value * 1.1,
        label: 'threshold = ' + (peakFrac * 100).toFixed (0) + ' % of peak d/dt',
      });
      if (fireIdx >= 0) {
        const f = fireIdx / (ddtHp.length - 1);
        drawVLine (ctx, lanes[0], f, { colour: COLOUR.fire, label: 'fires' });
        drawVLine (ctx, lanes[1], f, { colour: COLOUR.fire, label: 'fires' });
      }
      drawTimeAxis (ctx, lanes, axisY, this.totalMs, w);
    }
  }

  // 7. Perceptual Attack Time (Gordon 1987).  Log-compressed loudness
  // L(t) = log(1 + 100·RMS) up to peak RMS, gated by the adaptive floor,
  // returning the time centroid weighted by squared positive loudness
  // slope w(t) = max(0, ΔL)².
  class PerceptualAttackTimeChart extends DetectorChart {
    render () {
      S.setSeed (0x70a70700);
      const env = S.withPreAttackNoise (
        S.swell ({ rampMs: 220, plateau: 0.9, plateauMs: 500, onsetMs: 175 }),
        { startMs: 60, durMs: 115, level: 0.04 });
      const rms = D.smoothRms (env, 12);
      const floorDb = this._readParam ('floorDb');
      const pat = D.perceptualAttackTime (rms, { floorDb, stopFraction: 1.0 });
      const maxLoud = D.findPeak (pat.loudness).value * 1.08;
      const floorLoud = Math.log1p (100 * pat.floorLin);
      const maxW = Math.max (1e-9, D.findPeak (pat.weights).value) * 1.15;

      const { ctx, w, h } = fitCanvas (this.canvas, 260);
      clear (ctx, w, h);
      const { lanes, axisY } = makeLanes (w, h, 2);
      timeGrid (ctx, lanes[0], this.totalMs);
      timeGrid (ctx, lanes[1], this.totalMs);
      laneLabel (ctx, lanes[0].x, lanes[0].y - 12,
                  'compressed loudness L(t) = log(1 + 100·RMS) + floor gate');
      laneLabel (ctx, lanes[1].x, lanes[1].y - 12,
                  'rising-slope weights w(t) = max(0, ΔL)² → weighted centroid');

      drawCurve (ctx, lanes[0], pat.loudness, {
        colour: COLOUR.signal, fill: true, minVal: 0, maxVal: maxLoud,
      });
      drawHLine (ctx, lanes[0], floorLoud, {
        colour: COLOUR.thresh, dash: [3, 3], minVal: 0, maxVal: maxLoud,
        label: 'floor = ' + floorDb.toFixed (0) + ' dB below peak RMS',
      });
      drawVLine (ctx, lanes[0], pat.peakIdx / (rms.length - 1), {
        colour: COLOUR.textDim, dash: [2, 4], label: 'peak RMS',
      });

      drawCurve (ctx, lanes[1], pat.weights, {
        colour: COLOUR.derived, fill: true, minVal: 0, maxVal: maxW,
      });
      if (pat.centroidIdx >= 0) {
        const f = pat.centroidIdx / (rms.length - 1);
        drawVLine (ctx, lanes[0], f, { colour: COLOUR.fire, label: 'PAT centroid' });
        drawVLine (ctx, lanes[1], f, { colour: COLOUR.fire, label: 'PAT centroid' });
      }
      drawTimeAxis (ctx, lanes, axisY, this.totalMs, w);
    }
  }

  // ── SUSTAIN DETECTORS ────────────────────────────────────────────────

  // 1. Percent of sustain.
  class PercentSustainChart extends DetectorChart {
    render () {
      const env = S.swell ({ rampMs: 700, plateau: 0.75, plateauMs: 350, onsetMs: 100 });
      const rms = D.smoothRms (env, 12);
      const sustainLevel = 0.75;
      const percent = this._readParam ('percent');
      const target = sustainLevel * percent;
      const fireIdx = D.firstAbove (rms, target);

      const { ctx, w, h } = fitCanvas (this.canvas, 200);
      clear (ctx, w, h);
      const { lanes, axisY } = makeLanes (w, h, 1);
      const lane = lanes[0];
      timeGrid (ctx, lane, this.totalMs);
      laneLabel (ctx, lane.x, lane.y - 12,
                  'RMS envelope (swell with plateau = sustain level)');

      drawCurve (ctx, lane, rms, { colour: COLOUR.signal, fill: true,
                                        minVal: 0, maxVal: 1 });
      drawHLine (ctx, lane, sustainLevel, {
        colour: COLOUR.textDim, dash: [3, 3],
        minVal: 0, maxVal: 1, label: 'sustain level',
      });
      drawHLine (ctx, lane, target, {
        colour: COLOUR.thresh, minVal: 0, maxVal: 1,
        label: (percent * 100).toFixed (0) + ' % of sustain',
      });
      if (fireIdx >= 0)
        drawVLine (ctx, lane, fireIdx / (rms.length - 1), {
          colour: COLOUR.fire, label: 'fires here',
        });
      drawTimeAxis (ctx, lanes, axisY, this.totalMs, w);
    }
  }

  // 2. Sustain RMS d/dt peak.  Same recipe as Short RMS Derivative but on
  // a swell with a ~25 ms symmetric moving-average smoother applied before
  // d/dt to eliminate low-frequency period ripple and bow-scrape jitter.
  class SustainRmsDerivativeChart extends DetectorChart {
    render () {
      const env = S.swell ({ rampMs: 700, plateau: 0.75, plateauMs: 350, onsetMs: 100 });
      const rawRms = D.smoothRms (env, 12);
      const rms = D.smoothMovingAverage (rawRms, 12);
      const ddt = D.halfWaveDerivative (rms);
      const peak = D.findPeak (ddt);
      const peakFrac = this._readParam ('peakFrac');
      const floorDb  = this._readParam ('floorDb');
      const ddtThresh = peak.value * peakFrac;
      const rmsPeak  = D.findPeak (rms).value;
      const rmsFloor = rmsPeak * D.dbfsToLinear (floorDb);
      const fireIdx = D.firstAboveGated (ddt, ddtThresh, rms, rmsFloor);

      const { ctx, w, h } = fitCanvas (this.canvas, 260);
      clear (ctx, w, h);
      const { lanes, axisY } = makeLanes (w, h, 2);
      timeGrid (ctx, lanes[0], this.totalMs);
      timeGrid (ctx, lanes[1], this.totalMs);
      laneLabel (ctx, lanes[0].x, lanes[0].y - 12,
                  'RMS envelope (smoothed ~25 ms) + floor gate');
      laneLabel (ctx, lanes[1].x, lanes[1].y - 12,
                  'half-wave d/dt — peak sits mid-ramp');

      drawCurve (ctx, lanes[0], rms, { colour: COLOUR.signal, fill: true,
                                            minVal: 0, maxVal: 1 });
      drawHLine (ctx, lanes[0], rmsFloor, {
        colour: COLOUR.thresh, dash: [3, 3], minVal: 0, maxVal: 1,
        label: 'floor = ' + floorDb.toFixed (0) + ' dB below peak',
      });

      drawCurve (ctx, lanes[1], ddt, { colour: COLOUR.derived,
                                            minVal: 0, maxVal: peak.value * 1.1 });
      drawHLine (ctx, lanes[1], ddtThresh, {
        colour: COLOUR.thresh, minVal: 0, maxVal: peak.value * 1.1,
        label: 'threshold = ' + (peakFrac * 100).toFixed (0) + ' % of peak d/dt',
      });
      drawVLine (ctx, lanes[1], peak.index / (ddt.length - 1), {
        colour: COLOUR.textDim, dash: [2, 4], label: 'peak d/dt',
      });
      if (fireIdx >= 0) {
        const f = fireIdx / (ddt.length - 1);
        drawVLine (ctx, lanes[0], f, { colour: COLOUR.fire, label: 'fires' });
        drawVLine (ctx, lanes[1], f, { colour: COLOUR.fire, label: 'fires' });
      }
      drawTimeAxis (ctx, lanes, axisY, this.totalMs, w);
    }
  }

  // 3. Sustain pitch arrival.  Pitch trace converges to a target band;
  // detector fires when the pitch stays inside the band for the
  // sustain window.
  class SustainPitchArrivalChart extends DetectorChart {
    render () {
      const note = 60;
      const cents = S.pitchSustain ({ note, onsetMs: 200, settleMs: 110,
                                          overshootCents: 90 });
      // Inject a brief excursion above the band so the sustain slider
      // visibly delays firing — without it the pitch enters the band
      // once and stays there forever, so the hold time is always
      // satisfied at the first arrival.  Two dips at ±80 ¢ at fixed
      // times after the overshoot settles: with a short hold the
      // detector fires on the first stable segment; longer holds force
      // it to wait until after each dip resets the count.
      const dip = (startMs, durMs, off) => {
        const s = Math.round (startMs / S.HOP);
        const e = Math.min (cents.length, s + Math.round (durMs / S.HOP));
        const target = note * 100;
        for (let i = s; i < e; ++i)
          if (! Number.isNaN (cents[i])) cents[i] = target + off;
      };
      // First arrival lands around t ≈ 228 ms (overshoot drops below
      // the default ±50 ¢ band).  Two dips that create three stable
      // segments of growing length, so the slider visibly jumps the
      // firing point between three positions:
      //   0–22 ms hold  →  fires at first arrival (228 ms)
      //   25–72 ms hold →  fires at the start of segment 2 (268 ms)
      //   75–500 ms hold→  fires at the start of segment 3 (358 ms)
      dip (250, 18, +80);
      dip (340, 18, -80);
      const tol       = this._readParam ('tolCents');
      const sustainMs = this._readParam ('sustainMs');
      const sustainSamples = Math.round (sustainMs / S.HOP);
      const target = note * 100;
      const fireIdx = D.firstSustainedInBand (cents, target, tol, sustainSamples);

      const { ctx, w, h } = fitCanvas (this.canvas, 220);
      clear (ctx, w, h);
      const { lanes, axisY } = makeLanes (w, h, 1);
      const lane = lanes[0];
      timeGrid (ctx, lane, this.totalMs);
      laneLabel (ctx, lane.x, lane.y - 12,
                  'pitch (cents) — firing marker reports the START of the stable hold');

      const minV = target - 200, maxV = target + 200;
      drawBand (ctx, lane, target - tol, target + tol,
                  { colour: COLOUR.band2, minVal: minV, maxVal: maxV });
      drawHLine (ctx, lane, target,
                  { colour: COLOUR.textDim, dash: [3, 5],
                    minVal: minV, maxVal: maxV, label: 'target = note' });
      drawCurve (ctx, lane, cents, { colour: COLOUR.signal,
                                          minVal: minV, maxVal: maxV });
      if (fireIdx >= 0) {
        // Shade the confirmation window — the detector REPORTS the
        // leftmost marker as the onset, but it only commits after it
        // has watched the pitch stay in the band through the shaded
        // window.  Widening the slider widens this shaded region.
        const N = cents.length;
        const xLo = lane.x + (fireIdx / (N - 1)) * lane.w;
        const xHi = lane.x +
            (Math.min (N - 1, fireIdx + sustainSamples) / (N - 1)) * lane.w;
        ctx.fillStyle = 'rgba(255, 92, 128, 0.10)';
        ctx.fillRect (xLo, lane.y, xHi - xLo, lane.h);
        drawVLine (ctx, lane, fireIdx / (N - 1), {
          colour: COLOUR.fire,
          label: 'reports onset here',
        });
        if (sustainSamples > 0)
          drawVLine (ctx, lane, Math.min (N - 1, fireIdx + sustainSamples) / (N - 1), {
            colour: COLOUR.fire, dash: [3, 3],
            label: 'committed after ' + sustainMs.toFixed (0) + ' ms hold',
          });
      }
      drawTimeAxis (ctx, lanes, axisY, this.totalMs, w);
    }
  }

  // 4. Sustain spectral flux peak.
  class SustainSpectralFluxPeakChart extends DetectorChart {
    render () {
      S.setSeed (0x73b50800);
      const env = S.swell ({ rampMs: 600, plateau: 0.75, plateauMs: 400, onsetMs: 100 });
      // Spectrogram: only the fundamental tracks the swell from the
      // start.  Harmonics 2–5 fade in smoothly over a 200 ms window
      // centred at t ≈ 500 ms — the canonical "tonal swell whose
      // timbre evolves part-way through" case (sample crossfades,
      // organ stops opening up, etc.).  That moment of harmonic
      // appearance creates a clear, single peak in the flux curve
      // that the detector locks onto.  noiseFloor = 0 so the curve
      // reflects the real harmonic dynamics, not per-bin jitter.
      const spec = S.spectrogramFromEnv (env, { harmonics: [1], tilt: 0.6,
                                                    noiseFloor: 0.0 });
      const fundBin = 6;
      const tFadeStart = 400, tFadeEnd = 600;
      for (let i = 0; i < spec.frames; ++i) {
        let scale = 0;
        if      (i >= tFadeEnd) scale = 1;
        else if (i >  tFadeStart) {
          const k = (i - tFadeStart) / (tFadeEnd - tFadeStart);
          scale = k * k * (3 - 2 * k);   // smoothstep
        }
        if (scale <= 0) continue;
        for (const harm of [2, 3, 5]) {
          const idx = fundBin * harm;
          if (idx >= spec.bins) continue;
          const e = env[i] * Math.pow (0.6, harm - 1) * scale;
          spec.matrix[i * spec.bins + idx] += e;
          if (idx - 1 >= 0)            spec.matrix[i * spec.bins + idx - 1] += e * 0.4;
          if (idx + 1 < spec.bins)     spec.matrix[i * spec.bins + idx + 1] += e * 0.4;
        }
      }
      // Light smoothing so the eye reads a curve rather than a
      // sawtooth — SuperFlux applies log compression + 3-bin max-filter
      // vibrato suppression before peak-fraction picking.
      const flux = D.smoothRms (S.superFlux (spec), 8);
      const peak = D.findPeak (flux);
      const peakFrac = this._readParam ('peakFrac');
      const thresh   = peak.value * peakFrac;
      const fireIdx  = D.firstAbove (flux, thresh);

      const { ctx, w, h: hh } = fitCanvas (this.canvas, 260);
      clear (ctx, w, hh);
      const { lanes, axisY } = makeLanes (w, hh, 2);
      timeGrid (ctx, lanes[1], this.totalMs);
      laneLabel (ctx, lanes[0].x, lanes[0].y - 12,
                  'STFT (schematic) — fundamental from t=100 ms; harmonics 2–5 fade in around t=500 ms');
      laneLabel (ctx, lanes[1].x, lanes[1].y - 12,
                  'SuperFlux novelty (log-compressed, 3-bin vibrato max-filter)');

      drawSpectrogram (ctx, lanes[0], spec);

      drawCurve (ctx, lanes[1], flux, { colour: COLOUR.derived,
                                             minVal: 0, maxVal: peak.value * 1.1 });
      drawHLine (ctx, lanes[1], thresh, {
        colour: COLOUR.thresh, minVal: 0, maxVal: peak.value * 1.1,
        label: 'threshold = ' + (peakFrac * 100).toFixed (0) + ' % of peak flux',
      });
      // Reference line at the peak frame so "fraction of peak"
      // has something visible to anchor on.
      drawVLine (ctx, lanes[1], peak.index / (flux.length - 1), {
        colour: COLOUR.textDim, dash: [2, 4], label: 'peak flux',
      });
      if (fireIdx >= 0) {
        const f = fireIdx / (flux.length - 1);
        drawVLine (ctx, lanes[0], f, { colour: COLOUR.fire });
        drawVLine (ctx, lanes[1], f, { colour: COLOUR.fire, label: 'fires' });
      }
      drawTimeAxis (ctx, lanes, axisY, this.totalMs, w);
    }
  }

  // 5. Sustain Perceptual Attack Time (Gordon 1987).  ~25 ms smoothed RMS
  // compressed to log loudness L(t) = log(1 + 100·RMS), attack region
  // bounded at 90 % of peak RMS, gated by the adaptive floor, returning
  // the squared-rising-slope centroid.
  class SustainPerceptualAttackTimeChart extends DetectorChart {
    render () {
      const env = S.swell ({ rampMs: 700, plateau: 0.75, plateauMs: 350, onsetMs: 100 });
      const rawRms = D.smoothRms (env, 12);
      const rms = D.smoothMovingAverage (rawRms, 12);
      const floorDb = this._readParam ('floorDb');
      const pat = D.perceptualAttackTime (rms, { floorDb, stopFraction: 0.90 });
      const maxLoud = D.findPeak (pat.loudness).value * 1.08;
      const floorLoud = Math.log1p (100 * pat.floorLin);
      const maxW = Math.max (1e-9, D.findPeak (pat.weights).value) * 1.15;

      const { ctx, w, h } = fitCanvas (this.canvas, 260);
      clear (ctx, w, h);
      const { lanes, axisY } = makeLanes (w, h, 2);
      timeGrid (ctx, lanes[0], this.totalMs);
      timeGrid (ctx, lanes[1], this.totalMs);
      laneLabel (ctx, lanes[0].x, lanes[0].y - 12,
                  'smoothed log-loudness L(t) = log(1 + 100·RMS) + floor gate');
      laneLabel (ctx, lanes[1].x, lanes[1].y - 12,
                  'rising-slope weights w(t) = max(0, ΔL)² up to 90 % peak');

      drawCurve (ctx, lanes[0], pat.loudness, {
        colour: COLOUR.signal, fill: true, minVal: 0, maxVal: maxLoud,
      });
      drawHLine (ctx, lanes[0], floorLoud, {
        colour: COLOUR.thresh, dash: [3, 3], minVal: 0, maxVal: maxLoud,
        label: 'floor = ' + floorDb.toFixed (0) + ' dB below peak RMS',
      });
      drawVLine (ctx, lanes[0], pat.attackEndIdx / (rms.length - 1), {
        colour: COLOUR.textDim, dash: [2, 4], label: '90 % peak',
      });

      drawCurve (ctx, lanes[1], pat.weights, {
        colour: COLOUR.derived, fill: true, minVal: 0, maxVal: maxW,
      });
      if (pat.centroidIdx >= 0) {
        const f = pat.centroidIdx / (rms.length - 1);
        drawVLine (ctx, lanes[0], f, { colour: COLOUR.fire, label: 'PAT centroid' });
        drawVLine (ctx, lanes[1], f, { colour: COLOUR.fire, label: 'PAT centroid' });
      }
      drawTimeAxis (ctx, lanes, axisY, this.totalMs, w);
    }
  }

  // ── LEGATO DETECTORS ─────────────────────────────────────────────────

  function legatoCentsRange (note1, note2) {
    const lo = Math.min (note1, note2) * 100 - 200;
    const hi = Math.max (note1, note2) * 100 + 200;
    return { minV: lo, maxV: hi };
  }

  // 1. Pitch arrival.
  class LegatoPitchArrivalChart extends DetectorChart {
    render () {
      const note1 = 60, note2 = 64;
      const cents = S.pitchSlur ({ note1, note2 });
      // The slur's natural overshoot already pulls the pitch out of
      // the band briefly right after the slide ends; inject one extra
      // dip ~60 ms later so the sustain slider has three firing
      // positions to walk between (first arrival → after-overshoot →
      // after-injected-dip) instead of just two.
      const target = note2 * 100;
      const injectDip = (startMs, durMs, off) => {
        const s = Math.round (startMs / S.HOP);
        const e = Math.min (cents.length, s + Math.round (durMs / S.HOP));
        for (let i = s; i < e; ++i)
          if (! Number.isNaN (cents[i])) cents[i] = target + off;
      };
      injectDip (500, 18, -40);
      const tol       = this._readParam ('tolCents');
      const sustainMs = this._readParam ('sustainMs');
      const sustainSamples = Math.round (sustainMs / S.HOP);
      const fireIdx = D.firstSustainedInBand (cents, target, tol, sustainSamples);

      const { ctx, w, h } = fitCanvas (this.canvas, 220);
      clear (ctx, w, h);
      const { lanes, axisY } = makeLanes (w, h, 1);
      const lane = lanes[0];
      timeGrid (ctx, lane, this.totalMs);
      laneLabel (ctx, lane.x, lane.y - 12, 'pitch (cents) — slur n1 → n2');

      const { minV, maxV } = legatoCentsRange (note1, note2);
      drawBand (ctx, lane, target - tol, target + tol,
                  { colour: COLOUR.band2, minVal: minV, maxVal: maxV });
      drawHLine (ctx, lane, target,
                  { colour: COLOUR.textDim, dash: [3, 5],
                    minVal: minV, maxVal: maxV, label: 'note 2' });
      drawHLine (ctx, lane, note1 * 100,
                  { colour: COLOUR.textDim, dash: [3, 5],
                    minVal: minV, maxVal: maxV, label: 'note 1' });
      drawCurve (ctx, lane, cents, { colour: COLOUR.signal,
                                          minVal: minV, maxVal: maxV });
      if (fireIdx >= 0) {
        // Same convention as the sustain chart: the detector REPORTS
        // the leftmost marker (the start of the stable hold) as the
        // onset, only after watching the pitch stay in the band
        // through the shaded confirmation window.  Widening the
        // sustain slider widens the shaded region.
        const N = cents.length;
        const xLo = lane.x + (fireIdx / (N - 1)) * lane.w;
        const xHi = lane.x +
            (Math.min (N - 1, fireIdx + sustainSamples) / (N - 1)) * lane.w;
        ctx.fillStyle = 'rgba(255, 92, 128, 0.10)';
        ctx.fillRect (xLo, lane.y, xHi - xLo, lane.h);
        drawVLine (ctx, lane, fireIdx / (N - 1), {
          colour: COLOUR.fire,
          label: 'reports onset here',
        });
        if (sustainSamples > 0)
          drawVLine (ctx, lane, Math.min (N - 1, fireIdx + sustainSamples) / (N - 1), {
            colour: COLOUR.fire, dash: [3, 3],
            label: 'committed after ' + sustainMs.toFixed (0) + ' ms hold',
          });
      }
      drawTimeAxis (ctx, lanes, axisY, this.totalMs, w);
    }
  }

  // 2. Pitch departure.
  class LegatoPitchDepartureChart extends DetectorChart {
    render () {
      const note1 = 60, note2 = 64;
      const cents = S.pitchSlur ({ note1, note2 });
      const tol = this._readParam ('tolCents');
      const fireIdx = D.firstDepartureFromBand (cents, note1 * 100, tol, 50);

      const { ctx, w, h } = fitCanvas (this.canvas, 220);
      clear (ctx, w, h);
      const { lanes, axisY } = makeLanes (w, h, 1);
      const lane = lanes[0];
      timeGrid (ctx, lane, this.totalMs);
      laneLabel (ctx, lane.x, lane.y - 12, 'pitch — fires the first frame leaving note 1\'s band');

      const { minV, maxV } = legatoCentsRange (note1, note2);
      drawBand (ctx, lane, note1 * 100 - tol, note1 * 100 + tol,
                  { colour: COLOUR.band, minVal: minV, maxVal: maxV });
      drawHLine (ctx, lane, note1 * 100,
                  { colour: COLOUR.textDim, dash: [3, 5],
                    minVal: minV, maxVal: maxV, label: 'note 1' });
      drawHLine (ctx, lane, note2 * 100,
                  { colour: COLOUR.textDim, dash: [3, 5],
                    minVal: minV, maxVal: maxV, label: 'note 2' });
      drawCurve (ctx, lane, cents, { colour: COLOUR.signal,
                                          minVal: minV, maxVal: maxV });
      if (fireIdx >= 0)
        drawVLine (ctx, lane, fireIdx / (cents.length - 1), {
          colour: COLOUR.fire,
          label: 'fires (leaves ±' + tol.toFixed (0) + ' ¢ of n1)',
        });
      drawTimeAxis (ctx, lanes, axisY, this.totalMs, w);
    }
  }

  // 3. Midpoint crossing (no slider — geometric).
  class LegatoMidpointChart extends DetectorChart {
    render () {
      const note1 = 60, note2 = 64;
      const cents = S.pitchSlur ({ note1, note2 });
      const fireIdx = D.firstMidpointCrossing (cents, note1 * 100, note2 * 100);

      const { ctx, w, h } = fitCanvas (this.canvas, 220);
      clear (ctx, w, h);
      const { lanes, axisY } = makeLanes (w, h, 1);
      const lane = lanes[0];
      timeGrid (ctx, lane, this.totalMs);
      laneLabel (ctx, lane.x, lane.y - 12,
                  'pitch — fires the first frame on note 2\'s side of the midpoint');

      const { minV, maxV } = legatoCentsRange (note1, note2);
      const mid = (note1 + note2) / 2 * 100;
      drawHLine (ctx, lane, mid,
                  { colour: COLOUR.thresh, dash: [4, 4],
                    minVal: minV, maxVal: maxV, label: 'midpoint' });
      drawHLine (ctx, lane, note1 * 100,
                  { colour: COLOUR.textDim, dash: [3, 5],
                    minVal: minV, maxVal: maxV, label: 'note 1' });
      drawHLine (ctx, lane, note2 * 100,
                  { colour: COLOUR.textDim, dash: [3, 5],
                    minVal: minV, maxVal: maxV, label: 'note 2' });
      drawCurve (ctx, lane, cents, { colour: COLOUR.signal,
                                          minVal: minV, maxVal: maxV });
      if (fireIdx >= 0)
        drawVLine (ctx, lane, fireIdx / (cents.length - 1), {
          colour: COLOUR.fire, label: 'fires here',
        });
      drawTimeAxis (ctx, lanes, axisY, this.totalMs, w);
    }
  }

  // 4. Pitch slope peak.
  class LegatoPitchSlopePeakChart extends DetectorChart {
    render () {
      const note1 = 60, note2 = 64;
      const cents = S.pitchSlur ({ note1, note2 });
      const slope = D.pitchSlope (cents, S.HOP);
      const peak = D.findPeak (slope);
      const peakFrac = this._readParam ('peakFrac');
      const thresh = peak.value * peakFrac;
      const fireIdx = D.firstAbove (slope, thresh);

      const { ctx, w, h } = fitCanvas (this.canvas, 260);
      clear (ctx, w, h);
      const { lanes, axisY } = makeLanes (w, h, 2);
      timeGrid (ctx, lanes[0], this.totalMs);
      timeGrid (ctx, lanes[1], this.totalMs);
      laneLabel (ctx, lanes[0].x, lanes[0].y - 12, 'pitch (cents)');
      laneLabel (ctx, lanes[1].x, lanes[1].y - 12,
                  '|Δcents / Δt| — slide velocity');

      const { minV, maxV } = legatoCentsRange (note1, note2);
      drawHLine (ctx, lanes[0], note1 * 100,
                  { colour: COLOUR.textDim, dash: [3, 5],
                    minVal: minV, maxVal: maxV, label: 'note 1' });
      drawHLine (ctx, lanes[0], note2 * 100,
                  { colour: COLOUR.textDim, dash: [3, 5],
                    minVal: minV, maxVal: maxV, label: 'note 2' });
      drawCurve (ctx, lanes[0], cents, { colour: COLOUR.signal,
                                              minVal: minV, maxVal: maxV });

      drawCurve (ctx, lanes[1], slope, { colour: COLOUR.derived,
                                              minVal: 0, maxVal: peak.value * 1.1 });
      drawHLine (ctx, lanes[1], thresh, {
        colour: COLOUR.thresh, minVal: 0, maxVal: peak.value * 1.1,
        label: 'threshold = ' + (peakFrac * 100).toFixed (0) + ' % of peak slope',
      });
      drawVLine (ctx, lanes[1], peak.index / (slope.length - 1), {
        colour: COLOUR.textDim, dash: [2, 4], label: 'peak slope',
      });
      if (fireIdx >= 0) {
        const f = fireIdx / (slope.length - 1);
        drawVLine (ctx, lanes[0], f, { colour: COLOUR.fire, label: 'fires' });
        drawVLine (ctx, lanes[1], f, { colour: COLOUR.fire, label: 'fires' });
      }
      drawTimeAxis (ctx, lanes, axisY, this.totalMs, w);
    }
  }

  // 5. Targeted spectral flux (SuperFlux on non-shared note-2 harmonic
  // bands, with pre-transition template subtraction for octaves).
  class LegatoTargetedFluxChart extends DetectorChart {
    render () {
      S.setSeed (0x7e1c0e00);
      // Hand-built schematic spectrogram that tells the legato-
      // crossfade story the detector is designed for: a sample-library
      // patch swaps from note 1's recording to note 2's recording with
      // no actual pitch slide between them.  Note 1's harmonics sit at
      // bins {5, 10, 15, 20, 25} and fade out across t = 350–500 ms.
      // Note 2's harmonics sit at bins {7, 14, 21, 28, 35} and fade
      // in across the same window.  The targeted detector accumulates
      // log-compressed SuperFlux ONLY inside note 2's non-shared
      // harmonic bands (excluding any shared with note 1), with a
      // 3-bin frequency max-filter to suppress vibrato.
      const totalFrames = Math.round (S.SECS * 1000 / S.HOP);
      const bins = 48;
      const matrix = new Float32Array (totalFrames * bins);
      const fundBin1 = 5, fundBin2 = 7;
      const harmonics = [1, 2, 3, 4, 5];
      const tilt = 0.65;
      const xfadeStart = 350, xfadeEnd = 500;
      const smoothstep = (k) => k * k * (3 - 2 * k);
      for (let i = 0; i < totalFrames; ++i) {
        let env1 = 1, env2 = 0;
        if (i >= xfadeEnd) { env1 = 0; env2 = 1; }
        else if (i > xfadeStart) {
          const k = (i - xfadeStart) / (xfadeEnd - xfadeStart);
          env2 = smoothstep (k);
          env1 = 1 - env2;
        }
        const setHarmonics = (e, fb) => {
          if (e <= 0) return;
          for (const harm of harmonics) {
            const idx = fb * harm;
            if (idx >= bins) break;
            const w = e * Math.pow (tilt, harm - 1) * 0.6;
            matrix[i * bins + idx] += w;
            if (idx - 1 >= 0)        matrix[i * bins + idx - 1] += w * 0.4;
            if (idx + 1 < bins)      matrix[i * bins + idx + 1] += w * 0.4;
          }
        };
        setHarmonics (env1, fundBin1);
        setHarmonics (env2, fundBin2);
      }
      const spec = { matrix, bins, frames: totalFrames };

      // Collect note-2 harmonic bins excluding any shared with note 1.
      const note1Harmonics = new Set ();
      for (let h = 1; h <= harmonics.length * 2; ++h)
        if (fundBin1 * h < bins) note1Harmonics.add (fundBin1 * h);
      const bandwidthBins = 1;
      const targetBins = new Set ();
      const activeHarmonics = [];
      for (const harm of harmonics) {
        const idx = fundBin2 * harm;
        if (idx >= bins) break;
        if (note1Harmonics.has (idx)) continue;
        activeHarmonics.push (harm);
        for (let o = -bandwidthBins; o <= bandwidthBins; ++o) {
          const b = idx + o;
          if (b >= 0 && b < bins) targetBins.add (b);
        }
      }
      // Log-compressed SuperFlux with 3-bin max-filter on previous frame.
      const logMag = new Float32Array (totalFrames * bins);
      for (let i = 0; i < logMag.length; ++i)
        logMag[i] = Math.log1p (100 * Math.max (0, matrix[i]));
      const fluxRaw = new Float32Array (totalFrames);
      for (let i = 1; i < totalFrames; ++i) {
        let s = 0;
        const curOff  = i * bins;
        const prevOff = (i - 1) * bins;
        for (const b of targetBins) {
          let prevMax = logMag[prevOff + b];
          if (b > 0)        prevMax = Math.max (prevMax, logMag[prevOff + b - 1]);
          if (b + 1 < bins) prevMax = Math.max (prevMax, logMag[prevOff + b + 1]);
          const d = logMag[curOff + b] - prevMax;
          if (d > 0) s += d;
        }
        fluxRaw[i] = s;
      }
      // Light smoothing so the curve reads cleanly.
      const flux = D.smoothRms (fluxRaw, 8);
      const peak = D.findPeak (flux);
      const peakFrac = this._readParam ('peakFrac');
      const thresh   = peak.value * peakFrac;
      const fireIdx  = D.firstAbove (flux, thresh);

      const { ctx, w, h: hh } = fitCanvas (this.canvas, 260);
      clear (ctx, w, hh);
      const { lanes, axisY } = makeLanes (w, hh, 2);
      timeGrid (ctx, lanes[1], this.totalMs);
      laneLabel (ctx, lanes[0].x, lanes[0].y - 12,
                  'STFT — note 1 fades out, note 2 fades in (non-shared note-2 bands shaded)');
      laneLabel (ctx, lanes[1].x, lanes[1].y - 12,
                  'targeted SuperFlux (log-compressed, vibrato max-filtered)');

      drawSpectrogram (ctx, lanes[0], spec);

      // Overlay the shaded bands at note 2's non-shared harmonic indices.
      const lane = lanes[0];
      ctx.fillStyle = 'rgba(255, 92, 128, 0.16)';
      for (const harm of activeHarmonics) {
        const idx = fundBin2 * harm;
        if (idx >= bins) break;
        const yTop = lane.y + lane.h - ((idx + 1.6) / bins) * lane.h;
        const yBot = lane.y + lane.h - ((idx - 0.6) / bins) * lane.h;
        ctx.fillRect (lane.x, yTop, lane.w, yBot - yTop);
      }

      drawCurve (ctx, lanes[1], flux, { colour: COLOUR.derived,
                                             minVal: 0, maxVal: peak.value * 1.1 });
      drawHLine (ctx, lanes[1], thresh, {
        colour: COLOUR.thresh, minVal: 0, maxVal: peak.value * 1.1,
        label: 'threshold = ' + (peakFrac * 100).toFixed (0) + ' % of peak flux',
      });
      // Mark the peak frame so the threshold has a visible anchor.
      drawVLine (ctx, lanes[1], peak.index / (flux.length - 1), {
        colour: COLOUR.textDim, dash: [2, 4], label: 'peak flux',
      });
      if (fireIdx >= 0) {
        const f = fireIdx / (flux.length - 1);
        drawVLine (ctx, lanes[0], f, { colour: COLOUR.fire });
        drawVLine (ctx, lanes[1], f, { colour: COLOUR.fire, label: 'fires' });
      }
      drawTimeAxis (ctx, lanes, axisY, this.totalMs, w);
    }
  }

  // 6. Harmonic energy balance.  Computes R(t) = E2 / (E1 + E2) across
  // note 1's and note 2's non-shared harmonic bands (with template
  // subtraction fallback for octaves), smoothed with a 3-frame moving
  // average, firing when R(t) crosses `balanceThreshold`.
  class LegatoHarmonicBalanceChart extends DetectorChart {
    render () {
      S.setSeed (0x7b4a0600);
      const totalFrames = Math.round (S.SECS * 1000 / S.HOP);
      const bins = 48;
      const matrix = new Float32Array (totalFrames * bins);
      const fundBin1 = 5, fundBin2 = 7;
      const harmonics = [1, 2, 3, 4, 5];
      const tilt = 0.65;
      const xfadeStart = 350, xfadeEnd = 550;
      const smoothstep = (k) => k * k * (3 - 2 * k);
      for (let i = 0; i < totalFrames; ++i) {
        let env1 = 1, env2 = 0;
        if (i >= xfadeEnd) { env1 = 0; env2 = 1; }
        else if (i > xfadeStart) {
          const k = (i - xfadeStart) / (xfadeEnd - xfadeStart);
          env2 = smoothstep (k);
          env1 = 1 - env2;
        }
        const setHarmonics = (e, fb) => {
          if (e <= 0) return;
          for (const harm of harmonics) {
            const idx = fb * harm;
            if (idx >= bins) break;
            const w = e * Math.pow (tilt, harm - 1) * 0.6;
            matrix[i * bins + idx] += w;
            if (idx - 1 >= 0)        matrix[i * bins + idx - 1] += w * 0.4;
            if (idx + 1 < bins)      matrix[i * bins + idx + 1] += w * 0.4;
          }
        };
        setHarmonics (env1, fundBin1);
        setHarmonics (env2, fundBin2);
      }
      const spec = { matrix, bins, frames: totalFrames };

      const collectNonShared = (fbSelf, fbOther) => {
        const otherSet = new Set ();
        for (let h = 1; h <= harmonics.length * 2; ++h)
          if (fbOther * h < bins) otherSet.add (fbOther * h);
        const binSet = new Set ();
        const active = [];
        for (const harm of harmonics) {
          const idx = fbSelf * harm;
          if (idx >= bins) break;
          if (otherSet.has (idx)) continue;
          active.push (harm);
          for (let o = -1; o <= 1; ++o) {
            const b = idx + o;
            if (b >= 0 && b < bins) binSet.add (b);
          }
        }
        return { bins: binSet, active };
      };
      const n1 = collectNonShared (fundBin1, fundBin2);
      const n2 = collectNonShared (fundBin2, fundBin1);

      const ratioRaw = new Float32Array (totalFrames);
      for (let i = 0; i < totalFrames; ++i) {
        const off = i * bins;
        let e1 = 0, e2 = 0;
        for (const b of n1.bins) { const m = matrix[off + b]; e1 += m * m; }
        for (const b of n2.bins) { const m = matrix[off + b]; e2 += m * m; }
        const denom = e1 + e2;
        ratioRaw[i] = denom > 1e-12 ? e2 / denom : 0;
      }
      const ratio = D.smoothMovingAverage (ratioRaw, 2);
      const thresh = this._readParam ('balanceThreshold');
      const fireIdx = D.firstAbove (ratio, thresh);

      const { ctx, w, h: hh } = fitCanvas (this.canvas, 260);
      clear (ctx, w, hh);
      const { lanes, axisY } = makeLanes (w, hh, 2);
      timeGrid (ctx, lanes[1], this.totalMs);
      laneLabel (ctx, lanes[0].x, lanes[0].y - 12,
                  'STFT — non-shared harmonic bands: note 1 (blue) vs note 2 (green)');
      laneLabel (ctx, lanes[1].x, lanes[1].y - 12,
                  'harmonic energy balance R(t) = E2 / (E1 + E2)');

      drawSpectrogram (ctx, lanes[0], spec);

      const lane = lanes[0];
      ctx.fillStyle = 'rgba(92, 182, 255, 0.14)';
      for (const harm of n1.active) {
        const idx = fundBin1 * harm;
        const yTop = lane.y + lane.h - ((idx + 1.6) / bins) * lane.h;
        const yBot = lane.y + lane.h - ((idx - 0.6) / bins) * lane.h;
        ctx.fillRect (lane.x, yTop, lane.w, yBot - yTop);
      }
      ctx.fillStyle = 'rgba(125, 220, 141, 0.16)';
      for (const harm of n2.active) {
        const idx = fundBin2 * harm;
        const yTop = lane.y + lane.h - ((idx + 1.6) / bins) * lane.h;
        const yBot = lane.y + lane.h - ((idx - 0.6) / bins) * lane.h;
        ctx.fillRect (lane.x, yTop, lane.w, yBot - yTop);
      }

      drawCurve (ctx, lanes[1], ratio, { colour: COLOUR.derived, fill: true,
                                             minVal: 0, maxVal: 1.05 });
      drawHLine (ctx, lanes[1], thresh, {
        colour: COLOUR.thresh, minVal: 0, maxVal: 1.05,
        label: 'threshold = ' + (thresh * 100).toFixed (0) + ' % note-2 energy',
      });
      if (fireIdx >= 0) {
        const f = fireIdx / (ratio.length - 1);
        drawVLine (ctx, lanes[0], f, { colour: COLOUR.fire });
        drawVLine (ctx, lanes[1], f, { colour: COLOUR.fire, label: 'fires' });
      }
      drawTimeAxis (ctx, lanes, axisY, this.totalMs, w);
    }
  }

  // ── Registry ─────────────────────────────────────────────────────────

  root.DetectorCharts = {
    AbsoluteThresholdChart, PeakRelativeChart, RmsDerivativeChart,
    SpectralFluxChart, HfcChart, HpRmsChart, PerceptualAttackTimeChart,

    PercentSustainChart, SustainRmsDerivativeChart,
    SustainPitchArrivalChart, SustainSpectralFluxPeakChart,
    SustainPerceptualAttackTimeChart,

    LegatoPitchArrivalChart, LegatoPitchDepartureChart,
    LegatoMidpointChart, LegatoPitchSlopePeakChart,
    LegatoTargetedFluxChart, LegatoHarmonicBalanceChart,
  };
})(window);
