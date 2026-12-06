# VST Delay Estimator — Architecture (JUCE)

This document describes how the system in `PRD.md` is built.

## 1. Stack

- **C++23**, CMake ≥ 3.25, dependencies fetched via **CPM**
  (`cmake/cpm.cmake`).
- **JUCE 8.0.12** — `juce_audio_processors` for hosting,
  `juce_audio_devices` for playback during audition,
  `juce_gui_basics` / `juce_gui_extra` for the UI,
  `juce_audio_utils` for `AudioThumbnail` and friends.
- **yaml-cpp 0.8.0** — round-trip-safe YAML I/O for project files,
  patches, articulations, plans, manifests.
- **GoogleTest 1.14.0** — unit tests for schemas, feature
  extraction, recommendation policy, YIN pitch tracker.
- A small in-tree **YIN** pitch tracker. No external pitch-detection
  dependency in v1; the `PitchDetector` interface (§7) leaves room
  to swap in `aubio` later if YIN proves insufficient on real-world
  legato.

No web framework, no database, no embedded browser. The filesystem
is the database; the UI is JUCE Components.

## 2. Targets

The CMake project builds **one** plugin target via `juce_add_plugin`
with `FORMATS VST3 Standalone`. The standalone target is the primary
entry point; the VST3 exists for build symmetry and so users can
drop the same UI on a DAW track. Both share the same `PluginProcessor`
and `PluginEditor`.

```cmake
juce_add_plugin(VSTDelayEstimator
  COMPANY_NAME             "VSTDelayEstimator"
  IS_SYNTH                 FALSE
  NEEDS_MIDI_INPUT         FALSE
  NEEDS_MIDI_OUTPUT        FALSE
  IS_MIDI_EFFECT           FALSE
  PLUGIN_MANUFACTURER_CODE Domi
  PLUGIN_CODE              VsDl
  FORMATS                  VST3 Standalone
  PRODUCT_NAME             "VST Delay Estimator"
  ...)
```

Hosting flags forwarded to the engine module:

```cmake
target_compile_definitions(audio_plugin INTERFACE
  JUCE_PLUGINHOST_VST3=1
  JUCE_PLUGINHOST_AU=1)
```

## 3. Repository layout

