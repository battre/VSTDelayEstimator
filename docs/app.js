// app.js — table-of-contents scrollspy + smooth-scroll + lazy chart
// initialisation.  Each detector chart only spins up the first time it
// scrolls into view so the initial page load stays cheap.

(function () {
  'use strict';

  // ── TOC scrollspy ────────────────────────────────────────────────────

  const tocLinks = Array.from (document.querySelectorAll ('nav.toc a[href^="#"]'));
  const linkByHash = new Map (tocLinks.map (a => [a.getAttribute ('href'), a]));
  const headings = Array.from (document.querySelectorAll ('main h2[id], main h3[id]'));

  const activate = (id) => {
    const target = '#' + id;
    tocLinks.forEach (a => a.classList.toggle ('active', a.getAttribute ('href') === target));
  };

  const tocObserver = new IntersectionObserver ((entries) => {
    // Pick the topmost intersecting heading.
    const visible = entries.filter (e => e.isIntersecting)
                            .sort ((a, b) => a.boundingClientRect.top - b.boundingClientRect.top);
    if (visible.length) activate (visible[0].target.id);
  }, { rootMargin: '-20% 0px -70% 0px' });
  headings.forEach (h => tocObserver.observe (h));

  // ── Smooth-scroll anchor clicks ──────────────────────────────────────

  document.addEventListener ('click', (e) => {
    const a = e.target.closest ('a[href^="#"]');
    if (!a) return;
    const id = a.getAttribute ('href').slice (1);
    const el = document.getElementById (id);
    if (!el) return;
    e.preventDefault ();
    el.scrollIntoView ({ behavior: 'smooth', block: 'start' });
    history.replaceState (null, '', '#' + id);
  });

  // ── Lazy chart initialisation ────────────────────────────────────────

  // Each `.detector` block declares the chart class to use via
  // data-chart="ChartClassName" plus per-control sliders identified by
  // data-param attributes (see index.html).  The factory below wires
  // each up the first time the block scrolls within ~200 px of view.

  function initChart (block) {
    const className = block.dataset.chart;
    const Ctor = window.DetectorCharts && window.DetectorCharts[className];
    if (!Ctor) {
      console.warn ('Unknown detector chart:', className);
      return;
    }
    const canvas = block.querySelector ('canvas');
    if (!canvas) return;

    const controls = {};
    block.querySelectorAll ('input[type=range][data-param]').forEach ((slider) => {
      const key   = slider.dataset.param;
      const fmt   = slider.dataset.format || '$1';   // e.g. "$1 %"
      const scale = parseFloat (slider.dataset.scale || '1');
      const fixed = parseInt (slider.dataset.fixed  || '0', 10);
      const value = block.querySelector ('[data-value="' + key + '"]');
      controls[key] = {
        slider, value,
        format: (v) => fmt.replace ('$1', (v * scale).toFixed (fixed)),
      };
    });

    const chart = new Ctor (canvas, {}, controls);
    chart.render ();
  }

  const chartObserver = new IntersectionObserver ((entries) => {
    entries.forEach ((entry) => {
      if (!entry.isIntersecting) return;
      const block = entry.target;
      chartObserver.unobserve (block);
      initChart (block);
    });
  }, { rootMargin: '0px 0px 200px 0px' });

  document.querySelectorAll ('.detector[data-chart]').forEach (block => {
    chartObserver.observe (block);
  });
})();
