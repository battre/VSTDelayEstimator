# VST Delay Estimator — Product Requirements (JUCE)

This is a research project to see if we can automatically measure onsets
(negative track delays) of VSTs.

## 1. Problem

Virtual instruments take a non-trivial amount of time between
receiving a MIDI note-on and producing their "full sound." That delay
differs by plugin, by patch, by articulation, by velocity, by note
range, and (for legato patches) by interval and direction. Composers
who layer multiple libraries need to know these delays to align
attacks or to nudge MIDI events ahead of the bar. Today this
information is either undocumented, anecdotal, or hand-measured in a
DAW.

We want a reproducible, automated tool that measures attack delay and
pitch-arrival delay for any VST3/AU plugin, across the dimensions
that actually vary in practice, recommends a **negative track delay**
the user can apply in their DAW to compensate, and lets the user
**audition** that recommendation in a loop against a metronome —
tweaking it by ear in real time — to confirm it sounds right.

The Python prototype proved out the workflow but `dawdreamer` does
not load several of the user's commercial libraries reliably. Hosting
the same plugins through JUCE's `juce_audio_processors` works, so
the entire stack moves to JUCE.

## 2. Users

- **Primary:** orchestral/film composers and template builders who
  own many sample libraries and want to align timing across them.
- **Secondary:** library developers verifying their own attack
  timing, and reviewers comparing libraries.

Both groups are technically comfortable. The tool runs locally on
their workstation against their licensed plugins. They are not
expected to use a command line; the GUI is the only surface.

## 3. Goals

- G1. Measure **attack delay** for short, sustain, and legato
  articulations on any VST3/AU plugin loadable by JUCE on the host
  OS (macOS first).
- G2. Measure **pitch-arrival delay** for legato transitions,
  including multiple intervals and both directions.
- G3. Sweep the relevant axes per measurement: note, velocity,
  round-robin index, articulation, interval, direction.
- G4. Separate **configuration** (one-time, opens the plugin's native
  editor inside the app, captures opaque state) from **measurement**
  (long unattended run).
- G5. Make it cheap to create **variations** of an existing
  configuration (different articulation, different range) without
  reconfiguring from scratch.
- G6. Recommend a **negative track delay** per articulation (and
  optionally per velocity layer) as the headline output of analysis —
  the number the composer dials into their DAW track.
- G7. Provide an **interactive audition** that plays a short musical
  phrase against a metronome with the recommended delay applied, in
  a loop, and lets the user **tweak the delay by ear** in fine and
  coarse increments. Save the chosen value back into the
  articulation file.
- G8. Provide pre-measurement **sanity checks** (does the prefix
  select the articulation, does the range respond, are round-robins
  cycling) so the user can confirm a configuration is alive before
  committing to a long run.
- G9. Provide **visualisation** of measurement results inside the
  app (tables + RMS / pitch curves drawn as native JUCE Components)
  so a human can sanity-check thresholds and detect mis-measurements.
  Click a row to audition the underlying WAV.
- G10. Persist raw audio alongside derived metrics so analysis can be
  re-run with different thresholds without re-rendering.
- G11. Ship as a **single C++ codebase** producing a standalone macOS
  application and a VST3 plugin, with the same UI in both. The
  standalone app is the primary entry point.

## 4. Non-goals

- Real-time playback inside the user's own DAW as part of the
  measurement loop. Measurement is offline (non-realtime processing
  through the hosted plugin).
- Beating a library at its own game musically — we measure timing,
  we do not judge tone.
- Automating around copy-protected or iLok-only plugins beyond what
  JUCE's plugin loader already supports.
- A CLI. There is no command-line entry point in this version. The
  Python project keeps that surface; this one does not.
- An HTML report. All visualisation is native; there is no Plotly,
  no browser hop.
- Hosting the tool *as a plugin in another DAW for live use*. The
  VST3 build exists so the same shell can be inserted on a track for
  ad-hoc auditioning, but the workflow inside the VST3 is identical
  to standalone: offline measurement of a *separately hosted* target
  plugin.