```
VSTDelayEstimator/
├── CMakeLists.txt
├── CMakePresets.json
├── PRD.md
├── ARCHITECTURE.md
├── cmake/
│   ├── cpm.cmake
│   └── CompilerWarnings.cmake
├── libs/                          # CPM-fetched JUCE / yaml-cpp / gtest land here
├── assets/
│   └── icon_*.png
├── src/                           # plugin-only sources (compiled into the target binary)
│   ├── PluginProcessor.{cpp,h}    # AudioProcessor; almost no audio (the tool is offline)
│   ├── PluginEditor.{cpp,h}       # AudioProcessorEditor; instantiates AppShell
│   └── StandaloneApp.cpp          # JUCE_USE_CUSTOM_PLUGIN_STANDALONE_APP=1; sets icon, args
├── audio_plugin/                  # JUCE module: all engine + UI code
│   ├── audio_plugin.h
│   ├── audio_plugin.cpp
│   ├── app/                       # workflow controller + project lifecycle
│   │   ├── AppShell.{cpp,h}       # sidebar + QStackedWidget-equivalent (TabbedComponent)
│   │   ├── Workflow.{cpp,h}       # step state machine, "is step complete" checks
│   │   └── Recents.{cpp,h}        # ~/.../state.xml
│   ├── project/
│   │   ├── Project.{cpp,h}        # in-memory project model
│   │   ├── ProjectIO.{cpp,h}      # load/save project.yaml; relative-path resolution
│   │   ├── ProjectScaffold.{cpp,h}# create new project tree on disk
│   │   └── ProjectDuplicator.{cpp,h} # deep-copy a project to a new directory
│   ├── schemas/                   # yaml-cpp <-> typed structs
│   │   ├── PluginSchema.{cpp,h}
│   │   ├── PatchSchema.{cpp,h}
│   │   ├── ArticulationSchema.{cpp,h}
│   │   ├── PlanSchema.{cpp,h}
│   │   ├── ManifestSchema.{cpp,h}
│   │   └── ProjectSchema.{cpp,h}
│   ├── io/
│   │   ├── YamlIO.{cpp,h}         # round-trip-safe load/save, atomic write, deep copy
│   │   └── AudioIO.{cpp,h}        # WAV read/write via juce::WavAudioFormat; naming convention
│   ├── hosting/
│   │   ├── HostedPlugin.{cpp,h}
│   │   ├── HostedPluginManager.{cpp,h}
│   │   └── PluginScanner.{cpp,h}
│   ├── measure/
│   │   ├── Pipeline.{cpp,h}       # plan -> cells -> render -> features -> manifest
│   │   ├── Strategies.{cpp,h}     # Short / Sustain / Legato strategies
│   │   ├── Cell.{cpp,h}           # plan-cell value type
│   │   ├── OfflineRenderer.{cpp,h}# drives processBlock non-realtime; PDC subtraction
│   │   └── Features.{cpp,h}       # RMS, peak, threshold crossings, sustain level, drift
│   ├── analysis/
│   │   ├── PitchDetector.h        # interface
│   │   ├── YinPitchDetector.{cpp,h}
│   │   ├── ArrivalDetector.{cpp,h}# pitch-arrival within ±20 cents for ≥ 50 ms
│   │   ├── Aggregate.{cpp,h}      # median / IQR per (articulation × velocity)
│   │   ├── Thresholds.{cpp,h}     # configurable thresholds per articulation type
│   │   └── Recommend.{cpp,h}      # derive recommended_track_delay_ms; write back to YAML
│   ├── check/                     # pre-measurement sanity probes
│   │   ├── MetronomeCheck.{cpp,h}
│   │   ├── RoundRobinCheck.{cpp,h}
│   │   └── PrefixCheck.{cpp,h}
│   ├── audition/
│   │   ├── Phrases.{cpp,h}        # built-in phrases per articulation type + YAML loader
│   │   ├── PhraseRenderer.{cpp,h} # render plugin phrase into AudioBuffer at delay d
│   │   ├── ClickGenerator.{cpp,h} # click track buffer
│   │   ├── LoopPlayer.{cpp,h}     # AudioSource + AudioTransportSource; hot buffer swap
│   │   └── AuditionEngineHolder.{cpp,h}  # long-lived hosted instance + debounce
│   └── ui/
│       ├── theme/Theme.{cpp,h}
│       ├── shell/
│       │   ├── SidebarComponent.{cpp,h}
│       │   └── StepStatus.{cpp,h}
│       ├── pages/
│       │   ├── WelcomePage.{cpp,h}
│       │   ├── ConfigurePage.{cpp,h}
│       │   ├── ArticulationsPage.{cpp,h}
│       │   ├── ChecksPage.{cpp,h}
│       │   ├── PlanPage.{cpp,h}
│       │   ├── MeasurePage.{cpp,h}
│       │   ├── AnalyzePage.{cpp,h}
│       │   └── AuditionPage.{cpp,h}
│       └── widgets/
│           ├── PluginBrowser.{cpp,h}     # KnownPluginList view + scan button
│           ├── PluginEditorWindow.{cpp,h}# DocumentWindow holding AudioProcessorEditor
│           ├── MidiEventListEditor.{cpp,h}
│           ├── RangeKeyboardComponent.{cpp,h}  # MIDI note range picker
│           ├── RmsCurveComponent.{cpp,h}       # custom-painted RMS line plot
│           ├── PitchCurveComponent.{cpp,h}     # pitch + ±20¢ band overlay
│           ├── SmallMultiplesGrid.{cpp,h}      # tiles of curves
│           ├── DelaySliderComponent.{cpp,h}
│           └── LogView.{cpp,h}
└── test/
    ├── CMakeLists.txt
    ├── unit/                      # schemas, features, aggregation, YIN
    └── integration/               # end-to-end with a small open-source plugin (Surge XT)
```

User data (projects, runs) lives wherever the user picks; the app
remembers recent project directories in
`~/Library/Application Support/VSTDelayEstimator/state.xml` on
macOS.

## 4. Module split: why an `audio_plugin` JUCE module?

Keeping all engine + UI code in a
JUCE module (rather than directly in `src/`) lets test executables
link against the engine without pulling in the plugin-client
machinery (`juce_audio_plugin_client`, the standalone wrapper).
`PluginProcessor`, `PluginEditor`, and the custom `StandaloneApp`
entry point live in `src/` and are compiled only into the plugin
target.

