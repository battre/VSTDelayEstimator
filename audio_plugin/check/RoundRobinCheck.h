/*
 *  Copyright (C) 2026 Dominic Battré
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, either version 3 of the License, or
 *  (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */
#pragma once

#include <cstdint>
#include <vector>

#include <juce_audio_basics/juce_audio_basics.h>

#include "../hosting/HostedPluginManager.h"
#include "../schemas/Articulation.h"

namespace vstdelayest::check::RoundRobinCheck
{

/** Coarse classification of the patch's round-robin behaviour. */
enum class Verdict
{
    None,      ///< single variant: patch has no RR or RR is locked
    Partial,   ///< 2–4 variants: small RR set
    Distinct,  ///< 5+ variants OR all-12-unique inconclusive
};

/** Order in which the patch returns its RR variants. */
enum class Ordering
{
    Cyclic,        ///< after N distinct variants, hit N+1 reproduces variant 1, etc.
    Random,        ///< at least 2 strikes whose ordering breaks the cycle hypothesis
    Inconclusive,  ///< 0 or 1 strikes — not enough evidence to decide
};

/** One probed hit, in chronological order. */
struct HitOutcome
{
    int  variantIndex { 0 };  ///< 1-based index into @ref Result::variantFirstHit
    bool isStrike     { false };  ///< true when this hit matched a previously-seen variant
};

/** Per-hit similarity fingerprint.  Two hits count as the same RR variant
 *  when BOTH their envelope NCC and their magnitude-spectrum NCC clear
 *  the configured thresholds.  RMS envelope alone collapses distinct
 *  samples that happen to share a loudness shape (typical for short
 *  percussive patches whose attack/decay envelopes are stereotyped); the
 *  spectrum disambiguates by capturing harmonic content. */
struct Fingerprint
{
    /** RMS envelope of the first @c compareWindowMs (10 ms hops). */
    std::vector<float> envelope;
    /** Magnitude spectrum of an FFT-frame's worth of audio anchored around
     *  the hit's peak inside @c compareWindowMs.  Empty → spectrum check is
     *  skipped (lets simple unit tests drive the strike / cyclic / random
     *  logic without synthesising full spectra). */
    std::vector<float> spectrum;
};

struct Result
{
    /** Distinct round-robin variants observed during probing.  1 means the
     *  patch is deterministic (or RR is locked / disabled). */
    int      variantCount       { 0 };

    Ordering ordering           { Ordering::Inconclusive };

    /** How many hits the probe actually rendered before stopping. */
    int      hitsProbed         { 0 };

    /** How many of those hits matched a previously-seen variant. */
    int      strikes            { 0 };

    /** True when the probe ran to @c maxHits without ever hitting a
     *  duplicate.  In that case @c variantCount is a *lower bound* — the
     *  patch could have ≥ maxHits true RRs, or it could be drawing
     *  randomly per-note.  The UI surfaces this as "≥ N or random". */
    bool     hitMaxWithoutStrike { false };

    /** Per-hit chronology — useful for the UI's "what we saw" timeline. */
    std::vector<HitOutcome> hits;

    /** 1-based hit index where each variant first appeared.  Aligned to
     *  variantCount entries.  Used to verify cyclic ordering. */
    std::vector<int> variantFirstHit;

    /** What `repetitions` to recommend for the measurement plan based on
     *  the verdict above.  Cyclic ⇒ exactly variantCount; Random /
     *  Inconclusive ⇒ oversample. */
    int      suggestedRepetitions { 1 };

