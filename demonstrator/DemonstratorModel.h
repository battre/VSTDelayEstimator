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
#include <deque>
#include <optional>
#include <random>
#include <string>
#include <vector>

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_core/juce_core.h>

#include "audition/PhraseBuilder.h"
#include "schemas/Articulation.h"
#include "schemas/BatchPlan.h"
#include "schemas/InstrumentSummary.h"

namespace vstdelayest::demonstrator
{

enum class DemoMode
{
    CellViewer = 1,  ///< Mode 1: Display cell viewer + replay recorded cell WAV with click
    ScaleAudition = 2 ///< Mode 2: Pre-render & replay Scale / Scale (legato) with beat clicks
};

enum class DemoRole
{
    Short,
    Sustain,
    LegatoAttack,
    LegatoTransition
};

enum class Mode1ClickSource
{
    CellDetectedOnset,   ///< Default: individual cell's detected onset
    AggregatedRecommended ///< Layer-aware aggregated recommended delay
};

enum class ArticulationTier
{
    All,
    Core,
    Specialized
};

enum class TimingVerdict
{
    None,
    Early,
    Ok,
    Late
};

[[nodiscard]] const char* toString (DemoRole role) noexcept;
[[nodiscard]] const char* toString (Mode1ClickSource src) noexcept;
[[nodiscard]] const char* toString (ArticulationTier tier) noexcept;
[[nodiscard]] const char* toString (TimingVerdict verdict) noexcept;
[[nodiscard]] const char* toString (audition::PhraseBuilderOptions::NoteSpeed speed) noexcept;

/** Classify an articulation as Core (bread-and-butter musical articulations) vs.
 *  Specialized (clusters, FX, rips, crescendos, swells, flutters, trills,
 *  phrases/words, percussion, rhythmic repetitions, etc.). */
[[nodiscard]] bool isCoreArticulation (const std::string&       instrumentName,
                                       const std::string&       articulationName,
                                       schemas::ArticulationType type) noexcept;

struct DemonstratorConfig
{
    DemoMode              mode       { DemoMode::CellViewer };
    int                   repeats    { 3 };  ///< Default: 3 in Mode 1, 2 in Mode 2
    int                   batchSize  { 20 };
    double                bpm        { 92.0 };
    Mode1ClickSource      clickSrc   { Mode1ClickSource::CellDetectedOnset };
    std::uint64_t         seed       { 0 };  ///< 0 = non-deterministic random_device
    std::string           filter;            ///< Optional case-insensitive substring filter on library/instrument/articulation
    std::vector<DemoRole> roles;             ///< Empty = all roles
    ArticulationTier      tier       { ArticulationTier::All };
    juce::File            reviewFile  { juce::File::getCurrentWorkingDirectory().getChildFile ("to_review.yaml") };
    juce::File            ratingsFile { juce::File::getCurrentWorkingDirectory().getChildFile ("timing_ratings.yaml") };
    std::vector<juce::File> planInputs;      ///< Directories containing batch_plan.yaml or direct yaml files
    bool                  showHelp   { false };
    std::string           parseError;
};

[[nodiscard]] DemonstratorConfig parseDemonstratorArgs (const juce::StringArray& args);
[[nodiscard]] std::string demonstratorUsageText();

/** One recorded cell from a measurement run manifest. */
struct RecordedCellRef
{
    std::string cellId;
    juce::File  wavFile;
    juce::File  featuresFile;
    int         pitch          { 60 };
    std::optional<int> startPitch;
    std::optional<std::string> direction; ///< "up" or "down"
    int         velocity       { 80 };
    int         cc1            { 80 };
    int         cc11           { 127 };
    int         repetition     { 0 };
};

/** One (instrument, articulation, role) pool item for uniform sampling. */
struct ArticulationPoolEntry
{
    std::string                  library;
    std::string                  instrument;
    std::string                  instrumentId;
    juce::File                   batchPlanFile;
    juce::File                   projectDir;
    juce::File                   runDir;
    schemas::BatchInstrument     batchInstrument;
    schemas::Articulation        articulation;
    DemoRole                     role { DemoRole::Sustain };
    schemas::ArticulationSummary summary;
    std::optional<schemas::ArticulationSummary> attackSummary; ///< For LegatoTransition: paired attack summary
    std::vector<RecordedCellRef> cells;
};

/** One concretely sampled tuple ready for Mode 1 or Mode 2 demonstration. */
struct DemoTuple
{
    std::size_t              poolIndex { 0 };
    std::string              library;
    std::string              instrument;
    std::string              instrumentId;
    juce::File               batchPlanFile;
    juce::File               projectDir;
    juce::File               runDir;
    schemas::BatchInstrument batchInstrument;
    schemas::Articulation    articulation;
    DemoRole                 role { DemoRole::Sustain };
    schemas::ArticulationSummary summary;