The module declares its dependencies in `audio_plugin.h`:

```
dependencies: juce_audio_processors juce_audio_devices
              juce_audio_utils juce_audio_formats
              juce_gui_basics juce_gui_extra juce_data_structures
```

and includes its own headers in dependency order (schemas before
project, project before pages, etc.).

## 5. Data model

Same YAML schemas as the Python project (`../VSTDelayEstimator_Python/ARCHITECTURE.md` §3).
The C++ side parses them through `schemas/*` into typed structs
(`Plugin`, `Patch`, `Articulation`, `Plan`, `Manifest`, `Project`).
Round-trip-safe save/load is in `io/YamlIO.{cpp,h}`:

- `load(path) -> YAML::Node` parses a single file. Articulations,
  patches, and plans are flat self-contained documents — there is
  no `extends:` mechanism and no inheritance resolution.
- `saveAtomic(path, node)` writes to `*.tmp`, fsyncs, renames.
- `duplicate(srcPath, dstPath)` produces a full deep copy of the
  source YAML at the destination, optionally rewriting the `name:`
  field. No back-reference is written into the destination.
- For *partial* writes — analysis writing back
  `recommended_track_delay_ms`, audition writing back
  `chosen_track_delay_ms` — we re-load the file as a `YAML::Node`,
  mutate the specific keys, and re-emit. yaml-cpp's `Emitter` does
  not preserve original formatting; for v1 we accept reformatting.
  If users complain, we promote to a custom emitter that preserves
  source comments. (This is the one user-facing regression vs the
  Python project, which had `ruamel.yaml` round-tripping for free.)

The articulation form **never** writes the analyze-managed fields:
on save it re-loads the file from disk, copies those fields onto the
form's mutated node, then writes. This guarantees analyze and
audition write-backs never collide with form edits.

`ProjectSchema` carries the same fields as the Python `project.json`
(plugin_yaml, patch_yaml, articulations[], plans[], last_run_dir,
last_report). All paths are relative to the project root.

### 5.1 Project duplication (`project/ProjectDuplicator.{cpp,h}`)

`ProjectDuplicator::duplicate(srcDir, dstDir, options)` produces a
standalone copy of a project on disk. The implementation is a
recursive directory copy via `juce::File::copyDirectoryTo` with a
caller-supplied filter:

- **Always copied:** `project.yaml`, `plugin.yaml`, `patch.yaml`,
  the `patches/` subtree (including binary state sidecars under
  `patches/state/`), `articulations/`, `plans/`, and any
  user-authored `phrases/` YAMLs.
- **Excluded by default:** `runs/` and `checks/`. Both are large
  and machine-regenerable; tying the new project's run history to
  the source's would be confusing. The duplicate dialog exposes an
  *Include runs and checks* checkbox that flips a flag in
  `Options` to copy them as well.
- **Rewritten in the destination's `project.yaml`:** `name:` is set
  to the destination directory's name (or a user-supplied label);
  `last_run_dir` and `last_report` are cleared (unless runs were
  copied, in which case they are preserved).
- **Not rewritten:** internal article/plan/patch references stay
  as they are. They are already relative to the project root, so a
  deep-copy of the tree leaves them resolving correctly inside the
  new project.

The destination directory must not exist (or must be empty); the
duplicator refuses to merge into a populated directory to avoid
silent overwrites. Failures (disk full, permission denied) leave a
partially-written destination, which the duplicator deletes before
returning the error to the UI. Duplication runs on a background
`juce::Thread` for projects with large `patches/state/` blobs;
progress reports through `ChangeBroadcaster` to a small modal in
the welcome page. On success the new project is opened
automatically and its directory is added to recents.

## 6. Plugin hosting (`hosting/`)

Three classes:

### 6.1 `HostedPlugin`

Plain data struct (description, label, saved-state blob,
`isLoaded`, `hasCrashed`). Lives on the message thread only.

### 6.2 `HostedPluginManager`

Owns the format manager, the `KnownPluginList`, and the active
`AudioPluginInstance`s.

Threading model:

- All public methods except `processAll`/`prepareAudioContext` are
  message-thread only.
- The audio thread reads an atomic snapshot pointer.
- Snapshot swaps publish a new `AudioSnapshot*` and queue the old
  one for deferred deletion via a 100 ms `juce::Timer`.
