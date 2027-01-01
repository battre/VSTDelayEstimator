# VST Delay Estimator

A measurement and audition tool that figures out the correct *track delay*
for each articulation of a sampled instrument plugin, so what your DAW
plays back lands in time with the click.

Note: This is an exploration. The UI is by no means perfect or easy to
understand.

Ships as a **macOS / Windows Standalone app**, a **VST3 plugin**, and a
headless **`vstdelayest-cli`** batch runner.

A walkthrough of every tab + an interactive reference for each onset
detector lives in [`docs/index.html`](docs/index.html) — open it in a
browser after cloning; no build step required.

## Workflow

The app drives you through seven steps:

1. **Configure** — pick a VST3 / AU instrument plugin and load a patch.
2. **Articulations** — describe each articulation: keyswitch prefix, playable
   range, type (short / sustain / legato).
3. **Checks** — sanity-check the patch with a metronome, an adaptive
   round-robin probe (renders a discarded warmup hit, sends the keyswitch
   prefix once before the first hit so plugins that reset RRs on
   keyswitch—such as SINE Player—advance naturally, uses a 900 ms tail and
   400 ms peak-anchored FFT comparison window for high-latency libraries,
   renders up to 12 hits, stops after 4 strikes, and writes `count` +
   `cyclic / random / inconclusive` ordering to a `round_robin:` block in the
   articulation YAML), and a prefix-silence detection.
4. **Plan** — define a measurement plan (which articulations × which
   velocities × how many repetitions). During CLI probing, sparse
   articulations (e.g. `RR = 1` sustains) automatically densify their pitch
   step (down to every semitone) to aim for ≥ 50 samples per articulation.
5. **Measure** — render every cell of the plan offline through the hosted
   plugin and capture per-cell features (time-to-peak, time-to-90 %-sustain,
   pitch arrival, release time).
6. **Analyze** — aggregate per-articulation latency statistics (median, IQR,
   per-velocity spread) and write the recommended `track_delay_ms` back
   into each articulation's YAML.
7. **Audition** — listen to one articulation against a click while dragging
   a delay slider in 0.5 ms increments; save the chosen delay back to the
   YAML when it sounds right.

Articulation, plan, and run state are stored as plain YAML inside a project
directory you choose, so everything is version-controllable and editable
by hand.

## Multi-Library Batch Measurement

To measure dozens or hundreds of instruments unattended overnight, use the
declarative **`batch_plan.yaml`** workflow with **`vstdelayest-cli`** and the
GUI's **Capture Sprint**:

- **Headless CLI (`vstdelayest-cli`)** — runs every instrument in an isolated
  child process with a per-instrument watchdog timeout so a misbehaving plugin
  cannot abort an overnight sweep, atomically updating `batch_plan.yaml`,
  per-instrument `latest_summary.yaml`, and `master_report.html`:

  ```bash
  vstdelayest-cli validate batch_plan.yaml
  vstdelayest-cli run-one <project-dir> [--plan batch_plan.yaml --id <id>] [--dry-run] [--no-probe]
  vstdelayest-cli run-batch batch_plan.yaml [--max-priority N] [--retry-failed] [--force] \
                            [--timeout-min M] [--only id1,id2] [--dry-run] \
                            [--no-probe] [--cli-bin <path>]
  vstdelayest-cli report batch_plan.yaml [--out master_report.html]
  vstdelayest-cli reanalyze batch_plan.yaml [--only id1,id2] [--force] [--out master_report.html]
  vstdelayest-cli suggest batch_plan.yaml [--only id1,id2] [--apply-safe]
  ```

- **Expression map import & sampling profiles** — imports articulations,
  keyswitches, CCs, and program changes from both **Cubase `.expressionmap`**
  and **Logic Pro `.plist`** articulation sets (with `articulation_include` /
  `articulation_exclude` filters, `cc1_off_for_shorts`, and `{ 2, 5, 7 }`
  default legato intervals).  Choose from built-in **`Full`**, **`Balanced`**,
  and **`Survey (fast)`** sampling profiles or define named custom profiles in
  `batch_plan.yaml` (`profiles:`), user-global `profiles.yaml`, or Capture
  Sprint's **`Edit…`** Manage Profiles dialog (also selectable in the GUI's
  *Import Expr. Map…* dialog).
- **Velocity- & CC1-zone probing (`VelocityZoneProber`, `Cc1ZoneProber`)** —
  optionally sweeps 13 velocities (starting at `3` to catch ultra-low `1–5`
  glissando/portamento zones) across 3 pitch pairs (low, mid, and high thirds
  of the playable range, recording `points[].pair_delays_ms`) for Legato
  articulations (plus adaptive velocity probing for Short/Sustain), saving
  `velocity_zones.yaml`. On `Legato` and `Sustain` articulations (unless CC1
  is disabled with `-1`) as well as any multi-CC1 sweep, `vstdelayest-cli`
  also runs an RR-cycle-aligned 3-stage adaptive **CC1-zone probe**
  (paired-pitch gate → 11-point sweep filtering out muted/near-Niente CC1
  points whose peak or Legato Note-1 pre-transition level sits below
  `−62 dBFS` or more than `26 dB` below the loudest CC1 on that pitch → BIC
  model selection → binary-search boundary refinement): discrete zones set
  `cc1` to the detected zone midpoints (clamped to audible CC1 values), a
  continuous linear ramp expands a single-CC1 default to `[32, 80, 120]`,
  and flat patches stay untouched (zero extra cells). Detected profiles are
  saved to `cc1_zones.yaml`; `CC1-dependent` badges, overview sub-rows, and
  `cc1_layers` in `summary.yaml` / `master_report.html` are emitted only
  when full-scale measurements confirm statistically distinct CC1 layers
  (disjoint 95 % CIs, gap ≥ 15 ms, and non-overlapping IQR half-ranges,
  evaluated within each velocity tier when multiple velocities are present).