    // Concrete cell / performance parameters
    std::string              cellId;
    juce::File               wavFile;
    juce::File               featuresFile;
    int                      velocity       { 80 };
    int                      cc1            { 80 };
    int                      cc11           { 127 };
    int                      pitch          { 60 };
    std::optional<int>       startPitch;
    std::optional<int>       legatoInterval;
    bool                     directionUp    { true };

    // Resolved timing & playback metadata
    double                   aggregatedDelayMs       { 0.0 };  ///< Positive ms onset magnitude for this tuple's layer
    double                   aggregatedAttackDelayMs { 0.0 };  ///< For Mode 2 Legato: Note 1 attack delay (positive ms)
    std::string              layerLabel              { "overall" };
    std::optional<double>    cellDetectedDelayMs;              ///< Filled in Mode 1 after loading features/analysis
    audition::PhraseBuilderOptions::NoteSpeed noteSpeed { audition::PhraseBuilderOptions::NoteSpeed::Quarter };
    TimingVerdict            verdict                 { TimingVerdict::None };
};

/** Layer-aware recommended delay lookup (returns positive delay magnitude in ms). */
struct LayerDelayResult
{
    double      delayMs { 0.0 };
    std::string layerLabel { "overall" };
};

[[nodiscard]] LayerDelayResult resolveLayerAwareDelayMs (
    const schemas::ArticulationSummary& summary,
    const schemas::Articulation&        art,
    DemoRole                            role,
    int                                 velocity,
    int                                 cc1);

/** Measure the active sounding body duration (ms from WAV start to last 20 ms
 *  RMS window within -20 dB of peak) from a recorded WAV file.  Returns 0.0 on
 *  error or silence. */
[[nodiscard]] double measureWavActiveBodyMs (const juce::File& wavFile);

/** Choose a musical note speed for Mode 2 based on measured onset delay,
 *  optional WAV active-body duration (for Short articulations), articulation
 *  name (e.g. triplet/rhythmic repetitions), and BPM. */
[[nodiscard]] audition::PhraseBuilderOptions::NoteSpeed chooseSmartNoteSpeed (
    double             delayMs,
    DemoRole           role,
    double             bpm,
    double             shortActiveBodyMs = 0.0,
    const std::string& articulationName  = {},
    const std::string& instrumentName    = {}) noexcept;

/** Parse a cell_id (e.g. `legato__n64from60_up__v80__c1_80__c11_127__r0`) into a RecordedCellRef. */
[[nodiscard]] bool parseCellIdFields (const std::string& cellId, RecordedCellRef& out);

/** Catalog of all measured (instrument, articulation, role) entries across batch plans. */
class DemonstratorCatalog
{
public:
    struct LoadStats
    {
        int plansScanned      { 0 };
        int instrumentsLoaded { 0 };
        int poolEntries       { 0 };
        int totalCells        { 0 };
        std::vector<std::string> warnings;
    };

    LoadStats loadFromInputs (const std::vector<juce::File>& inputs,
                              const std::string&             filterSubstring = {},
                              const std::vector<DemoRole>&   allowedRoles    = {},
                              ArticulationTier               tier            = ArticulationTier::All);