- Per-instance crash flags are set on the audio thread; the same
  100 ms timer drains them and broadcasts to the UI.

For *measurement*, no audio thread is involved at all (see §6.4
below); we drive `processBlock` synchronously from a worker thread
with sample-accurate MIDI buffers, and the snapshot machinery is
unused. For *audition*, the snapshot machinery is fully in play —
the audio device thread reads the snapshot.

### 6.3 `PluginScanner`

A `juce::Thread` that scans VST3 / AU directories and populates a
`KnownPluginList`. Cache file path:
`~/Library/Application Support/VSTDelayEstimator/scan_cache.xml` on
macOS. `onProgress` and `onComplete` callbacks are dispatched on
the message thread via `juce::MessageManager::callAsync`.

### 6.4 Offline rendering for measurement (`measure/OfflineRenderer.h`)

Measurement does **not** use `AudioDeviceManager` or the audio
thread. We need deterministic, faster-than-realtime rendering. The
flow per cell:

```
auto* inst = manager.getPluginInstance(targetId);
inst->setNonRealtime(true);
inst->prepareToPlay(plan.sampleRate, plan.blockSize);

juce::AudioBuffer<float> outBuffer(numChannels, totalSamples);
juce::MidiBuffer midi = strategy.buildMidi(cell);

for (int s = 0; s < totalSamples; s += plan.blockSize) {
    int n = std::min(plan.blockSize, totalSamples - s);
    juce::AudioBuffer<float> blockBuf(outBuffer.getArrayOfWritePointers(),
                                       numChannels, s, n);
    juce::MidiBuffer blockMidi;
    midi.swapWith(blockMidi);   // first iteration
    // (events partitioned by sample offset; subsequent iterations get an empty buffer)
    inst->processBlock(blockBuf, blockMidi);
}

inst->setNonRealtime(false);
```

The PDC reported by `AudioPluginInstance::getLatencySamples()` is
subtracted from all reported sample indices before features are
extracted. Each `processBlock` call is wrapped in a try/catch; on
exception, the cell is marked `failed: render_fault` and the
pipeline retries once.

## 7. Analysis (`analysis/`)

### 7.1 Features (`measure/Features.{cpp,h}`)

Pure functions over `juce::AudioBuffer<float>`:

- `rms(buffer, startSample, length)`
- `peak(buffer, startSample, length)`
- `firstSampleAbove(buffer, dbfsThreshold) -> std::optional<int>`
- `timeToPeak(buffer) -> int`
- `timeToNinetyPctSustain(buffer, sustainWindow)`
- `sustainDriftSlope(buffer, window)`
- `timeToSilence(buffer, noteOffSample, dbfsThreshold,
   minSilenceSamples) -> std::optional<int>` — the *release-time*
  metric (preview, see PRD §10). Walks forward from `noteOffSample`
  and returns the first sample where the running RMS drops below
  `dbfsThreshold` (default −60 dBFS, same as `time_to_threshold`)
  *and stays there* for at least `minSilenceSamples` (default
  50 ms). Returns `nullopt` if the buffer ends before silence is
  reached. Computed from cached audio post-measurement, so it adds
  zero render cost. Persisted as `time_to_silence_ms` in the
  per-note feature CSV; surfaced on the analyze page with a
  "preview" badge; not part of the headline recommendation.

Sample indices, never seconds — the caller divides by sample rate
when reporting.

### 7.2 Pitch (`analysis/YinPitchDetector.{cpp,h}`)

A textbook YIN implementation (de Cheveigné & Kawahara 2002) over
floats:

```cpp
struct PitchFrame {
    double timeSeconds;
    float  frequencyHz;
    float  confidence;     // 1 - dPrime at chosen tau
};

class PitchDetector {
public:
    virtual ~PitchDetector() = default;
    virtual std::vector<PitchFrame> analyse(
        const juce::AudioBuffer<float>& mono,
        double sampleRate,
        int hopSamples = 480) const = 0;  // 10 ms hop @ 48k
};

class YinPitchDetector : public PitchDetector { ... };
```

Window size 2048 samples, hop 480 samples (10 ms @ 48 kHz),
threshold 0.1 (standard YIN). Confidence = `1 - dPrime` clamped to
`[0, 1]`. The interface is deliberately the same shape as the
Python `analysis.pitch` — frames in, frames out — so swapping in
`aubio` (or a TFLite/ONNX-quantised CREPE) later is a one-class
change. Future work tracked in PRD §10 Q4.