    Verdict             verdict { Verdict::None };
    /** Mean of every cross-comparison NCC computed during probing.  Old
     *  callers use this to gauge "how similar are renders overall". */
    float               meanCorrelation { 1.0f };
    std::vector<float>  pairwiseCorrelations;
};

struct Options
{
    int   sampleRate           { 48'000 };
    int   blockSize            { 64 };
    int   noteHoldMs           { 100 };
    int   tailMs               { 900 };
    int   compareWindowMs      { 400 };
    /** Discarded warmup hit(s) rendered before collecting fingerprints so
     *  the articulation prefix settles and concert-hall reverb tails reach a
     *  consistent floor across all compared hits (prevents dry hit 0 from
     *  counting as an extra "+1" variant against tailed repeats). */
    int   warmupHits           { 1 };

    /** When true, probe a two-note overlapping legato transition
     *  (`midiNote - 2` -> `midiNote`) and fingerprint starting at note-2-on + PDC
     *  instead of a single-note attack (WP D). */
    bool  legatoTransition     { false };
    /** Duration (ms) Note 1 is held before Note 2 starts when `legatoTransition`
     *  is true.  Note 1 releases 250 ms after Note 2 starts (matching
     *  `LegatoStrategy::prepare`). */
    int   legatoHoldFirstMs    { 600 };

    // ── Adaptive-probe parameters ───────────────────────────────────────
    /** Hard cap on how many hits we render before giving up.  When we hit
     *  this without a strike we report `hitMaxWithoutStrike = true`. */
    int   maxHits              { 12 };
    /** Stop once we've seen this many duplicate hits.  4 is enough to
     *  decide cyclic vs. random for any RR count up to maxHits − 4. */
    int   maxStrikes           { 4 };
    /** RMS-envelope normalised cross-correlation at-or-above which two
     *  hits count as the same RR variant.  Real libraries can drift
     *  slightly between hits. */
    float sameThreshold        { 0.97f };
    /** Maximum envelope-frame lag (`[-N, +N]`) searched when computing
     *  envelope NCC.  2 frames (20 ms at 10 ms hops) absorbs small
     *  humanisation / timing jitter on identical hits without collapsing
     *  genuinely distinct round-robins (whose magnitude spectra are still
     *  compared strictly at zero lag). */
    int   envelopeMaxLagFrames { 2 };
    /** Magnitude-spectrum NCC threshold.  Required in addition to
     *  @c sameThreshold so two hits with similar envelopes but different
     *  harmonic content (typical of percussive patches whose RRs share
     *  the same attack-decay shape) are correctly classified as
     *  distinct.  Set 0.0f to disable the spectrum check. */
    float sameSpecThreshold    { 0.93f };
    /** Power-of-two FFT size used for the magnitude-spectrum
     *  fingerprint.  4096 ≈ 85 ms @ 48 kHz captures the attack
     *  transient with enough frequency resolution to discriminate
     *  harmonic content. */
    int   spectrumFftSize      { 4096 };

    float noneThreshold        { 0.999f };
    float partialThreshold     { 0.95f };
};

/** Render note + velocity at most @c opts.maxHits times back-to-back,
 *  re-applying the prefix (panic + prefix events) in front of every
 *  render, and grow a set of distinct RR variants by NCC of their RMS
 *  envelopes.  Stops once @c opts.maxStrikes duplicate hits have been
 *  observed.
 *
 *  @throws std::runtime_error on rendering failure. */
Result run (hosting::HostedPluginManager& mgr,
             std::uint32_t                  pluginId,
             const schemas::Articulation&   articulation,
             int                            midiNote,
             int                            velocity,
             const Options&                 opts = {});

/** Pure classification entry-point for tests.  Takes pre-computed
 *  fingerprints (one per hit, in order) and runs the strike / cyclic /
 *  random logic without touching the hosting stack.  Each fingerprint's
 *  spectrum may be empty — the spectrum check is then skipped, which
 *  keeps the strike / cyclic / random logic testable with synthetic
 *  envelope-only inputs. */
Result classifyHits (const std::vector<Fingerprint>& hitFingerprints,
                      const Options&                  opts = {});

/** Convenience overload — wraps each envelope in a Fingerprint with an
 *  empty spectrum so callers don't have to deal with the struct. */
Result classifyHits (const std::vector<std::vector<float>>& hitEnvelopes,
                      const Options&                          opts = {});

/** "cyclic" / "random" / "inconclusive" — used by ChecksPage when
 *  serialising the result to YAML and to the rr-*.txt summary. */
[[nodiscard]] const char* orderingToString (Ordering) noexcept;

}  // namespace vstdelayest::check::RoundRobinCheck