- **Legato-transition round-robin probing & adaptive repetitions** — for
  Legato articulations, `vstdelayest-cli` runs both the Note-1 attack RR probe
  (`round_robin`) and a two-note overlapping transition RR probe
  (`round_robin_transition`), sizing legato repetitions from the transition
  probe. On `smart`, `balanced`, and `survey` profiles (or whenever
  `adaptive_repetitions: true`), the measurement pipeline runs an 8-burst
  pilot per articulation; if all pilot bursts produce identical onsets
  (`< 0.5 ms` spread), later repetitions are pruned (`status: pruned` in
  `manifest.yaml`) with automatic 2-rep spot checks every 10th burst that
  revert to full repetitions if any variation appears. State persists in
  `<runDir>/adaptive_repetitions.yaml` for crash-safe resumption and is
  summarized in `summary.yaml` and `report.html`. On `smart` (or any custom
  profile with `smart_pruning: true`), wide multi-zone articulations also drop
  per-cell warmups (relying on 1 automatic warmup hit per articulation plus
  auto-retry on silent cells, while keeping RR probing's own warmups intact),
  cap redundant repetitions (`<= 4` unconditionally, `<= 2` at `>= 30` unique
  cells per velocity, `<= 1` at `>= 80`), and gently coarsen `range.step` if
  cells still exceed 800 (preserving `>= 10` anchor pitches), keeping `full`
  strictly exhaustive.
- **Adaptive Legato note-2 hold (`hold_second_ms`)** — configurable on
  `legato.hold_second_ms` (default `2000 ms`, range `500–10000 ms`). During
  CLI probing, `vstdelayest-cli` renders one worst-case legato transition
  (slowest velocity + wide leap) with a generous 4.5 s hold and sizes
  `hold_second_ms = clamp(ceil_100(onset + 800 ms), 1000, 4500)` — cutting
  render time by ~15–25 % on fast/normal legatos while preventing truncation
  on slow portamentos and glissandos.
- **Stratified analysis, distinct velocity zones & automated suggestions (`report.html`)** —
  analysis deduplicates identical repetition groups (`≥ 90 %` identical,
  `≥ 3` groups) so CIs and outlier lists reflect unique observations, filters
  outliers within homogeneous strata (`velocity × interval` for Legato,
  `velocity × CC1` for multi-CC1, or `velocity`), and compares velocity zones
  against the primary (widest) zone. When a zone behaves like a distinct
  transition type (e.g., portamento at v1–4), it is excluded from the headline
  delay (shown with a `zone v<min>–<max>` badge and `(pooled ...)` reference).
  An automated **Suggestions** engine (rules S1–S7: redundant repetitions,
  distinct/differing velocity zones, more consistent candidate detectors,
  disagreement/outlier cells to inspect, velocity-probe mismatches, and
  interval-scaling portamentos) surfaces findings in `summary.yaml`, per-articulation
  `report.html` drilldowns, `master_report.html`, and `vstdelayest-cli suggest`
  (`--apply-safe` applies safe `repetitions: 1` reductions). Self-contained
  offline `report.html` files also include the one-glance **DAW Cheatsheet**,
  **paired Legato Summary**, **Velocity zones** table, **velocity- & CC1-stratified
  drilldowns**, velocity/CC1 step-charts, and live **Search / Type / Hide CS**
  filters.
- **Patch loaders** — supports previously saved project patches
  (`saved_patch`, i.e. `plugin.yaml` + `patch.yaml`), Steinberg
  **`.vstpreset`** files (`vstpreset`), Kontakt patches
  (`kontakt_nki_dnd`: automated macOS drag-and-drop for `.nki` / `.nkm`, and
  headless `PCHK` loading for `.nksn` / `.nksf`), and **EastWest Opus `.oib`**
  instruments (`opus_oib`: 100% headless GZIP/JSON wrapping with automatic
  built-in reverb bypass unless `disable_reverb: false`).
- **One-Window Capture Sprint** — for engines without portable preset loading
  (e.g. SINE Player, Spitfire dedicated plugins) or Kontakt/Opus patches
  needing custom snapshots or UI tweaks before measurement, mark entries with
  `loader: needs_manual_prep` and `status: needs_prep` in `batch_plan.yaml`.
  Open the Standalone app and click **`WelcomePage` → `Capture Sprint…`**, load
  your `batch_plan.yaml`, toggle which articulations to measure or adjust
  their types in the compact **Articulations** table, dial in each patch
  following its `setup_notes`, and press **`⌘S` / `Ctrl+S`** — Capture Sprint
  saves the full modified plugin state (`plugin.yaml` + `patch.yaml`), flips
  the entry to `loader: saved_patch` + `status: pending`, and auto-advances to
  the next instrument so `vstdelayest-cli run-batch` can measure the entire
  batch unattended.
- **Master Studio Dashboard (`master_report.html`)** — self-contained offline
  HTML dashboard aggregating every instrument and articulation across three
  tabs: **All Measurements** (clean, rounded per-instrument delay cards with
  velocity/CC1 zone bounds like `v46 (1–91): -174 ms`, column-header hover
  tooltips, search/filters, and CSV export), **Measurement Details** (full
  precision, detector names, status, sortable **Suggestions** count with title
  tooltips, and triage flags), and **Needs Attention** (exception triage
  including `Warn` suggestions at WARN and `Suggest` suggestions at FYI, with
  a **Warning level** selector: `WARN & ERROR` by default, `ERROR only`, or
  `All (incl. FYI)`).
- **Exporting HTML-only reports for sharing (`scripts/export_html_reports.py`)** —
  copies only `master_report.html` and the per-instrument `report.html` files it
  links to from one or more batch directories into a clean output folder,
  excluding all audio samples (`.wav`), expression maps, patches, and YAML
  files, stripping local parent directory paths from embedded metadata, and
  generating a top-level `index.html`:

  ```bash
  # Export one or more batch directories (incremental; keeps existing exports):
  python3 scripts/export_html_reports.py -o ./exported-reports \
    /path/to/batch-1 /path/to/batch-2

  # Rebuild index.html after dropping in another user's exported HTML folder:
  python3 scripts/export_html_reports.py -o ./exported-reports
  ```

  `index.html` is always built by scanning all exported report folders present
  in `-o`, extracting library names and instrument/articulation counts directly
  from the HTML files (no samples or YAML required). Optional flags: `--clean`
  (wipe output folder first), `--all-runs` (include older unlinked run
  reports), `--no-index` (skip `index.html`), and `--keep-paths` (copy HTML
  verbatim without stripping local path prefixes). Requires only Python 3's
  standard library.
- **Cleaning up partial or outdated runs (`scripts/cleanup_runs.py`)** —
  scans one or more batch or project directories, identifies the active run
  referenced by `master_report.html` / `batch_plan.yaml` / `latest_summary.yaml`,
  prints a concise per-run summary (reason, file count, size), and asks for
  confirmation before deleting leftover partial or superseded run folders
  (skipping runs modified in the last 10 minutes by default):

  ```bash
  python3 scripts/cleanup_runs.py /path/to/batch-1 /path/to/batch-2
  ```

  Optional flags: `--dry-run`, `--partial-only`, `--outdated-only`,
  `--min-age-min N`, and `-y` / `--yes`.
- **Deleting recorded `.wav` samples (`scripts/delete_samples.py`)** —
  removes `.wav` files under `runs/<run_id>/audio/` across one or more batch,
  project, or run directories after a per-run summary and confirmation prompt,
  while preserving `features/`, `manifest.yaml`, `velocity_zones.yaml`,
  `report.html`, `latest_summary.yaml`, and `master_report.html` so reports
  can still be viewed and regenerated (`vstdelayest-cli report` and
  `reanalyze` without `--force`):

  ```bash
  python3 scripts/delete_samples.py /path/to/batch-1 /path/to/batch-2
  ```

  Optional flags: `--dry-run`, `--min-age-min N` (default `10`), and `-y` / `--yes`.
- **Resumable multi-library re-measurement (`scripts/remeasure_all.sh`)** —
  queues multiple batch directories into a TSV state file (`remeasure_todo.tsv`),
  cleans each library's generated outputs just-in-time right before re-measuring
  it (preserving `batch_plan.yaml`, `ExpressionMaps/`, captured `patches/`, and
  single-articulation definitions), checks free disk space (`--min-free-gb`,
  default `50`), and supports clean mid-library resumption via `--resume`:

  ```bash
  # Start a fresh queue (add --delete-samples to purge WAVs after each library):
  ./scripts/remeasure_all.sh /path/to/batch-1 /path/to/batch-2

  # Resume after an interruption or after freeing disk space:
  ./scripts/remeasure_all.sh --resume
  ```
- **Bundled LLM Skill** — [`skills/batch-measurement/SKILL.md`](skills/batch-measurement/SKILL.md)
  guides an AI coding assistant through local library discovery, 4-tier
  prioritization, `batch_plan.yaml` generation, and a 1-page Morning QA
  Briefing after overnight runs.

## Quality Review App (`VstDelayDemonstrator`)

`VstDelayDemonstrator` is a companion JUCE GUI app for spot-checking measured
onset quality across one or more batch directories. It samples uniformly across
all measured `(instrument, articulation, role)` entries (`Short`, `Sustain`,
`Legato Attack`, `Legato Transition`) and plays them continuously so you can
audit your measurements by ear and flag anything suspicious into
`to_review.yaml`.

### Modes

- **Mode 1 (`--mode 1`, Cell Viewer replay — default):** Instantly replays
  recorded cell `.wav` files (no VST loading) inside the embedded 3-lane Cell
  Viewer (waveform, YIN pitch, active detector trace), drawing both the
  individual cell's detected onset (solid yellow) and the layer-aware
  aggregated recommendation (dashed cyan). Click lands on the individual cell's
  detected onset by default, with a one-click toggle to the layer-aware
  aggregated delay.
- **Mode 2 (`--mode 2`, Scale Audition):** Pre-renders random batches offline
  (default 20 tuples per batch, reusing plugins within a batch) and plays
  `Scale (non-legato)` for Short / Sustain / Legato Attack and `Scale (legato)`
  for Legato Transition against a 4-beat count-in and beat clicks, using each
  articulation's layer-aware recommended delay and an automatically chosen note
  speed (`Quarters`, `Halves`, or `Wholes`).

### Controls & Keyboard Shortcuts

- **`Space`** — Pause / Resume
- **`R`** / **Repeat ∞** — Toggle infinite repeat vs. auto-advance
- **`←` / `→`** / **Prev / Next** — Step back through the last 10 tuples or skip forward
- **`1` / `2` / `3`** / **Early / Good / Late** — Mutually-exclusive timing verdict toggle (press the active button again to clear); upserts/removes the tuple's rating in `timing_ratings.yaml`
- **`F`** / **Flag for Review** — Pause playback, enter a comment, and append the entry to `to_review.yaml` along with a PNG screenshot of the window and (in Mode 2) 24-bit `_mix.wav` / `_dry.wav` files in `to_review_artifacts/`

### Command-Line Options

```bash
VstDelayDemonstrator [options] <batch-dir-or-yaml> [...]
```

| Option | Default | Description |
| --- | --- | --- |
| `--mode <1\|2>` | `1` | `1` = Cell Viewer replay, `2` = Scale Audition |
| `--repeats <N>` | `3` (Mode 1), `2` (Mode 2) | Repetitions per tuple before auto-advancing (`1..100`) |
| `--batch-size <N>` | `20` | Mode 2 offline pre-render batch size (`1..200`) |
| `--bpm <B>` | `92` | Mode 2 tempo in BPM (`30..240`) |
| `--click <cell\|aggregate>` | `cell` | Initial Mode 1 click target (`cell` = cell's detected onset, `aggregate` = layer-aware recommendation) |
| `--roles <csv>` | *(all)* | Comma-separated role filter: `short`, `sustain`, `legato-attack`, `legato-transition`, or `legato` (both legato roles) |
| `--tier <all\|core\|specialized>` | `all` | Filter by articulation tier: `core` (sustains, legatos, staccatos, spiccatos, marcatos, pizzicatos, sforzandos, etc.) or `specialized` (clusters, FX, rips, crescendos, swells, flutters, trills, glissandos, phrases/words, rhythmic repetitions, percussion) |
| `--filter <text>` | *(none)* | Case-insensitive substring filter matched against library, instrument, and articulation names |
| `--review-file <path>` | `./to_review.yaml` | Output YAML file for flagged measurements |
| `--ratings-file <path>` | `./timing_ratings.yaml` | Output YAML file for `Early` / `Good` / `Late` timing verdicts |
| `--seed <N>` | `0` (random) | Optional RNG seed for reproducible sequences |

### Examples

```bash
# Mode 1: spot-check core sustains and legato transitions across all libraries
./build-release/VstDelayDemonstrator_artefacts/Release/VstDelayDemonstrator.app/Contents/MacOS/VstDelayDemonstrator \
  --mode 1 --tier core --roles sustain,legato-transition \
  ~/tmp/Audio\ Imperia\ * ~/tmp/EW* ~/tmp/Cinematic\ Studio\ *

# Mode 2: audition core articulations in batches of 20
./build-release/VstDelayDemonstrator_artefacts/Release/VstDelayDemonstrator.app/Contents/MacOS/VstDelayDemonstrator \
  --mode 2 --tier core --batch-size 20 --bpm 92 \
  ~/tmp/EW* /Volumes/SSD_B/measurements/Orchestral*

# Reproduce a specific articulation
./build-release/VstDelayDemonstrator_artefacts/Release/VstDelayDemonstrator.app/Contents/MacOS/VstDelayDemonstrator \
  --mode 2 --batch-size 1 --filter "Upbeats double" \
  /Volumes/SSD_B/measurements/Orchestral*
```

## Build from source

The app and VST3 plugin are built from this repository on your own machine.
Pre-built binaries are not distributed yet, so you'll need a working C++
toolchain.  Follow the section that matches your operating system.

JUCE 9.0.6, yaml-cpp 0.8.0, and GoogleTest 1.14.0 are downloaded
automatically by CMake (via CPM) the first time you configure the project —
you do not need to install them yourself.

The build produces four artefacts:

- A **Standalone app** you can launch directly.
- A **VST3 plugin** you can also load inside any VST3-compatible DAW
  (Reaper, Cubase, Studio One, Ableton Live 11+, FL Studio, etc.).
- A headless **`vstdelayest-cli`** executable for automated single-project and
  multi-library batch runs.
- A standalone **`VstDelayDemonstrator`** GUI app for randomized onset quality
  review across measured batch directories.

### macOS

Supported: macOS 11 Big Sur or newer, Apple Silicon or Intel.  Builds a
universal binary (works on both architectures regardless of which Mac you
build on).

**1. Install Xcode command-line tools.**  Open *Terminal* and run:

```bash
xcode-select --install
```

A dialog will offer to install the tools (~1 GB).  Accept it and wait
for it to finish.  This gives you Apple's `clang` compiler and the
linker.  You do **not** need the full Xcode app from the App Store.

**2. Install CMake and Ninja.**  The easiest path is [Homebrew](https://brew.sh):

```bash
# Install Homebrew once if you don't already have it (skip if you do):
/bin/bash -c "$(curl -fsSL https://raw.githubusercontent.com/Homebrew/install/HEAD/install.sh)"

# Then install the two build tools:
brew install cmake ninja
```

Alternatively, download CMake from <https://cmake.org/download/> (pick
the macOS *.dmg* installer and let it add itself to your PATH) and
install Ninja from <https://github.com/ninja-build/ninja/releases>
(unzip the binary somewhere on your PATH like `/usr/local/bin`).

Verify both are visible to your shell:

```bash
cmake --version    # expect 3.25 or higher
ninja --version    # any recent version is fine
```

**3. Clone the repository.**

```bash
git clone https://github.com/battre/VSTDelayEstimator.git
cd VSTDelayEstimator
```

**4. Configure and build.**  From the project root:

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

*(Note: with the single-config Ninja generator, the build type is fixed at
configure time by `-DCMAKE_BUILD_TYPE=Release` or `Debug`; passing
`--config Release` to `cmake --build` does not switch a Debug build tree to
Release.)*

The first configure step (`cmake -S . -B build …`) downloads JUCE,
yaml-cpp, and GoogleTest into `libs/` — expect ~5 minutes the first
time, much faster on subsequent runs.  The build step takes another
2–10 minutes depending on your Mac.

**5. Find the artefacts.**  After a successful Release build (replace
`Release` with `Debug` if you configured with `-DCMAKE_BUILD_TYPE=Debug`):

- `build/VSTDelayEstimator_artefacts/Release/Standalone/VST Delay Estimator.app` —
  double-click to launch (or run from Terminal via
  `./build/VSTDelayEstimator_artefacts/Release/Standalone/VST\ Delay\ Estimator.app/Contents/MacOS/VST\ Delay\ Estimator`).
- `build/VSTDelayEstimator_artefacts/Release/VST3/VST Delay Estimator.vst3` —
  the plugin (ad-hoc signed during build).
- `build/cli/vstdelayest-cli` (or `build-release/cli/vstdelayest-cli` if you
  configure a separate Release tree via `cmake -S . -B build-release -G Ninja -DCMAKE_BUILD_TYPE=Release`) —
  the headless CLI & batch runner.

**6. Install the VST3 (optional).**  To use the plugin inside a DAW,
copy it into the user VST3 folder:

```bash
mkdir -p ~/Library/Audio/Plug-Ins/VST3
cp -R "build/VSTDelayEstimator_artefacts/Release/VST3/VST Delay Estimator.vst3" \
      ~/Library/Audio/Plug-Ins/VST3/
```

Rescan plugins inside your DAW and *VST Delay Estimator* will appear
under the manufacturer name *VSTDelayEstimator*.

**Note on Gatekeeper:** because the app is ad-hoc signed (not notarised),
macOS may warn the first time you open the Standalone app.  Right-click
the `.app` → *Open* → *Open* in the dialog to bypass the warning once;
subsequent launches just work.

### Windows

Supported: Windows 10 or newer, 64-bit.

**1. Install Visual Studio Build Tools.**  Download the *Build Tools for
Visual Studio 2022* installer from
<https://visualstudio.microsoft.com/downloads/> (scroll down to *Tools
for Visual Studio* → *Build Tools for Visual Studio 2022*; the free
Community edition of Visual Studio itself works too).

Run the installer and tick the **"Desktop development with C++"**
workload.  Make sure these individual components are selected:

- *MSVC v143 – VS 2022 C++ x64/x86 build tools* (or newer)
- *Windows 11 SDK* (or *Windows 10 SDK*)
- *C++ CMake tools for Windows*

This takes ~7 GB.  You don't need the full Visual Studio IDE — Build
Tools alone is enough.

**2. Install Git.**  If you don't already have it, get *Git for Windows*
from <https://git-scm.com/download/win> and accept the defaults.

**3. Verify the install.**  Open *Developer Command Prompt for VS 2022*
from the Start menu (this preconfigures the compiler env vars) and run:

```cmd
cmake --version    :: expect 3.25 or higher; comes with the CMake tools component
cl                 :: should print "Microsoft (R) C/C++ Optimizing Compiler"
```

If `cmake` isn't found, install it separately from
<https://cmake.org/download/> and re-open the Developer Command Prompt.

**4. Clone the repository.**

```cmd
git clone https://github.com/battre/VSTDelayEstimator.git
cd VSTDelayEstimator
```

**5. Configure and build.**  From the *Developer Command Prompt*, in
the project root:

```cmd
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
```

Substitute *"Visual Studio 17 2022"* with your installed VS version if
different.  The first configure downloads JUCE, yaml-cpp, and
GoogleTest into `libs/` — expect ~5–10 minutes the first time.  The
build step takes another 5–15 minutes.

If you prefer the Ninja generator (faster incremental builds), install
Ninja from <https://github.com/ninja-build/ninja/releases>, place
`ninja.exe` somewhere on your PATH, and replace the configure line with:

```cmd
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
```

**6. Find the artefacts.**  After a successful build:

- `build\VSTDelayEstimator_artefacts\Release\Standalone\VST Delay Estimator.exe` —
  double-click to launch.
- `build\VSTDelayEstimator_artefacts\Release\VST3\VST Delay Estimator.vst3` —
  the plugin folder.
- `build\cli\Release\vstdelayest-cli.exe` (or `build\cli\vstdelayest-cli.exe`
  with Ninja) — the headless CLI & batch runner.

(With Ninja, configure with `-DCMAKE_BUILD_TYPE=Release` — artefacts still
land under `Release\` when `CMAKE_BUILD_TYPE` is set, or `Debug\` for a Debug
build.)

**7. Install the VST3 (optional).**  CMake on Windows automatically
copies the built VST3 into your user VST3 folder
(`%LOCALAPPDATA%\Programs\Common\VST3`) so most DAWs pick it up
without an extra step.  Rescan plugins in your DAW; *VST Delay
Estimator* will appear under *VSTDelayEstimator*.

If your DAW scans the system folder instead, copy it manually:

```cmd
xcopy /E /I /Y "build\VSTDelayEstimator_artefacts\Release\VST3\VST Delay Estimator.vst3" ^
               "%CommonProgramFiles%\VST3\VST Delay Estimator.vst3"
```

**Note on SmartScreen:** the executable is not code-signed, so Windows
Defender SmartScreen may show a *"Windows protected your PC"* warning
the first time you run the Standalone.  Click *More info* → *Run
anyway* to launch it; the warning won't reappear afterwards.

### Updating to a newer revision

After pulling new commits, rebuild with:

```bash
cmake --build build --config Release
```

*(For single-config Ninja builds, `cmake --build build` rebuilds whichever
`CMAKE_BUILD_TYPE` you configured.)*

You only need to re-run `cmake -S . -B build …` if the build files in
the repo changed (CMakeLists.txt, etc.) — CMake will detect that
automatically on the next build and reconfigure as needed.

## Test

```bash
ctest --test-dir build --output-on-failure
```

Most tests are pure unit tests and run on every commit.  A handful of
*integration* tests rely on a real third-party plugin (Surge XT is the
canonical reference) and are skipped unless you point the test runner at
one:

```bash
VSTDELAYEST_TEST_PLUGIN=/Library/Audio/Plug-Ins/VST3/Surge\ XT.vst3 \
  ctest --test-dir build --output-on-failure
```

The integration tests load the supplied plugin out-of-process, render a
short MIDI buffer through it, and verify the offline-renderer / hosting /
pipeline glue end-to-end.

## Project layout

- `audio_plugin/` — the engine module (JUCE module). Schemas, hosting,
  measurement pipeline, analysis, audition, all UI pages.  Shared between
  the Standalone target, the VST3 target, and `vstdelayest-cli`.
- `cli/` — the headless `vstdelayest-cli` runner and crash-proof batch
  orchestrator.
- `src/` — the JUCE plugin client glue: `PluginProcessor`, `PluginEditor`,
  `StandaloneApp`.
- `skills/batch-measurement/` — repo-bundled LLM skill (`SKILL.md`) for
  multi-library batch setup and Morning QA briefings.
- `scripts/` — helper scripts (`export_html_reports.py` for shareable
  HTML-only report bundles, `cleanup_runs.py` for removing partial or outdated
  run folders, `delete_samples.py` for freeing disk space by removing `.wav`
  recordings while keeping features and reports).
- `test/` — GoogleTest suite, mirroring the `audio_plugin/` subdirectory
  structure.
- `cmake/` — CompilerWarnings + CPM bootstrap.
- `libs/` — vendor source pulled in by CPM (JUCE, yaml-cpp, googletest).
- `assets/` — application icons (`icon_1024.png`, `icon_256.png`).

## Plugin hosting

The hosted instrument runs **inside the same process** as the app.  When
no measurement is active, `PluginProcessor::processBlock` continuously
drives every hosted plugin so scripted libraries (Kontakt + CSS Strings,
Pianoteq, etc.) keep their UI alive and the user can hear what the patch
is doing.  The offline renderer takes an exclusive lock for the duration
of a measurement run.

Plugin scanning runs **out-of-process** in a long-lived JUCE
`ChildProcessCoordinator` / `ChildProcessWorker` pair so a misbehaving
plugin DLL cannot crash the main app.  The worker dispatches the actual
`findAllTypesForFile` call to its message thread, which is required for
Cocoa-touching plugins.

## Choosing an articulation type

Each articulation is measured with one of four strategies, which differ in
both **how the MIDI note is played** and **how the onset is detected**:

| Type | MIDI hold | Default detector | Needs steady pitch? | Needs steady loudness plateau? | Best used for |
|------|-----------|------------------|---------------------|--------------------------------|---------------|
| **Short** | 100 ms (+1 s tail) | `early_peak_threshold` (−10 dB below 150 ms early peak) | No | No | Staccato, spiccato, pizzicato, marcato, sforzando, stabs (including *Stabs Long*), upbeats, half-note-down, clusters, rips, playable runs, and one-shot swells / crescendos / glissandi / Shepard tones. |
| **Sustain** | 3,000 ms (+0.6 s rel) | `early_peak_threshold` (−10 dB below 150 ms early peak) | No *(YIN is info-only)* | No | Longs, sustains, sustained chords (*Chords Major/Minor/Open*), tremolos, trills (1-note), harmonics, piano, organ, and **note-off-gated** swells/crescendos that cut off if released after 100 ms. |
| **Legato** | 2-note overlap (250 ms) | `targeted_spectral_flux` (harmonic flux + balance-confirmed template-progress gate) | No *(YIN is info-only)* | No | Monophonic 2-note slurred / bowed / crossfaded / portamento / glissando transitions. |
| **Trill** | 2-note simultaneous hold | `early_peak_threshold` | No | No | Libraries that require holding two keys (e.g., C + D) simultaneously to trigger a trill (auto-detected during range probing). |

**Practical tips:**
- **Sustained chords** work cleanly as **Sustain** because `early_peak_threshold` tracks the amplitude envelope rather than a single monophonic pitch.
- **Slow swells / crescendos** default to **Sustain** on expression-map import so the 3-second hold lets note-off-gated swells finish blooming instead of cutting off after 100 ms. Inside `early_peak_threshold`, a smooth `+12 dB` global-peak knee keeps normal sustains anchored to their first-second attack while raising the emergence floor on multi-second crescendos. For one-shot sweeping gestures (glissandi, runs, clusters, rips, Shepard tones) that don't gate on Note-Off, **Short** is still preferred (shorter render time); switch to **Sustain** if a library cuts off when released after 100 ms (visible as silent cells in *Needs Attention*), or uncheck slow swells/FX in Capture Sprint if you don't need negative track delays for them.

## Onset detectors for short articulations

Short articulations (staccato, pizzicato, percussive hits) are measured
against a per-cell "perceptual onset" — the moment a listener would say
"the note happened" — rather than the loudest sample.  The measurement
pipeline runs **every** detector below on each recorded cell and
persists all results under `metrics.onset_ms.<name>` in
`<runDir>/features/<cellId>.yaml`, so the Analyze tab can switch
detectors (and tune parameters) without re-rendering.

The Analyze tab's *Short onset* combo + parameter sliders override the
detector live; *Run analysis* with an explicit pick writes that choice
back to the articulation YAML's `short_onset.kind`.  The Articulations
form has the same picker so each articulation can carry its own default.

| Detector | Strengths | Caveats / when not to use |
|----------|-----------|---------------------------|
| **Early-peak threshold** (recommended default) | Unified with the Sustain / Legato Note-1 Attack detector: measures pre-roll floor, finds emergence (+10 dB above floor), takes the local smoothed RMS peak within the next 150 ms, and fires at −10 dB below that early peak (sub-frame interpolated). Immune to low-register pitch-cycle ripple (basses, tubas, low horns), brass/string sforzando blooms, and slow one-shot swells, while matching sharp percussive hits within 2–3 ms. | On patches with a very loud, long pre-attack bow-rosin shelf (within ~10–12 dB of peak), it can fire on the bow contact rather than the tone body. Tune the dB threshold or switch to *RMS derivative* / *Peak-relative* if desired. |
| **Absolute threshold** | Cheapest. Fully deterministic. Fires on the first sample crossing a fixed dBFS gate. | Trips on pre-attack noise (bow scrape, breath, pick). Only useful if your samples are very clean. |
| **Peak-relative** (good for percussive / plucked) | Finds the peak of a 1 ms RMS envelope, then finds the first crossing *N* dB below it (default −18 dB).  Locks onto the contact moment, not the loudest decay sample. | Doesn't work for slow one-shot swells (anchors to the late climax instead of the initial rise). |
| **RMS derivative** | Computes the half-wave-rectified rate-of-rise (d/dt) of a short RMS window across the search region, then triggers at a fraction of the peak d/dt (default 30 %). Gated by an adaptive noise floor at −20 dB below peak. | Its 3 ms window ripples on low-pitched fundamentals (basses, tubas, low horns) and its global peak d/dt can jump to a later bloom on brass sforzandos / marcatos. |
| **Spectral flux** (recommended for tonal articulations) | STFT half-wave-rectified magnitude flux (Bello 2005, Dixon 2006). The MIR "gold standard" for sounds where amplitude changes little but the *spectrum* does — pitched winds, soft bowed strings. | Heavier (FFT per hop). Can fire on broadband pre-attack noise. Fewer than ~4 frames of input → returns nothing. |
| **HFC** (recommended for transient / drums) | Bello/Masri high-frequency-content: STFT magnitude weighted by bin index. Strong for percussive hits with a broadband transient burst ahead of the body — claves, marcato, snare-style attacks. | Late on slow attacks (no HF burst to weight). Same cost as spectral flux. |
| **HP-RMS** (recommended for low-pitched / bass) | RMS derivative on a high-pass-filtered copy of the signal (default 200 Hz cutoff). Designed for low piano, kick, bass pizz — first-cycle periods are long enough that broadband RMS lags by tens of ms; the HP filter strips that low energy so the derivative locks onto the attack noise. | Almost the same as the plain RMS-derivative for high-pitched material — only use it when the fundamental sits below ~200 Hz.  Tune the cutoff to taste. |

### Tuning workflow

1. Pick a detector on the Articulations form per articulation, or leave
   the page-level combo on *Auto* and the project will use a sensible
   per-articulation default (Early-peak threshold).
2. Run measurement.
3. On the Analyze tab, switch the *Short onset* combo to compare
   detectors instantly on the same recording — the audio is cached in
   memory after the first read.  The sliders that appear below the
   combo (peak-below-dB, RMS window, RMS d/dt peak-fraction, noise
   floor, HFC/flux rise factors, HP cutoff) re-run the
   detector on the cached audio so you can tune sensitivity without
   ever re-rendering.
4. Open the *Cell inspector* on a representative row to see every
   detector's onset drawn as a coloured vertical line, with offsets
   from note-on listed in the hover overlay.
5. When you're happy with a detector + parameter set, click
   *Run analysis* and the active detector + recommendation are written
   back to the articulation YAML.

### Future work

A perceptually-motivated **gammatone / auditory-model multi-band
detector** (Harsin 1997, Villing 2003) would split the signal through a
cochlea-modelling filterbank, compute per-band onsets, and integrate.
It tracks perceptual attack time more faithfully than amplitude- or
spectrum-based detectors for complex onsets (winds with breath noise,
percussion with body resonance).  Not implemented yet — the existing
six detectors cover the common cases without the additional DSP cost.

## Onset detectors for sustain & legato note-1 attacks

Sustain articulations, Trills, and the **Note-1 attack** of Legato
articulations share a dedicated sustain onset pipeline (`metrics.sustain_onset_ms.<name>`
in per-cell features YAML).  Like short articulations, every detector is
computed during measurement so the Analyze tab's *Sustain onset* combo
can switch detectors without re-rendering.

| Detector | Strengths | Caveats / when not to use |
|----------|-----------|---------------------------|
| **Early-peak threshold** (recommended default) | Measures the pre-roll noise floor, waits for the smoothed RMS envelope to emerge ≥ +10 dB above it, takes the **local peak within the next 150 ms**, and fires at the first sample reaching −10 dB below that local peak (linearly interpolated).  Immune to late crescendos, bow swells, and woodwind overblows that push global-peak detectors 100–400 ms late, while matching fast brass/woodwind attacks within a few milliseconds. | If an instrument has an extremely slow pad-like fade-in that is still barely audible 150 ms after emergence, the local peak sits on the ramp and fires slightly early; increase the early-peak window or switch to *Envelope threshold* if needed. |
| **Perceptual attack time (PAT)** | Gordon (1987) / Vos & Rasch (1981) perceptual attack time using Stevens' sone loudness curve `(RMS/peak)^0.6`: tracks the steepest perceptual loudness rise into the sustained body without overweighting noise-floor emergence. | Anchors against the initial attack lobe up to 90 % of peak, so very slow swells can read later than *Early-peak threshold*. |
| **Envelope threshold** | Fires when the smoothed RMS envelope crosses a fixed fraction (default 50 %) of the steady-state sustain level. | Sensitive to swell/decay shape of the sustained body. |
| **Envelope slope** | Fires at the steepest upward slope of the smoothed RMS envelope. | Can fire on a later re-bowing or dynamic swell if its slope exceeds the initial attack. |
| **RMS derivative / Spectral flux** | Same short-onset detectors available on sustain cells for direct comparison. | Can fire very early on pre-attack breath/bow noise before the sustained tone speaks. |

## Legato transition detectors

Legato cells anchor on **pitch dynamics**, not amplitude.  A smooth
slur keeps the loudness envelope flat across the transition, so the
old 90 %-of-sustain marker fires near note 1's onset — useless for
finding the moment note 2 perceptually arrives.  The pipeline runs
**every** legato detector below on each Legato cell and persists all
results under `metrics.legato_onset_ms.<name>` in the per-cell
features YAML, so the Analyze tab can switch detectors (and tune
parameters) without re-rendering.

The Analyze tab's *Legato onset* combo + parameter sliders override
the detector live; *Run analysis* with an explicit pick writes that
choice back to the articulation YAML's `legato_onset.kind`.  The
Articulations form has the same picker so each articulation can carry
its own default.

| Detector | Strengths | Caveats / when not to use |
|----------|-----------|---------------------------|
| **Pitch arrival** | Stable.  Returns the first frame where the pitch is within ±N cents of note 2 and stays there for the sustain window.  Defaults match PRD §4.5 (±20 ¢, 50 ms). | Reports stabilisation, not transition.  Inherent latency from the YIN window (2048 samples at measure time; the cell inspector re-runs on a 512-sample window to track fast slides without aliasing).  A wobble that briefly dips out of the band suppresses arrival entirely. |
| **Pitch departure** | First frame whose pitch deviates from note 1 by more than the tolerance — or the first loss of pitch confidence once note 1 has been seen, which is the most common signature of a fast slur where YIN drops out during the slide. | Sensitive to vibrato on the held note 1, and to intonation drift on patches that aren't perfectly tuned. |
| **Pitch midpoint crossing** | First frame whose pitch is closer to note 2 than to note 1 (in cents).  Robust geometric anchor — no stability or tolerance knobs to tune.  Bridges across low-confidence frames (the pitch is still meaningful during a YIN-confidence dip, it just isn't *certain*). | Requires the pitch to actually slide between the two notes.  Patches that crossfade without sliding return nothing. |
| **Pitch slope peak** | Finds the peak of \|Δcents/Δt\| across the slide and fires at the first frame reaching a fraction of that peak (default 30 %).  Threshold scales with the slide's prominence rather than absolute cents tolerances.  Robust against wobbles and intonation drift. | Same "needs an actual pitch slide" caveat as the midpoint crossing detector. |
| **Targeted spectral flux** (recommended default) | STFT half-wave-rectified magnitude flux accumulated only in narrow bands around note 2's non-overlapping harmonics (adaptive FFT 2048–8192 sized so note 2's fundamental `h=1` survives note 1's `±bandwidth + ±1 bin` exclusion mask), guarded by a balance-confirmed broadband **spectral template-progress plausibility gate** (see below).  Works consistently across crossfaded, glided, low-register, wet-hall, and ensemble legatos without relying on monophonic pitch detection. | Heavier (FFT per hop, adaptive 2048–8192 samples).  Sensitive to the number of harmonics + bandwidth choice — defaults work for tonal sources, may need widening for inharmonic patches. |
| **Harmonic energy balance** | Compares harmonic energy around note 2 against the combined note 1 + note 2 harmonic energy, firing when note 2 crosses the balance threshold (default 50 %).  Handles smooth crossfades well. | Can fire slightly later than Targeted Spectral Flux on slow overlapping transitions. |

### Spectral template-progress plausibility gate

On low-register instruments (double basses, tubas) and wet-hall patches
with gradual crossfades, narrow-band flux around Note 2's individual
harmonics can be very gentle during the actual pitch transition — causing
raw `targeted_spectral_flux` to skip the transition and latch onto a
later bow swell or hall resonance 150–400 ms after Note 2 begins.

To catch these late misses without perturbing normal or fast legatos,
`targeted_spectral_flux` runs a broadband **template-progress plausibility
gate** whenever `note1 != note2` and the recording has at least 200 ms of
pre-roll and 500 ms of post-roll:

1. **Broadband log-spectrum:** Computes a 4096-point Hann STFT (5 ms hop)
   across 40–6000 Hz and compresses magnitudes with
   `L(t, f) = log1p(100 · |X(t, f)| / peak)`.
2. **Steady-state templates:** Averages `L` over the Note-1 pre-roll
   (`[-400 ms, -halfFFT]`) to form template **T₁**, and over the Note-2
   steady state (400 ms window ending 150 ms before buffer end, capped at
   `+900 ms`) to form template **T₂**.
3. **Normalised transition progress:** For every frame, computes the
   Euclidean distance ratio `p(t) = d1 / (d1 + d2)` where
   `d1 = ‖L(t) − T₁‖₂` and `d2 = ‖L(t) − T₂‖₂`.  Normalising `p(t)` by
   its pre-transition median (`[-300, -40] ms`) and post-transition
   median (last 400 ms) produces `q(t)` running from ~0 on Note 1 to ~1
   on Note 2, largely invariant to overall loudness swells.
4. **Confirmed crossing & balance-checked gate:** Finds the linearly interpolated
   first upward crossing of `q(t) >= 0.35` in `[0, 700] ms` that is confirmed
   to reach `q >= 0.70` within `700 ms`.  If raw `targeted_spectral_flux`
   fires **more than 100 ms later** than this template-progress estimate **and**
   Note 2's `HarmonicEnergyBalance` confirms a real transition at the template
   timestamp (rising `>= 0.10` within 100 ms and `>= 0.25` within 250 ms),
   the detector falls back to the template-progress timestamp; otherwise
   raw `targeted_spectral_flux` is returned unchanged.  This preserves
   wet-hall / late-swell rescues while rejecting pre-transition Note-1 swells
   or vibrato dips that move broadband `L(t)` away from `T₁` before Note 2
   actually enters.

All pitch-based detectors share an **octave-error filter** that
suppresses YIN's subharmonic / super-harmonic glitches (≥ 1.5× jumps
from the held-note anchor) before the slope / midpoint geometry runs.
Without it a single 49 Hz or 494 Hz frame during the slide would peg
the slope curve and drag the midpoint crossing off the true transition.

### Tuning workflow

1. Pick a detector on the Articulations form per articulation, or
   leave the page-level *Legato onset* combo on *Auto* and the project
   will use a sensible per-articulation default (targeted spectral flux).
2. Run measurement.
3. On the Analyze tab, switch the *Legato onset* combo to compare
   detectors instantly on the same recording — the pitch frames are
   cached in memory after the first read.  The sliders that appear
   below the combo (cents tolerance, sustain, slope d/dt fraction,
   flux d/dt fraction) re-run the detector on the cached audio so you
   can tune sensitivity without ever re-rendering.  Reloads run
   asynchronously on a worker thread pool (one job per cell, scaled to
   the host's core count) with a progress bar in the status row, so
   even large measurement runs stay responsive while every legato
   detector is re-evaluated.
4. Open the *Cell inspector* on a representative Legato row.  Detector
   vertical lines are off by default — right-click the *Onsets* button
   to toggle individual detectors on; the subset survives navigating
   between cells.  Offsets from note-2 onset are listed in the hover
   overlay.  Toggle the *Pitch slope* trace on the analysis lane to
   see the curve the slope-peak detector reads from; the dashed line
   on the pitch lane marks the cents-midpoint between the two notes.
   *Prev / Next* (or *Page Up / Down*) keeps the transport playing as
   you walk through cells, and the looped *Set anchor* region (shortcut
   *A*) and waveform zoom persist across the navigation so you can A/B
   the same time-window against each cell's audio.
5. When you're happy with a detector + parameter set, click
   *Run analysis* and the active detector + recommendation are
   written back to the articulation YAML.

## Known limitations

- Audio output is required for the **Audition** page and for the
  live-monitoring side-effect that keeps Kontakt's UI tracking — check
  *Options → Audio/MIDI Settings* in the Standalone if you hear nothing.
- **Kontakt 8 `kontakt_nki_dnd` + `.nksn` snapshots (`PATCH NOT INITIALIZED`):**
  Some Kontakt patches with complex KSP initialization scripts (e.g. a few
  CineBrass PRO v1.8 patches when loading an `.nksn` snapshot via automated
  drag-and-drop) can remain in a `PATCH NOT INITIALIZED` state where one or
  more articulations render silent (`0/N` valid detections). **Workaround:**
  load the patch and snapshot cleanly in the Standalone app (via **Capture
  Sprint** or by saving the patch state once the UI initializes properly),
  switch that instrument's entry in `batch_plan.yaml` from
  `loader: kontakt_nki_dnd` to `loader: saved_patch`, delete any old silent
  `.wav` files for the affected articulation(s), and re-run
  `vstdelayest-cli sync <batch_plan.yaml> --only <id> --reprobe`.
- The Audition page renders the click + phrase live; a glitch-free
  `LoopPlayer` based on a swappable-buffer `AudioTransportSource` is still
  pending.
- Project duplication runs synchronously on the message thread — large
  sample collections will briefly stall the UI.
- macOS TCC will prompt for *Files & Folders* permission the first time
  the plugin scan worker reads from `/Library/Audio/Plug-Ins/VST3/`.
- Code-signing identity, notarisation, and CI are not yet wired up.

## License

Copyright © 2026 Dominic Battré.

This program is free software: you can redistribute it and/or modify it
under the terms of the GNU General Public License as published by the
Free Software Foundation, either version 3 of the License, or (at your
option) any later version.

This program is distributed in the hope that it will be useful, but
WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
General Public License for more details.

You should have received a copy of the GNU General Public License along
with this program.  If not, see <https://www.gnu.org/licenses/>.

The full GPLv3 text lives in the [`LICENSE`](LICENSE) file at the
project root.