### 7.3 Arrival detection (`analysis/ArrivalDetector.{cpp,h}`)

Identical logic to Python `analysis.pitch.arrival_time`:

1. Convert each frame's frequency to cents relative to the target.
2. Mask frames with `confidence < 0.8` as invalid.
3. Find the first valid frame within ±20 cents, followed by ≥ 50 ms
   of valid frames also within ±20 cents.
4. Return that frame's time minus note-on time, minus PDC.

Returns `std::optional<double>`; absence flags the cell as
`pitch_unstable`.

### 7.4 Recommendations (`analysis/Recommend.{cpp,h}`)

Same policy as Python `analysis.recommend`: pick the type's
defining metric, take the median across cells, round to the nearest
millisecond, negate, and store as `recommended_track_delay_ms`.
Compute per-velocity medians; if `max - min > velocity_spread_threshold_ms`
(default 10), also store `recommended_track_delay_ms_by_velocity`.
Write back via `io/YamlIO.h:saveAtomic` and never overwrite a
`chosen_track_delay_ms` already set by the audition page.

## 8. Audition (`audition/`)

The interactive piece. Architecture mirrors the Python
`audition.player` + `runners/audition_engine.py:AuditionEngineHolder`
collapsed into one process.

### 8.1 `AuditionEngineHolder`

Holds **one** `HostedPluginManager` slot for the lifetime of the
audition page. Articulation switches reuse the slot via
`unloadPlugin(id) + loadPlugin(desc, savedState)` only when the
patch path differs; for delay-only changes the engine is reused as
is. Paying the ~1 s plugin-load cost once instead of per slider
tweak is the whole point.

### 8.2 `PhraseRenderer`

Given `(articulation, phraseSpec, delayMs)`:

1. Build the click buffer at the device sample rate (single-cycle
   click on each beat, on a configurable channel — default right).
2. Build the MIDI events: each note-on scheduled at
   `beatTimeSamples - delaySamples`. If that goes negative, render
   `max(0, -delaySamples)` extra samples of pre-roll so events at
   negative times survive.
3. Drive the hosted instance the same way `OfflineRenderer` does
   (`setNonRealtime(true)`, block-by-block `processBlock`), into a
   mono plugin buffer.
4. Roll/zero-pad the plugin buffer so its time-zero aligns with the
   click buffer.
5. Combine into stereo (plugin left, click right by default;
   mixable via *Monitor → Mix*), normalise headroom, and hand to
   the player.

A 4-bar @ 90 BPM phrase is ~10 s of audio at 48 kHz (~960 KB mono
float32). Faster-than-realtime offline rendering through a typical
sample library completes well inside the 200 ms perceived-latency
budget; if a user reports lag, the *Sweep* mode pre-renders a grid
of delays so the LoopPlayer can switch between them in zero time.

### 8.3 `LoopPlayer`

A `juce::PositionableAudioSource` plugged into
`AudioTransportSource` plugged into `AudioSourcePlayer` plugged into
the `AudioDeviceManager`. The source holds a
`shared_ptr<juce::AudioBuffer<float>>` that it reads from, looping
by wrapping the read index. Buffer swaps are atomic: the renderer
publishes a new `shared_ptr` via `std::atomic_store`; the audio
callback `std::atomic_load`s before each block. The OLD buffer
keeps looping until the new one is published (under a 200 ms
debounce on the slider), so audio never gaps.

### 8.4 Debounce + cancellation

A `juce::Timer` armed for 200 ms after every slider change; on
fire, the renderer is invoked. If a render is already in flight, it
runs to completion (rather than being cancelled) — phrases are
short enough that interrupting them would cost more than letting
them finish. The next render uses the most recent slider value.

### 8.5 Save behaviour

On *Save chosen delay*, write `chosen_track_delay_ms` into the
articulation YAML through `io/YamlIO.h:saveAtomic` (preserving the
analyze-managed fields). The audition page prefers `chosen_*` over
`recommended_*` when both exist.

## 9. UI architecture

### 9.1 Shell

`AppShell` (a `juce::Component`) holds:

- a `SidebarComponent` on the left (step list with done/pending
  icons),