## 5. Concepts

- **Plugin** — a VST3/AU binary on disk, plus host settings (sample
  rate, block size). Discovered via JUCE's `KnownPluginList` by
  scanning the standard OS plugin directories.
- **Patch** — a hosted plugin instance with a specific saved state
  (the user's chosen instrument, mic mix, etc.). State is the opaque
  byte blob returned by `AudioPluginInstance::getStateInformation`.
- **Articulation** — a named playing style (`staccato`, `legato`,
  `marcato`, ...). Carries a *prefix* (MIDI events that put the
  patch into this articulation: keyswitches, CC values, program
  changes), a *type* (`short` / `sustain` / `legato` /
  `from-prefix`), a *playable range*, and optional CC resets.
- **Playable range** — `[low, high]` MIDI note pair plus a sampling
  *step* (default 3 semitones).
- **Plan** — declarative cross-product of patch × articulation ×
  notes × velocities × intervals × repetitions. Describes the work
  for one measurement run.
- **Run** — artifacts of executing a plan: rendered audio, derived
  feature time series, and a manifest.
- **Track delay** — a negative time offset (in milliseconds) the
  user applies to a MIDI track in their DAW so notes are sent
  earlier and the audible attack lands on the beat. The headline
  output of analysis. Stored in the articulation YAML as
  `recommended_track_delay_ms` (analysis) or `chosen_track_delay_ms`
  (audition).
- **Audition** — interactive looped playback of a short phrase
  against a metronome, with a candidate track delay applied.
- **Project** — the app's workspace: a directory containing
  `project.yaml` plus the YAML chain (`plugin.yaml`, `patch.yaml`,
  `articulations/*.yaml`, `plans/*.yaml`) plus per-run output
  (`runs/<timestamp>/`). All paths inside `project.yaml` are stored
  relative to the project directory so the project can be moved.

## 6. User journey

The standalone app launches into a Welcome screen (recents +
"New project…" / "Open project…" / "Duplicate project…"). Once a
project is open, a sidebar stepper drives the workflow.

1. **Configure plugin.** User clicks *Configure → Choose plugin*.
   The app shows the scanned `KnownPluginList` (rescan button next
   to it). User picks a plugin; the app instantiates it, opens the
   plugin's **native editor inside a JUCE `DocumentWindow`**, and
   the user loads their preferred patch and tweaks parameters. On
   *Save patch*, the app calls `getStateInformation` on the live
   instance and writes the returned blob plus metadata to
   `patches/<name>.yaml` (state stored as a binary sidecar in
   `patches/state/<name>.bin`).
2. **Define articulations.** A list view + form editor for
   articulation YAMLs. The form exposes the schema fields directly:
   range with MIDI note-name display, MIDI event editor for the
   prefix (note/CC/PC rows), reset CCs, type-specific fields
   (legato intervals/directions). A *Duplicate* action creates a
   full standalone copy of the source YAML under a new name; there
   is no inheritance link between the two files.
3. **Sanity-check configuration.** *Optional but recommended.* Three
   buttons (metronome, RR, prefix). Each runs an offline render and
   shows the result inline: the metronome WAV gets a play button and
   a "reveal in Finder"; the RR probe shows a verdict (`none` /
   `partial` / `distinct`); the prefix probe shows the peak dBFS of
   the prefix-only render and a play button.
4. **Plan.** Multi-select articulations, comma-separated velocities,
   spinboxes for repetitions / warmup / seed. Saves to
   `plans/<name>.yaml`.
5. **Measure.** Plan + run-out picker. The measurement pipeline runs
   on a background thread; the page shows a progress bar (one tick
   per cell), an append-only log, and a *Cancel* button. Cancel
   finishes the in-flight cell, writes the manifest, and exits
   cleanly so the run is resumable on next start.
6. **Inspect.** A run picker; the analyze page shows:
   - the **recommended track delay** per articulation in large type,
     with a per-velocity table when the velocity spread exceeds the
     configured threshold;
   - a small-multiples grid of RMS curves (one panel per
     `note × velocity`) drawn as native JUCE Components with
     threshold lines;
   - for legato cells, a pitch-vs-time overlay with the ±20 cents
     band;
   - an aggregated table (median / IQR / N) per articulation cell.
   Clicking any row or panel plays back the underlying WAV through
   `AudioDeviceManager`. Recommendations are also written back into
   the articulation YAML.
7. **Audition.** Articulation picker, BPM, monitor mode, big delay
   slider (0.5 ms steps), play/pause, A/B bypass, reset to zero or
   to recommended, save chosen delay. Re-rendering on slider change
   is debounced (~200 ms) and reuses one long-lived hosted plugin
   instance so the perceived gap stays under the budget.

## 7. Functional requirements

### 7.1 Plugin configuration

- F1.1 Load any VST3 (and AU on macOS) loadable by
  `juce::AudioPluginFormatManager`. The plugin's native editor opens
  inside a JUCE `DocumentWindow` on the message thread; if the
  plugin has no editor, the app falls back to a generic parameter
  list (`juce::GenericAudioProcessorEditor`).
- F1.2 Capture the plugin state via
  `AudioPluginInstance::getStateInformation` and store it as a
  binary sidecar file referenced from the patch YAML.
- F1.3 Capture metadata: plugin name, vendor,
  `PluginDescription::pluginFormatName`, version, sample rate, block
  size at the time of capture.
- F1.4 Verify the state round-trips: after saving, re-instantiate
  the plugin in a hidden test instance, call `setStateInformation`,
  and report a warning if the round-trip is not bit-identical.
- F1.5 Plugin discovery uses `juce::KnownPluginList`, scanned on a
  background thread (see §4.7 in `ARCHITECTURE.md`). Cache lives at
  `~/Library/Application Support/VSTDelayEstimator/scan_cache.xml`
  on macOS.

### 7.2 Articulation definition

Same fields as the Python project (§7.2 there). Stored as YAML on
disk, edited through the native form. The form **never** writes the
analyze-managed fields (`recommended_track_delay_ms`,
`recommended_track_delay_ms_by_velocity`, `chosen_track_delay_ms`):
those round-trip from the existing file when the user saves form
edits, so analyze and audition write-back paths never collide with
form edits.

### 7.3 Pre-measurement sanity checks

- F3.1 *Metronome sweep* — play the playable range at the user's
  tempo, one note per beat, with a click on the right channel.
  Output a stereo WAV and a play button.
- F3.2 *RR probe* — render the same note N times back-to-back with
  the prefix re-applied between iterations. Compute pairwise
  cross-correlation of the first 200 ms of each render; bucket as
  `none` (≥ 0.999), `partial` (0.95–0.999), `distinct` (< 0.95).
  Show the verdict + a "use this for `repetitions`" suggestion.
- F3.3 *Prefix probe* — render the prefix only and a 200 ms tail.
  Flag if peak amplitude exceeds −60 dBFS.
- F3.4 All check outputs land in `<project>/checks/<timestamp>/` and
  are listed in the page so the user can compare before/after
  configuration changes.

### 7.4 Measurement

Same as Python §7.4 (offline render per cell, PDC subtraction,
warmup notes, time-to-threshold/peak/sustain/pitch-arrival,
sustain drift, raw audio + per-note feature CSV persisted, manifest
YAML, resumable, MIDI panic on cell boundaries). Implementation
details — namely how non-realtime processing is driven through the
hosted plugin — are in `ARCHITECTURE.md` §5.

### 7.5 Visualisation & reporting

- F5.1 The analyze page shows, per articulation:
  - the **recommended track delay** in large type, plus a
    per-velocity breakdown table when the spread exceeds the
    configured threshold (default 10 ms);
  - a small-multiples grid of RMS curves (one panel per
    `note × velocity`) drawn as native JUCE Components, with
    threshold lines;
  - for legato cells, an overlaid pitch-vs-time plot with target
    pitch and ±20 cents band;
  - aggregated tables (median, IQR, N) per articulation × velocity;
  - a summary card per articulation (PDC, cold-vs-warm delta,
    sustain drift distribution, count of `pitch_unstable` /
    `outlier` cells).
- F5.2 Each panel and table row is clickable: it plays the
  underlying WAV through the configured audio device. There is no
  HTML report; nothing leaves the app.
- F5.3 Re-analysis with different thresholds runs from cached audio
  without re-rendering. Recommendations update accordingly.
- F5.4 The analyze step writes `recommended_track_delay_ms` (and
  optionally `recommended_track_delay_ms_by_velocity`) back into the
  source articulation YAML, preserving comments and ordering.

### 7.6 Variations

- F6.1 *Duplicate* on an articulation writes a new YAML that is a
  full deep copy of the source. The new file has no link back to
  its source; subsequent edits to either file do not affect the
  other. Rationale: the Python project used an `extends:` /
  inheritance mechanism, which made small variations cheap to
  express but obscured what a given articulation actually contained
  and complicated round-tripping. Full copies trade a little disk
  duplication for a flat, self-contained file the user can read
  top-to-bottom.
- F6.2 Plans parameterise over a list of articulations and a list of
  velocities; the cross-product expands at run time.

### 7.7 Track-delay recommendation and audition

The headline output. Same recommendation policy as Python §7.7:
median of the type's defining metric (`time_to_peak` for short,
`time_to_90pct_sustain` for sustain, `time_to_90pct_sustain` of the
second note for legato), negated, rounded to milliseconds; emit
per-velocity recommendations when spread exceeds the threshold.

