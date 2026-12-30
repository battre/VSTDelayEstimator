---
name: batch-measurement
description: Set up, prioritize, validate, and run multi-library VST Delay Estimator batch measurements (`batch_plan.yaml` + `vstdelayest-cli`), and deliver a concise Morning QA Briefing from `master_report.html` and per-instrument `latest_summary.yaml` files.
---

# VST Delay Estimator — Batch Measurement Skill

Use this skill when helping a user measure track delays across dozens or hundreds of sampled instruments using `vstdelayest-cli` and the Standalone app's **Capture Sprint** workflow.

This skill operates in two modes:

- **Mode A — Setup & Prioritization:** Discover the user's local libraries, presets, and expression maps, build a prioritized `batch_plan.yaml`, validate it, guide manual patch capture where needed, and provide exact `vstdelayest-cli` run commands.
- **Mode B — Morning QA Briefing:** Read `batch_plan.yaml`, `master_report.html`, and per-instrument `latest_summary.yaml` files after a batch run, and produce a 1-page exception briefing with copyable project paths for GUI ear-checking and re-run commands.

> **Privacy & Third-Party IP Rule:** Never copy proprietary vendor documentation, commercial expression maps, or personal filesystem paths into the repository. Read local files strictly to generate the user's own local `batch_plan.yaml` (stored outside the repo, e.g., in their measurement workspace).

---

## Mode A — Setup & Prioritization (Building `batch_plan.yaml`)

### Step 1: Local Discovery (Read-Only)

Before drafting `batch_plan.yaml`, ask the user for the paths to their local studio assets:

1. **Sample library drive(s) / folders** (e.g., `/path/to/SampleLibraries/`)
2. **Expression Maps folder** — Cubase `.expressionmap` and/or Logic Pro `.plist` articulation sets (e.g., `/path/to/ExpressionMaps/`)
3. **DAW template / preset folders** — Steinberg `.vstpreset`, Native Instruments `.nksn` / `.nksf`, or existing VST Delay Estimator project folders
4. **Output workspace** — where measurement projects and `batch_plan.yaml` should live (e.g., `/path/to/DelayMeasurements/`)
5. **Installed plugin paths** — VST3 / AU paths for their hosts (e.g., Kontakt, SINE Player, Opus, Synchron Player, Spitfire dedicated plugins)

Inspect those locations **read-only** to inventory instruments and match them to expression maps:

- **Kontakt / Native Instruments:** Inspect Native Access metadata, Kontakt's `komplete.db3` (read-only SQLite query), and library folders for `.nki`, `.nkm`, `.nksn`, and `.nksf` files.
- **VST3 Presets:** Scan DAW/user preset folders for `.vstpreset` files (Cubase/Nuendo track or instrument presets).
- **Expression Maps:** Parse filenames and directory structure of `.expressionmap` (Cubase XML) and `.plist` (Logic Pro articulation sets) to pair each instrument with its expression map. When multiple versioned folders exist for the same library (e.g., `Library 1.0` vs. `Library 1.3`), always pick the **latest version** (matching the user's installed library version) — newer expression-map versions often add articulations or legato modes that older versions omitted. When Cubase expression-map folders contain paired Attributes (`… A.expressionmap`) and Directions (`… D.expressionmap`) variants for the same instrument (such as in Art Conductor folders), ignore the `D.expressionmap` duplicates and use only the `A.expressionmap` files.
- **Local Vendor Manuals / Setup Notes:** If the user has local setup notes or vendor PDFs, extract **both**:
  1. **In-player setup steps** (required mic positions, legato mode, reverb off, purging, CC1/CC11 assignments) → concise 1–2 line checklist in each instrument's `setup_notes`.
  2. **Measurement-strategy parameters** → translate directly into `batch_plan.yaml`:
     - **Velocity-switched legato / portamento / accent zones:** Define a named profile under `profiles:` whose `velocities:` land cleanly inside each documented zone (avoiding zone boundaries).
     - **CC1 on Shorts:** Confirm `cc1_off_for_shorts: true` when CC1 selects short sub-articulations (or set `false` if shorts use CC1 for dynamics).
     - **2-note trills:** Note that `vstdelayest-cli` automatically retries silent single-note articulations as 2-note trills during range probing, so no manual workaround is needed.
     - **Published delay benchmarks:** Note any documented timing figures in `setup_notes` so Mode B (Morning QA) can cross-check measured delays against the manual.

### Step 2: 4-Tier Prioritization & Time-Budgeted Batches

Group discovered instruments into four tiers so the user gets immediate value from their active template before committing to a full-studio sweep:

| Tier | `priority` | `status` | What Goes Here |
| :--- | :---: | :--- | :--- |
| **Tier 1** | `1` | `pending` or `needs_prep` | **Active DAW template & current project instruments** — highest immediate ROI. |
| **Tier 2** | `2` | `pending` (Zero-Touch) or `needs_prep` (Manual-Prep) | **Core studio instruments** (strings, brass, woodwinds, choir, piano, soloists). Split clearly into **Zero-Touch** vs **Manual-Prep** (see below). |
| **Tier 3** | `3` | `pending` or `needs_prep` | **Secondary / specialty instruments** (chamber, ethnic, auxiliary, alternate libraries). |
| **Auto-Skip** | `4` | `skipped` | **FX, drones, risers, textures, loops, one-shot percussion hits** — skip by default unless the user explicitly requests them. |

#### Separating Zero-Touch vs Manual-Prep

- **Zero-Touch (`status: pending`):** Ready to run unattended right away:
  - `loader: saved_patch` — existing VST Delay Estimator project with `plugin.yaml` + `patch.yaml`.
  - `loader: vstpreset` — Steinberg `.vstpreset` file (restores VST3 component + controller state directly).
  - `loader: kontakt_nki_dnd` with `.nksn` or `.nksf` — headless `PCHK` NKS preset loading (no UI interaction required).
  - `loader: kontakt_nki_dnd` with default `.nki` / `.nkm` — automated macOS drag-and-drop into Kontakt when no custom UI tweaks are needed.
  - `loader: opus_oib` — headless EastWest Opus `.oib` loading (wraps the `.oib` `Instrument` JSON into an Opus `Performance` VST3 state and bypasses built-in reverb by default; set `disable_reverb: false` to keep it).
- **Manual-Prep (`loader: needs_manual_prep`, `status: needs_prep`):** Engines without portable preset loading or patches requiring custom in-UI setup (e.g., SINE Player, Spitfire Dedicated / Albion, VSL Synchron Player, or Kontakt/Opus patches needing custom mic/purging/legato settings). These are captured rapidly in one sitting via the GUI **Capture Sprint**.

#### Prep Time + Overnight Run ETA Guide

Choose `sampling_profile: survey` for broad first-pass coverage (~3 notes across range, 2 velocities, max 2 RR repeats, 1 warmup, 2 legato intervals), `sampling_profile: balanced` for solid everyday accuracy (~5 notes, 3 velocities, max 4 RR repeats, 1 warmup, 2 legato intervals), `sampling_profile: smart` for high-fidelity grids (`note_step: 3`, `{ 2, 5, 7 }` legato intervals, `warmup_repetitions: 0` with 1 warmup/articulation + silent-cell retry, `adaptive_repetitions: true`, `smart_pruning: true` to cap redundant reps on wide multi-zone grids and gently coarsen step above 800 cells), `sampling_profile: full` for exhaustive uncapped grids, or define custom named profiles under top-level `profiles:` (including custom `cc1`, `cc11`, and `smart_pruning: true`) or in user-global `profiles.yaml` (via Capture Sprint's **Edit…** Manage Profiles dialog).

| Batch Size | Manual-Prep Capture Sprint (~25 s/patch) | Overnight Run (`survey`, ~2–4 min/inst) | Overnight Run (`balanced`, ~4–7 min/inst) | Overnight Run (`full`, ~8–20 min/inst) |
| :--- | :--- | :--- | :--- | :--- |
| **10 instruments** | ~4 min (if all manual) | ~20–40 min | ~45–70 min | ~1.5–3 hrs |
| **25 instruments** | ~10 min | ~1–1.5 hrs | ~1.5–3 hrs | ~3.5–8 hrs |
| **50 instruments** | ~20 min | ~2–3.5 hrs | ~3.5–6 hrs | ~7–16 hrs |
| **100 instruments** | ~40 min (split into 2 sprints) | ~4–7 hrs | ~7–12 hrs | ~14–30 hrs (split by priority) |

*Tip:* Always start with a small Tier 1 smoke test (`--max-priority 1`) before queuing a 50+ instrument overnight run.

### Step 3: Exact `batch_plan.yaml` Schema Reference

Every field below matches `audio_plugin/schemas/BatchPlan.h` and `BatchPlan.cpp`:

#### Top-Level Fields
- `schema_version` (`int`, required, `>= 1`): Currently `1`.
- `name` (`string`): Human-readable plan title (also used as the title of `master_report.html`).
- `output_root` (`string`): Base directory for relative `project_dir` entries (resolved relative to the plan file's directory if relative).
- `default_timeout_min` (`int`, `> 0`, default `120`): Per-instrument watchdog timeout in minutes.
- `profiles` (`map<string, SamplingProfileConfig>`, optional): Named custom sampling profiles referenced by instruments (`target_notes`, `note_step`, `velocities`, `cc1`, `cc11`, `max_repetitions`, `warmup_repetitions`, `legato_intervals`, `legato_directions`, `adaptive_repetitions`, `smart_pruning`).
- `instruments` (`sequence`): List of instrument entries.

#### Per-Instrument Fields
- `id` (`string`, required, unique): Stable slug (used with `--only` and `--id`).
- `library` (`string`): Library name (used for grouping/filtering in `master_report.html`).
- `instrument` (`string`): Clean, human-readable instrument display name (e.g. `3 Hardanger Fiddles (3 HdgrFdl KS Master)` rather than raw expression-map prefixes like `EWHFOS 3 Hdgrfdl KS Master A`).
- `project_dir` (`string`, required): Project directory path (relative to `output_root`, or absolute). Prefer matching the human-readable `instrument` name (sanitizing only path-unsafe characters like `/`) instead of cryptic slugs.
- `priority` (`int`, `1..4`, default `2`): Tier priority (`1` = highest, `4` = lowest).
- `status` (`enum`, default `pending`): `pending` | `needs_prep` | `running` | `done` | `failed` | `skipped`.
- `plugin_name` (`string`): Display name of the hosted plugin.
- `plugin_format` (`string`): Plugin format (`VST3` or `AudioUnit`).
- `plugin_path` (`string`): Absolute path to the `.vst3` or AU bundle.
- `loader` (`enum`, default `saved_patch`):
  - `saved_patch` — uses existing `<project_dir>/plugin.yaml` + `patch.yaml`.
  - `vstpreset` — loads a Steinberg `.vstpreset` from `patch_path`.
  - `kontakt_nki_dnd` — loads `.nksn`/`.nksf` headlessly via `PCHK`, or `.nki`/`.nkm` via Kontakt drag-and-drop.
  - `opus_oib` — loads an EastWest Opus `.oib` instrument headlessly by wrapping its GZIP JSON into an Opus `Performance` VST3 state (automatically disables built-in reverb sends/inserts/FX bus unless `disable_reverb: false`).
  - `needs_manual_prep` — skipped by `run-batch` until captured in **Capture Sprint** (which converts it to `saved_patch` + `pending`).
- `patch_path` (`string`): Path to `.vstpreset`, `.nki`/`.nkm`/`.nksn`/`.nksf`, `.oib`, or saved patch YAML.
- `snapshot_path` (`string`, optional): For `kontakt_nki_dnd`, path to a Kontakt `.nksn` snapshot dropped automatically right after `patch_path` (`.nki`) settles (e.g. Art Conductor Kontakt snapshots).
- `disable_reverb` (`bool`, default `true`): For loaders that support it (`opus_oib`), bypasses built-in reverb so long hall tails do not smear measurements.
- `expression_map` (`string`): Path to a Cubase `.expressionmap` or Logic Pro `.plist` file.
- `articulation_include` (`list<string>`, optional): Case-insensitive substring or `*`/`?` glob include filter.
- `articulation_exclude` (`list<string>`, optional): Case-insensitive substring or `*`/`?` glob exclude filter.
- `cc1_off_for_shorts` (`bool`, default `true`): Sets CC1 to `-1` (untouched) on `short` articulations.
- `velocities` (`list<int>`, optional, `1..127`): Override measured MIDI velocities.
- `cc1` (`list<int>`, optional, `-1..127`): Override CC1 values (`-1` = do not send).
- `cc11` (`list<int>`, optional, `-1..127`): Override CC11 values (`-1` = do not send).
- `step_override` (`int`, default `0`): Semitone step across playable range (`0` = auto).
- `sampling_profile` (`string`, default `full`): Built-in (`full` | `smart` | `balanced` | `survey`) or a custom profile name defined in `profiles:`.
- `probe_range` (`bool`, default `true`): Auto-probe playable note range per articulation.
- `probe_round_robins` (`bool`, default `true`): Auto-probe round-robin count.
- `probe_dynamics` (`bool`, default `true`): Auto-prune unused velocity / CC1 axes.
- `probe_velocity_zones` (`bool`, default `true`): Sweep 13 velocities (starting at `3` to catch ultra-low `1–5` glissando/portamento zones) on a mid-range note for Legato articulations (plus adaptive velocity probing for Short/Sustain) and save `<run_dir>/velocity_zones.yaml`. On `Legato` and `Sustain` articulations (unless CC1 is disabled with `-1`) as well as multi-CC1 sweeps, also runs adaptive **CC1-zone probing** (`Cc1ZoneProber`, using full RR cycles per probe point to eliminate cyclic RR phase noise): sets `cc1` to detected zone midpoints for discrete zones, expands a single-CC1 default to `[32, 80, 120]` for continuous linear ramps, or leaves `cc1` untouched when flat, saving `<run_dir>/cc1_zones.yaml` (rendered as inline SVG step-charts and indented sub-rows in `report.html`). For Legato articulations, CLI probing also auto-sizes `legato.hold_second_ms` (`clamp(ceil_100(onset + 800 ms), 1000, 4500)`) from a worst-case probe transition.
- `setup_notes` (`string`, optional): Concise human-readable checklist displayed in **Capture Sprint** and `master_report.html`.
- *CLI-managed metadata (do not hand-edit):* `last_run_dir`, `last_error`, `last_duration_sec`, `last_updated_utc`.

#### Example `batch_plan.yaml`

```yaml
schema_version: 1
name: Studio Template Delay Sweep
output_root: /path/to/DelayMeasurements/projects
default_timeout_min: 120
profiles:
  three_tier_legato:
    target_notes: 5
    velocities: [35, 80, 115]
    cc1: [80]
    cc11: [127]
    max_repetitions: 4
    warmup_repetitions: 1
    legato_intervals: [2, 5, 7]
    legato_directions: [up, down]
instruments:
  - id: lib_strings_vln1
    library: Symphonic Strings
    instrument: Violins 1
    project_dir: symphonic_strings/violins_1
    priority: 1
    status: pending
    plugin_name: Kontakt 7
    plugin_format: VST3
    plugin_path: /Library/Audio/Plug-Ins/VST3/Kontakt 7.vst3
    loader: kontakt_nki_dnd
    patch_path: /path/to/SampleLibraries/Symphonic Strings/Violins 1.nki
    expression_map: /path/to/ExpressionMaps/Symphonic Strings - Violins 1.expressionmap
    articulation_exclude: ["*FX*", "*Effects*"]
    cc1_off_for_shorts: true
    sampling_profile: three_tier_legato
    probe_range: true
    probe_round_robins: true
    probe_dynamics: true
    probe_velocity_zones: true

  - id: lib_brass_horns
    library: Orchestral Brass
    instrument: French Horns a4
    project_dir: orchestral_brass/french_horns_a4
    priority: 1
    status: needs_prep
    plugin_name: SINE Player
    plugin_format: VST3
    plugin_path: /Library/Audio/Plug-Ins/VST3/SINE Player.vst3
    loader: needs_manual_prep
    expression_map: /path/to/ExpressionMaps/Orchestral Brass - Horns a4.plist
    cc1_off_for_shorts: true
    sampling_profile: survey
    setup_notes: "Load Horns a4 Multi, Close+Tree mics, disable internal reverb."

  - id: lib_fx_risers
    library: Trailer FX
    instrument: Risers & Hits
    project_dir: trailer_fx/risers
    priority: 4
    status: skipped
    loader: needs_manual_prep
```

### Step 4: Validation, Capture Sprint & Execution Handoff

1. **Validate the plan:**
   ```bash
   vstdelayest-cli validate /path/to/DelayMeasurements/batch_plan.yaml
   ```
   Fix any reported errors or warnings (for example, `loader: needs_manual_prep` with `status: pending` triggers a warning; set `status: needs_prep`).

2. **Preview without rendering (`--dry-run`):**
   ```bash
   vstdelayest-cli run-batch /path/to/DelayMeasurements/batch_plan.yaml --max-priority 1 --dry-run
   ```

3. **Capture manual-prep patches (if any `needs_prep` items exist):**
   - Open the **VST Delay Estimator** Standalone app.
   - On the **WelcomePage**, click **Capture Sprint…** and open `batch_plan.yaml`.
   - For each instrument, follow its `setup_notes` in the plugin editor, then press **`⌘S`** (macOS) or **`Ctrl+S`** (Windows). Capture Sprint saves the plugin + patch state, flips `loader` to `saved_patch` and `status` to `pending`, and immediately advances to the next instrument.

4. **Run the batch (crash-proof subprocess isolation):**
   ```bash
   # Tier 1 + Tier 2 overnight run (30-minute per-instrument watchdog)
   vstdelayest-cli run-batch /path/to/DelayMeasurements/batch_plan.yaml --max-priority 2 --timeout-min 30

   # Retry only failed instruments after fixing a patch or timeout
   vstdelayest-cli run-batch /path/to/DelayMeasurements/batch_plan.yaml --retry-failed --timeout-min 45

   # Run specific instrument IDs only (use --force to re-measure already-done items)
   vstdelayest-cli run-batch /path/to/DelayMeasurements/batch_plan.yaml --only lib_strings_vln1,lib_brass_horns --force
   ```
   Each instrument runs in an isolated child process (`run-one`), updates `batch_plan.yaml` atomically on completion/failure, writes `<project_dir>/latest_summary.yaml`, `<run_dir>/velocity_zones.yaml` (when velocity zones are probed), `<run_dir>/cc1_zones.yaml` (when discrete CC1 zones are detected), and `<run_dir>/report.html`, and refreshes `master_report.html` automatically.

---

## Mode B — Morning QA Briefing

When the user returns after a batch run and asks for a summary or QA review:

### Step 1: Gather Results

Read:
1. `batch_plan.yaml` — check `status`, `last_duration_sec`, `last_error`, `last_run_dir`, and `project_dir` for every instrument.
2. `master_report.html` (optional quick check; contains the embedded JSON summary).
3. Per-instrument `<project_dir>/latest_summary.yaml` (or `<last_run_dir>/summary.yaml`) — contains per-articulation `name`, `type`, `detector`, `median_ms`, `recommended_track_delay_ms`, `ci_low_ms`, `ci_high_ms`, `iqr_ms`, `velocity_tiered`, `within_velocity_iqr_ms`, `velocity_track_delays_ms`, `velocity_layers`, `cc1_layers`, `n_valid`, `n_total`, `up_down_spread_ms`, `mean_yin_confidence`, `rr_count`, and `warnings` (plus `<run_dir>/velocity_zones.yaml` and `<run_dir>/cc1_zones.yaml` when zone probing ran).

### Step 2: Apply Exact `MasterReport` Triage Thresholds

Flag instruments and articulations using the exact thresholds from `audio_plugin/analysis/MasterReport.h` / `MasterReport.cpp`:

| Scope | Code | Severity | Condition | Typical Cause & Fix |
| :--- | :--- | :--- | :--- | :--- |
| Instrument | `instrument_failed` | **error** | `status == failed` or non-empty `error` | Plugin crash, missing sample/patch, or watchdog timeout. Retry with `--only <id>` or increase `--timeout-min`. |
| Instrument | `no_articulations` | **warning** | `status == done` with 0 articulations | Expression map filter excluded everything or map failed to parse. Check `articulation_include`/`exclude`. |
| Articulation | `silent` | **error** | `n_valid <= 0` | Wrong keyswitch, CC1=0 muting sustain, or unpurged/missing samples. Open project in GUI to verify patch. |
| Articulation | `low_valid_rate` | **warning** | `n_valid / n_total < 50%` | Out-of-range notes, intermittent voice stealing, or threshold too strict. Inspect cells in GUI **Analyze** tab. |
| Articulation | `wide_ci` | **warning** | 95% CI width (`ci_high_ms - ci_low_ms`) `> 15.0 ms` | High timing variance or too few samples (`survey` profile). Re-run with `sampling_profile: full` or inspect outliers. |
| Articulation | `high_iqr` | **warning** | `iqr_ms > 35.0 ms` (or `within_velocity_iqr_ms > 35.0 ms` when `velocity_tiered: true`) | Strong velocity/register dependence or inconsistent within-velocity timing. Velocity-tiered articulations report per-velocity delays in `velocity_track_delays_ms` and are only flagged if within-velocity IQR exceeds 35 ms. |
| Articulation | `up_down_spread` | **warning** | `up_down_spread_ms > 20.0 ms` | Ascending vs descending legato transitions differ substantially. Inspect Direction split in GUI **Analyze** tab. |
| Articulation | `low_yin_confidence` | **warning** | `0 < mean_yin_confidence < 0.70` | Detuned ensemble/choir/unison where monophonic YIN struggles. Switch detector to *Harmonic energy balance* / *Targeted spectral flux* (Legato) or *PAT* / *Spectral flux* (Sustain). |
| Articulation | `single_rr` | **warning** | `rr_count == 1` on `type == short` | Patch may have RR disabled, or short probe hit an identical sample. Verify in **Sanity Checks**. |
| Articulation | `detector_warning` | **warning** | Non-empty `warnings` list from analysis | Review the specific note (e.g., multi-axis spread > 10 ms or low `n`). |

### Step 3: Deliver a 1-Page Morning QA Briefing

Present a concise, scannable briefing with these four sections:

1. **Run Scorecard:** Total instruments, Done, Failed, Needs Prep, Skipped, Total Articulations, Flagged Instruments / Articulations, and total elapsed time.
2. **Velocity-Tiered, CC1-Dependent & Discovered Zones Highlights:** Summarize any `velocity_tiered: true` articulations using `velocity_track_delays_ms` / `velocity_layers` and `<run_dir>/velocity_zones.yaml`, plus any CC1-dependent articulations using `cc1_layers` and `<run_dir>/cc1_zones.yaml` (cross-checking against any vendor-manual expectations noted in `setup_notes`). Do not treat clean velocity-tiered legatos or discrete CC1-switched shorts as noisy outliers.
3. **Failed / Timed-Out Instruments:** Table of `id`, `instrument`, `last_error`, and the exact copyable retry command:
   ```bash
   vstdelayest-cli run-batch /path/to/batch_plan.yaml --retry-failed --timeout-min 45
   ```
4. **Flagged Articulations (Actionable Triage):** Group by **Errors** (`silent`) first, then **Warnings** (`low_valid_rate`, `wide_ci`, `high_iqr`, `up_down_spread`, `low_yin_confidence`, `single_rr`), showing:
   - Instrument & Articulation name (`type`)
   - Recommended track delay & key metric (e.g., `CI 22.4 ms`, `IQR 41.0 ms`, `YIN 0.58`)
   - Specific recommended fix (e.g., upgrading an instrument from `survey` to `balanced`/`full` in Capture Sprint or via `--only <id> --force`; if re-importing expression maps fresh after changing filters/defaults, remove `<project_dir>/articulations/` first)
   - Copyable `<project_dir>` path so the user can open it directly in the GUI (**Analyze** → **View cells** or **Audition**) to ear-check.
5. **Refresh Dashboard Command:** Remind the user that after any GUI adjustments or `--retry-failed` re-runs, they can regenerate `master_report.html` (and backfill any missing per-instrument `report.html`) without re-measuring:
   ```bash
   vstdelayest-cli report /path/to/batch_plan.yaml --out /path/to/master_report.html
   ```