- a `juce::TabbedComponent` (or similar stacked-page widget) on the
  right that swaps between the eight pages.

The shell is constructed by:

- `PluginEditor` (when running as VST3, embedded in the host's plugin
  window),
- `StandaloneApp::MainWindow` (when running as a standalone app,
  embedded in a top-level `DocumentWindow`).

The shell is identical in both cases. The only difference is the
window chrome.

### 9.2 Threading

| Step                | Where it runs                                     |
|---------------------|---------------------------------------------------|
| Plugin scan         | `PluginScanner` background thread, callbacks via `MessageManager::callAsync` |
| Configure           | Plugin instance + editor on the message thread    |
| Sanity check render | Worker `juce::Thread`, results posted back via `AsyncUpdater` |
| Measurement         | Worker `juce::Thread`, progress via `juce::ChangeBroadcaster` |
| Analyze             | Worker `juce::Thread`                             |
| Audition render     | Worker `juce::Thread` (debounced)                 |
| Audition playback   | Audio device thread (managed by `AudioDeviceManager`) |

Hosting `AudioPluginInstance::createEditor()` on macOS requires the
*main* thread (Cocoa main-thread-only APIs deep inside JUCE). All
plugin lifecycle (`createPluginInstance`, `setStateInformation`,
`createEditor`) happens on the message thread; only `processBlock`
runs off the message thread (on either a worker thread for
measurement / sanity / phrase render, or the audio device thread for
audition playback).

### 9.3 Page → engine wiring

Every page holds a reference to `Project&` and the relevant engine
classes. Pages never own threads themselves — they hand work off to
helper classes (`Pipeline`, `AuditionEngineHolder`, `PluginScanner`)
that own the thread and post results back via JUCE's
`ChangeBroadcaster` / `AsyncUpdater` / `Thread::Listener`.

The **articulations form** loads through `io/YamlIO.h:load` and
saves through `io/YamlIO.h:saveAtomic`. The form treats
analyze-managed fields as read-only (see §5).

### 9.4 Custom plot widgets

`RmsCurveComponent` and `PitchCurveComponent` are
`juce::Component`s that paint a single time series with grid lines
and threshold markers in `paint()`. `SmallMultiplesGrid` is a
`Viewport` containing a `Component` that lays out N curve panels.
Click handling per panel emits a `panelClicked(cellId)` callback the
page wires up to phrase playback through the audition engine
(reusing `LoopPlayer`).

There is no charting library. Custom paint is enough at this scale
(a typical run produces tens of panels, each a few hundred sample
points after decimation).

## 10. Measurement timing reference

Same convention as Python: `t = 0` is the sample index of the
*measurement* note-on within the rendered buffer, after subtracting
`AudioPluginInstance::getLatencySamples()`. The prefix is rendered
earlier and discarded. The measurement note-on is scheduled at a
known sample offset (default 100 ms in at 48 kHz) so we have
headroom to detect pre-attack noise.

Block size defaults to 64 samples (overridable per plugin in the
plugin YAML); plugins that misbehave at very small block sizes can
be bumped to 128 or 256 in their YAML.

## 11. Failure modes

| Failure                          | Detection                                  | Action                                              |
|----------------------------------|--------------------------------------------|-----------------------------------------------------|
| Plugin produces no output        | RMS of full render < −80 dBFS              | Mark cell `failed: silent`, continue                |
| Pitch never arrives in window    | `ArrivalDetector` returns `nullopt`        | Mark cell `pitch_unstable`, keep raw audio          |
| Cold-vs-warm delta exceeds limit | `cold_*` − `*` > configured ms             | Flag in report, do not fail the run                 |
| State round-trip mismatch        | After-set RMS differs from before-get RMS  | Warn at configure time, ask user to re-snapshot     |
| Render fault / NaNs              | `juce::FloatVectorOperations::findMinAndMax` finds NaN | Retry once, then mark `failed: render_fault`        |
| Plugin throws / segfaults        | `try/catch` around `processBlock` (catches throws); per-instance crash flag | Mark cell `failed: plugin_crash`, surface UI banner, offer reload |
| User cancels mid-run             | Worker checks an `atomic<bool>` between cells | Finalise current cell, write manifest, exit cleanly |