    [[nodiscard]] bool empty() const noexcept { return pool.empty(); }
    [[nodiscard]] std::size_t size() const noexcept { return pool.size(); }
    [[nodiscard]] const std::vector<ArticulationPoolEntry>& entries() const noexcept { return pool; }

    /** Sample one DemoTuple uniformly across (instrument, articulation, role),
     *  then uniformly from that entry's recorded cells. */
    [[nodiscard]] DemoTuple sampleRandom (std::mt19937_64& rng, double bpm) const;

    /** Sample a batch of @a count random tuples. */
    [[nodiscard]] std::vector<DemoTuple> sampleBatch (std::mt19937_64& rng, int count, double bpm) const;

private:
    std::vector<ArticulationPoolEntry> pool;
};

/** Bounded back/forward history (retains up to kMaxBackSteps previous tuples). */
class DemoHistory
{
public:
    static constexpr std::size_t kMaxBackSteps = 10;

    void push (DemoTuple tuple);
    [[nodiscard]] bool empty() const noexcept { return items.empty(); }
    [[nodiscard]] std::size_t size() const noexcept { return items.size(); }
    [[nodiscard]] std::size_t currentIndex() const noexcept { return cursor; }
    /** 1-based monotonic session index of the current item (keeps incrementing past 11). */
    [[nodiscard]] std::size_t currentNumber() const noexcept { return items.empty() ? 0 : (baseNumber + cursor); }
    /** 1-based monotonic session index of the latest item in history. */
    [[nodiscard]] std::size_t latestNumber() const noexcept { return items.empty() ? 0 : (baseNumber + items.size() - 1); }
    [[nodiscard]] bool canGoBack() const noexcept { return ! items.empty() && cursor > 0; }
    [[nodiscard]] bool canGoForward() const noexcept { return ! items.empty() && (cursor + 1) < items.size(); }

    [[nodiscard]] const DemoTuple& current() const { return items[cursor]; }
    [[nodiscard]] DemoTuple&       current()       { return items[cursor]; }
    const DemoTuple& goBack();
    const DemoTuple& goForward();

private:
    std::deque<DemoTuple> items;
    std::size_t           cursor     { 0 };
    std::size_t           baseNumber { 1 };
};

/** Optional diagnostic files saved alongside a `to_review.yaml` entry. */
struct ReviewArtifacts
{
    juce::File screenshotFile;
    juce::File renderedMixWavFile;
    juce::File renderedDryWavFile;
};

/** Sibling directory for review artifacts (e.g. `to_review_artifacts/`). */
[[nodiscard]] juce::File reviewArtifactsDir (const juce::File& reviewFile);

/** Filename-safe `<timestamp>_<instrument>_<articulation>` stem for artifacts. */
[[nodiscard]] std::string makeReviewArtifactStem (const DemoTuple& tuple);

/** Write a stereo/multichannel float AudioBuffer to a 24-bit PCM WAV file. */
[[nodiscard]] bool writeWavFile24Bit (const juce::File&               dest,
                                      const juce::AudioBuffer<float>& buffer,
                                      double                          sampleRate,
                                      std::string&                    outError);

/** Append a flagged measurement record to `to_review.yaml`. Returns true on success. */
[[nodiscard]] bool appendReviewRecord (const juce::File&      reviewFile,
                                       const DemoTuple&       tuple,
                                       DemoMode               mode,
                                       double                 activeDelayMs,
                                       const std::string&     clickSourceLabel,
                                       const std::string&     comment,
                                       std::string&           outError,
                                       const ReviewArtifacts& artifacts = {});

/** Upsert (or remove when verdict == TimingVerdict::None) a timing verdict
 *  entry in `timing_ratings.yaml`, keyed by (mode, project_dir, articulation,
 *  role, cell_id, click_source).  Returns true on success. */
[[nodiscard]] bool saveTimingVerdictRecord (const juce::File&  ratingsFile,
                                            const DemoTuple&   tuple,
                                            DemoMode           mode,
                                            double             activeDelayMs,
                                            const std::string& clickSourceLabel,
                                            TimingVerdict      verdict,
                                            std::string&       outError);

}  // namespace vstdelayest::demonstrator