The audition page exposes:

- a phrase per articulation type (defaults match Python §7.4 of
  `PRD.md`; user-editable phrases live in YAML);
- a continuous delay slider (0.5 ms steps) plus *±1 ms* / *±5 ms*
  buttons and keyboard shortcuts (`←` / `→` / `Shift+←` / `Shift+→`),
  *Reset to 0*, *Reset to recommended*, *A/B vs 0*, *Play/Pause*,
  *Save chosen delay*;
- a status display: current delay, bypass state, and the source of
  the current value (`recommended` / `chosen` / `manual`).

Implementation details (long-lived hosted instance, debounce, hot
buffer swap) are in `ARCHITECTURE.md` §6.

### 7.8 Native UI shell

- F8.1 Welcome screen with recents (capped at 10, persisted in
  `~/Library/Application Support/VSTDelayEstimator/state.xml` on
  macOS) and *New project…* / *Open project…* /
  *Duplicate project…* buttons. *Duplicate project…* is also
  available from the *File* menu while a project is open (it
  duplicates the currently open project).
- F8.1a *Duplicate project* prompts for a source project directory
  (or uses the currently open project) and a destination directory,
  then writes a full standalone copy of the source to the
  destination. The new project has no link back to the source —
  edits to either project do not affect the other. By default the
  copy includes:
  - `project.yaml` (with `name:` rewritten to the destination
    directory name and `last_run_dir` / `last_report` cleared so
    the new project does not point at the source's run output);
  - `plugin.yaml`, `patch.yaml`, and any patch state sidecars under
    `patches/state/`;
  - the entire `articulations/` and `plans/` directories;
  - any user-authored phrase YAMLs.
  By default the copy *excludes* `runs/` and `checks/` — these are
  large, machine-regenerable, and tied to the source project's
  measurement history. The duplicate dialog offers an
  "Include runs and checks" checkbox for users who want a full
  bit-for-bit clone. After duplication, the new project opens
  automatically and its destination directory is added to recents.
  Use cases: trying a different plugin with the same articulation
  set; branching to experiment with plan parameters without losing
  the original; archiving a known-good project before re-measuring.
- F8.2 Sidebar stepper with steps: configure, articulations, sanity
  checks, plan, measure, analyze, audition. Each step shows a
  done / pending icon driven by the project model.
- F8.3 The same UI appears in the standalone app and inside the
  VST3 build (the editor component is shared). The VST3 form factor
  exposes no audio I/O of its own — measurement renders happen
  through the *target* plugin instance the tool hosts, not through
  the wrapper plugin.
- F8.4 Long-running operations (scan, measure, analyze) report
  progress through `juce::ChangeBroadcaster` / direct
  `juce::Thread::Listener` callbacks dispatched onto the message
  thread. The UI never polls.
- F8.5 Cancel: a *Cancel* button on measure / scan signals the
  worker thread; the worker finishes the current atomic unit (cell
  or plugin file), flushes state, and exits.

## 8. Non-functional requirements

- N1. **Reproducibility.** Same plan + same plugin binary + same
  patch state must yield bit-identical audio across runs. Any
  randomness (e.g. legato interval shuffling) is seeded; the seed is
  recorded in the manifest.
- N2. **Determinism around warmup.** First-render effects in
  streaming libraries must be neutralised by warmup notes; if a
  cold-vs-warm delta exceeds the configured threshold, the report
  flags it.
- N3. **Honesty about negative delays.** Some legato patches render
  with lookahead, producing negative apparent delays relative to a
  hard staccato baseline. Reported as negative, not clamped to zero.
- N4. **Sequential by default.** Only one hosted plugin instance is
  active at a time. The tool does not run measurement in parallel
  across instances; license and CPU surprises matter more than
  throughput.
- N5. **No data loss on interruption.** Renders flush per cell;
  killing the app mid-run leaves a resumable state.
- N6. **Build system: CMake + CPM**, JUCE 8 fetched via CPM. C++23,
  universal binary on macOS (x86_64 + arm64).
- N7. **Platform: macOS** as primary target (AU + VST3 hosting);
  Windows VST3 best-effort, no AU.
- N8. **Crash isolation.** Hosted plugin calls
  (`processBlock`, `setStateInformation`) are wrapped in try/catch
  and a per-instance crash flag; a UI banner surfaces the crash and
  offers *Reload plugin*.

## 9. Out of scope (for v1)

- Sidechain / multi-out plugins (sum to stereo on the first output
  pair).
- MIDI 2.0, MPE, polyphonic aftertouch.
- Network or cloud rendering.
- Comparative benchmarks across plugins published as a public
  dataset.
- A CLI surface or scripting API.
- An HTML report.
- **Wet measurements.** Only the dry signal is measured and
  reported. Users who care about wet timing disable the plugin's
  built-in reverb during configuration. (Resolved Q1.)
- **VST3 MIDI output of the auditioned phrase.** The VST3 form
  factor does not emit MIDI of its own; audition is audible-only
  through the configured audio device. May revisit if users ask
  for it. (Resolved Q5.)

## 10. Resolved decisions

These were open questions in earlier drafts and have been settled:

- **Wet vs dry measurements** — dry only. See §9 above.
- **Destructive keyswitches** — the tool always waits
  `prefix.settle_ms` after rendering the prefix and trusts that
  value. No auto-detection. If a library produces audible artifacts
  from the keyswitch itself, the user bumps `settle_ms` until the
  contamination is gone. The check tools (metronome render,
  prefix probe) make this easy to hear.
- **Release-time metric** — *included in v1, marked as preview*.
  Computed from cached audio after measurement, so adding it costs
  no extra render time. Reported on the analyze page with a
  "preview" badge so users know the metric is less battle-tested
  than the attack metrics. Stored in the per-note feature CSV as
  `time_to_silence_ms` (note-off → first sample below the same
  silence threshold used for `time_to_threshold`, sustained for
  ≥ 50 ms). Not part of the headline track-delay recommendation.
- **Pitch detection** — in-tree YIN ships in v1. `PitchDetector`
  is an interface so swapping in `aubio` later is a one-class
  change if YIN proves marginal on real-world legato.
- **VST3 MIDI output of audition phrase** — deferred. See §9 above.