(Genuine SIGSEGV inside the hosted plugin still crashes the
process; the v1 app does not subprocess hosting. If this becomes a
recurring problem, isolating measurement renders into a child
process — invoking the same binary with an internal `--render-cell`
flag via `StandaloneApp.cpp` — is the v2 escape hatch.)

## 12. Extension points

- **New articulation types:** subclass the `Strategy` interface in
  `measure/Strategies.h` and register in `STRATEGY_REGISTRY`. The
  articulation YAML's `type` field is the lookup key.
- **Alternative pitch detectors:** implement `PitchDetector` in
  `analysis/PitchDetector.h`. Selectable via plan-level
  `pitch_detector: yin | aubio` (only `yin` ships in v1).
- **Custom thresholds:** drop a `thresholds.yaml` in the project
  and select it on the analyze page. Re-runs only the analysis
  stage.
- **Custom sanity probes:** drop a new class under `check/` and
  register a button on `ChecksPage`.
- **Custom audition phrases:** register a phrase generator in
  `audition/Phrases.h:PHRASE_REGISTRY` keyed by name; or load from
  YAML in the project.
- **Custom recommendation policy:** subclass
  `analysis/Recommend.h:RecommendationPolicy` (default is
  median-of-defining-metric, rounded to ms).

## 13. Risks and mitigations

- **Plugin editor on macOS requires the main thread.** All plugin
  lifecycle stays on the message thread; only `processBlock` ever
  runs off-message, on a worker thread or the audio device thread.
- **State blobs are opaque.** A plugin update may invalidate stored
  state. Mitigation: record `plugin_version` (from
  `PluginDescription::version`) in the patch YAML; warn at load time
  if it differs from the live instance's version.
- **Round robin defeats reproducibility.** If a library randomises
  RR, repeated measurements differ. Mitigation: that's exactly why
  we measure `repetitions` cells and aggregate with median + IQR;
  the RR probe surfaces this up front.
- **Built-in reverb confounds RMS.** Mitigation: the report shows
  the RMS curve; threshold-based metrics are computed on the dry
  signal where possible. We do not auto-detect reverb; the user
  disables it during configuration.
- **Audition re-render lag.** If the user's machine is slow or the
  plugin is heavy, the perceived gap between keypress and audible
  change exceeds 200 ms. Mitigation: *Sweep* mode pre-renders a
  delay grid into per-buffer slots and switches between them in
  zero time. The status bar shows a *rendering…* indicator.
- **Audio device contention.** `AudioDeviceManager` defaults to the
  system output. The audition page exposes a device picker
  (`juce::AudioDeviceSelectorComponent`) and surfaces a clear error
  if open fails.
- **YAML write-back loses comments.** yaml-cpp's emitter does not
  preserve source comments / ordering the way `ruamel.yaml` did in
  the Python project. Mitigation for v1: only the analyze and
  audition write-back paths mutate user-edited files, and they
  touch a small fixed set of keys; users who hand-edit get a
  reformatted file but never a wrong file. v2 option: a custom
  emitter, or moving to a file-per-key sidecar layout.
- **Plugin crashes during measurement.** A genuine SIGSEGV will
  kill the app and lose the run-in-progress. The pipeline flushes
  per cell, so re-launch + resume picks up where it stopped.
  Subprocess isolation is a v2 escape hatch (see §11).
- **YIN accuracy on real-world legato.** Untested at scale yet.
  Mitigation: the `PitchDetector` interface is designed for swap-in
  replacements; tracked as PRD Open Question Q4. If the in-tree YIN
  underperforms, the next step is to bundle `aubio`.

## 14. Build, test, distribute

- `cmake -B build -G "Ninja Multi-Config"`,
  `cmake --build build --config Release`.
- `ctest --test-dir build` for unit + integration tests. Integration
  tests load a small open-source plugin (Surge XT) bundled in the
  test fixtures so CI can run end-to-end without proprietary
  libraries.
- `cmake --install build --config Release` produces:
  - `VST Delay Estimator.app` (standalone .app bundle) on macOS,
  - `VST Delay Estimator.vst3` (VST3 bundle).
  Both end up under `build/VSTDelayEstimator_artefacts/Release/`.
- No code signing / notarisation pipeline in v1. The user runs
  unsigned builds locally, or signs them with their own developer
  certificate.
- A README documents the build steps and the bundled Surge XT test
  fixture.
