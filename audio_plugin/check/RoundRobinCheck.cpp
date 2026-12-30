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
#include "RoundRobinCheck.h"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <stdexcept>
#include <vector>

#include <juce_dsp/juce_dsp.h>

#include "../measure/MidiBuilders.h"
#include "../measure/OfflineRenderer.h"
#include "../measure/Pipeline.h"
#include "../measure/SampleConv.h"

namespace vstdelayest::check::RoundRobinCheck
{

namespace
{

constexpr int kPanicSettleMs = 5;

/** Build a smoothed amplitude envelope of an audio window: absolute sample
 *  values summed across channels and decimated by a small moving average.
 *
 *  We compare *envelopes* rather than raw samples because most synths and
 *  many sample libraries randomise voice phase per note-on, which would
 *  send a sample-by-sample correlation toward zero even when the timing /
 *  attack shape is identical.  For RR detection we care about whether the
 *  underlying sample content (envelope shape, harmonic balance) varies
 *  across repetitions, not phase noise. */
std::vector<float> envelopeOf (const juce::AudioBuffer<float>& audio,
                                 int startSample, int numSamples,
                                 int hopSamples = 480)  // 10 ms @ 48 k
{
    if (numSamples <= 0 || hopSamples <= 0)
        return {};
    const int hops = numSamples / hopSamples;
    std::vector<float> env;
    env.reserve (static_cast<std::size_t> (hops));
    const int channels = std::max (1, audio.getNumChannels());
    for (int h = 0; h < hops; ++h)
    {
        double sumSq = 0.0;
        for (int i = 0; i < hopSamples; ++i)
        {
            for (int ch = 0; ch < audio.getNumChannels(); ++ch)
            {
                const double s = audio.getReadPointer (ch)[startSample + h * hopSamples + i];
                sumSq += s * s;
            }
        }
        const double rms = std::sqrt (sumSq / (hopSamples * channels));
        env.push_back (static_cast<float> (rms));
    }
    return env;
}

/** Hann-windowed magnitude spectrum of @c numSamples starting at
 *  @c startSample, summed across channels.  Length-padded / truncated to
 *  @c fftSize.  We compare *spectra* in addition to envelopes because
 *  many percussive sample-library RR patches have identically-shaped
 *  loudness envelopes across hits even when the underlying samples
 *  differ — e.g. a "bartok snap" where every variant is a sharp attack
 *  + fast decay.  The spectrum exposes the harmonic content the
 *  envelope masks. */
std::vector<float> magnitudeSpectrumOf (const juce::AudioBuffer<float>& audio,
                                            int startSample, int numSamples,
                                            int fftSize)
{
    if (fftSize <= 0 || (fftSize & (fftSize - 1)) != 0)
        return {};
    if (numSamples <= 0 || startSample < 0)
        return {};

    const int order = juce::nextPowerOfTwo (fftSize) == fftSize
                          ? juce::roundToInt (std::log2 (static_cast<double> (fftSize)))
                          : 0;
    if (order <= 0)
        return {};

    juce::dsp::FFT fft (order);

    // FFT::performFrequencyOnlyForwardTransform wants a buffer of size
    // 2*fftSize: input in the first half, FFT writes magnitudes in the
    // first `fftSize/2 + 1` slots of the same buffer on return.
    std::vector<float> work (static_cast<std::size_t> (2 * fftSize), 0.0f);

    const int copyLen = std::min (fftSize,
                                      std::max (0, audio.getNumSamples() - startSample));
    const int channels = std::max (1, audio.getNumChannels());
    for (int i = 0; i < copyLen; ++i)
    {
        float mono = 0.0f;
        for (int ch = 0; ch < audio.getNumChannels(); ++ch)
            mono += audio.getReadPointer (ch)[startSample + i];
        work[(std::size_t) i] = mono / static_cast<float> (channels);
    }
    juce::dsp::WindowingFunction<float> window (
        static_cast<std::size_t> (fftSize),
        juce::dsp::WindowingFunction<float>::hann);
    window.multiplyWithWindowingTable (work.data(), static_cast<std::size_t> (fftSize));

    fft.performFrequencyOnlyForwardTransform (work.data());

    std::vector<float> mags (static_cast<std::size_t> (fftSize / 2));
    for (std::size_t i = 0; i < mags.size(); ++i)
        mags[i] = work[i];
    return mags;
}

/** Normalised cross-correlation between @a a and @a b at a single integer
 *  lag (in frames).  Positive @a lag shifts @a a forward relative to @a b
 *  (`a[lag + i]` vs `b[i]`); negative @a lag shifts @a b forward.  Returns
 *  0.0f if there is no valid overlap or either segment is silent. */
float nccAtLag (const std::vector<float>& a,
                const std::vector<float>& b,
                int                       lag)
{
    if (a.size() != b.size() || a.empty())
        return 0.0f;
    const std::size_t n     = a.size();
    const std::size_t shift = static_cast<std::size_t> (std::abs (lag));
    if (shift >= n)
        return 0.0f;

    const std::size_t overlap = n - shift;
    const std::size_t aStart  = (lag > 0) ? shift : 0u;
    const std::size_t bStart  = (lag < 0) ? shift : 0u;

    double sumAB = 0.0, sumAA = 0.0, sumBB = 0.0;
    for (std::size_t i = 0; i < overlap; ++i)
    {
        const double av = static_cast<double> (a[aStart + i]);
        const double bv = static_cast<double> (b[bStart + i]);
        sumAB += av * bv;
        sumAA += av * av;
        sumBB += bv * bv;
    }
    const double denom = std::sqrt (sumAA * sumBB);
    if (denom <= 0.0)
        return 0.0f;
    return static_cast<float> (sumAB / denom);
}

/** Normalised cross-correlation at zero shift.  Returns a value in [-1, 1];
 *  identical buffers give 1.0, uncorrelated buffers give ~0. */
float ncc (const std::vector<float>& a, const std::vector<float>& b)
{
    return nccAtLag (a, b, 0);
}

/** Maximum normalised cross-correlation over integer lags in
 *  `[-maxLag, +maxLag]`.  Used for RMS envelopes so small humanization /
 *  timing jitter (±1–2 envelope frames) on identical hits does not falsely
 *  inflate the round-robin count.  Spectral NCC stays strictly zero-lag. */
float nccWithLag (const std::vector<float>& a,
                  const std::vector<float>& b,
                  int                       maxLag)
{
    if (a.size() != b.size() || a.empty())
        return 0.0f;

    const int clampedMaxLag = std::max (0, maxLag);
    float best = nccAtLag (a, b, 0);
    for (int lag = -clampedMaxLag; lag <= clampedMaxLag; ++lag)
    {
        if (lag == 0)
            continue;
        const std::size_t shift = static_cast<std::size_t> (std::abs (lag));
        if (shift >= a.size())
            continue;
        const std::size_t overlap = a.size() - shift;
        // Guard against tiny overlaps on very short vectors where a 1–2
        // frame overlap could trivially correlate near 1.0.
        if (overlap < std::max<std::size_t> (4u, a.size() / 2u))
            continue;
        best = std::max (best, nccAtLag (a, b, lag));
    }
    return best;
}

/** Render one note-on / off + tail + PDC burst and return the @ref Fingerprint
 *  (envelope + spectrum) of its first @c compareWindowMs after `noteOn + pdcSamples`
 *  on the main stereo bus.  When @a sendPrefix is true (first hit of a probe),
 *  prepends panic + articulation keyswitch/CC prefix; subsequent hits omit both
 *  so plugins that reset their round-robin counter on keyswitch or CC121/123
 *  (e.g. Orchestral Tools SINE Player) advance naturally through all RRs. */
Fingerprint renderOneHit (hosting::HostedPluginManager& mgr,
                            std::uint32_t                  pluginId,
                            const schemas::Articulation&   articulation,
                            int                            midiNote,
                            int                            velocity,
                            bool                           sendPrefix,
                            const Options&                 opts,
                            const measure::OfflineRenderer::Options& renderOpts)
{
    auto* instance = mgr.getPluginInstance (pluginId);
    if (instance == nullptr)
        throw std::runtime_error ("RoundRobinCheck: plugin not loaded (id="
                                   + std::to_string (pluginId) + ")");

    juce::MidiBuffer midi;
    int noteOn = 0;
    if (sendPrefix)
    {
        measure::appendPanic (midi, 0);
        const int prefixStart = measure::msToSamples (kPanicSettleMs, opts.sampleRate);
        noteOn = measure::appendPrefix (midi, articulation,
                                        prefixStart, opts.sampleRate);
    }
    const int holdLen       = measure::msToSamples (opts.noteHoldMs, opts.sampleRate);
    const int tailLen       = measure::msToSamples (opts.tailMs,     opts.sampleRate);
    const int compareLen    = measure::msToSamples (opts.compareWindowMs, opts.sampleRate);
    const int prePdcSamples = std::max (0, instance->getLatencySamples());
    const auto velByte      = juce::uint8 (juce::jlimit (1, 127, velocity));

    int fingerprintAnchor = noteOn;
    int effectiveHoldLen = holdLen;
    if (opts.legatoTransition)
    {
        constexpr int kLegatoOverlapMs = 250;
        const int note1     = (midiNote - 2 >= 0) ? (midiNote - 2) : std::min (127, midiNote + 2);
        const int hold1Len  = measure::msToSamples (std::max (1, opts.legatoHoldFirstMs), opts.sampleRate);
        const int overlap   = measure::msToSamples (kLegatoOverlapMs, opts.sampleRate);
        // Ensure Note 2 stays held well past Note 1's release so slow legato
        // transitions never get cut off or trigger a release-return to Note 1.
        effectiveHoldLen    = std::max (holdLen, overlap + measure::msToSamples (150, opts.sampleRate));
        const int note2On   = noteOn + hold1Len;
        const int note1Off  = note2On + overlap;
        const int note2Off  = note2On + effectiveHoldLen;

        midi.addEvent (juce::MidiMessage::noteOn  (1, note1,    velByte), noteOn);
        midi.addEvent (juce::MidiMessage::noteOn  (1, midiNote, velByte), note2On);
        midi.addEvent (juce::MidiMessage::noteOff (1, note1),             note1Off);
        midi.addEvent (juce::MidiMessage::noteOff (1, midiNote),          note2Off);
        fingerprintAnchor = note2On;
    }
    else
    {
        const int noteOff = noteOn + holdLen;
        midi.addEvent (juce::MidiMessage::noteOn  (1, midiNote, velByte), noteOn);
        midi.addEvent (juce::MidiMessage::noteOff (1, midiNote), noteOff);
        if (articulation.type == schemas::ArticulationType::Trill)
        {
            const int partner = (midiNote + 2 <= 127) ? (midiNote + 2) : std::max (0, midiNote - 2);
            const int note2On = noteOn + std::max (1, measure::msToSamples (15, opts.sampleRate));
            midi.addEvent (juce::MidiMessage::noteOn  (1, partner, velByte), note2On);
            midi.addEvent (juce::MidiMessage::noteOff (1, partner), noteOff);
        }
    }

    const int totalSamples = fingerprintAnchor + std::max (effectiveHoldLen + tailLen, compareLen) + prePdcSamples;
    auto audio = measure::OfflineRenderer::render (mgr, pluginId, midi,
                                                     totalSamples, renderOpts);

    // Re-query PDC after render in case prepareToPlay() or a prefix keyswitch
    // updated the plugin's reported latency.
    const int pdcSamples = std::max (0, instance->getLatencySamples());
    const int sliceStart = fingerprintAnchor + pdcSamples;
    const int sliceLen   = std::min (compareLen,
                                     audio.getNumSamples() - sliceStart);
    if (sliceLen <= 0)
        throw std::runtime_error ("RoundRobinCheck: rendered buffer shorter than compare window");

    // Trim to the main stereo bus (channels 0..min(2, numCh)) so multi-out
    // instruments (e.g. 16/32-out Kontakt) don't attenuate hits with silent
    // auxiliary outputs.
    const auto stereoHit = measure::sliceMainStereoBus (audio, sliceStart, sliceLen);
    const int  hopSamples = std::max (1, measure::msToSamples (10, opts.sampleRate));

    // Anchor the FFT window around the actual peak inside stereoHit so
    // high-onset-latency libraries (e.g. 125–250 ms pre-roll) inspect the
    // real note transient rather than pre-roll silence or prior reverb tail.
    const int nSamp = stereoHit.getNumSamples();
    const int nCh   = stereoHit.getNumChannels();
    int   peakSample = 0;
    float peakAbs    = 0.0f;
    for (int i = 0; i < nSamp; ++i)
    {
        float v = 0.0f;
        for (int ch = 0; ch < nCh; ++ch)
            v += std::abs (stereoHit.getReadPointer (ch)[i]);
        if (v > peakAbs)
        {
            peakAbs    = v;
            peakSample = i;
        }
    }
    const int maxFftStart = std::max (0, nSamp - opts.spectrumFftSize);
    const int fftStart    = std::clamp (peakSample - opts.spectrumFftSize / 4, 0, maxFftStart);

    Fingerprint fp;
    fp.envelope = envelopeOf (stereoHit, 0, nSamp, hopSamples);
    fp.spectrum = magnitudeSpectrumOf (stereoHit, fftStart, nSamp - fftStart,
                                       opts.spectrumFftSize);
    return fp;
}

/** Decide cyclic / random / inconclusive from the chronological hit log
 *  and the variant-first-hit table.
 *
 *  Cyclic = every strike's variant index follows the next slot of the
 *  cycle established by the first variantCount distinct hits.  E.g. with
 *  variants {1, 2, 3} discovered at hits 1..3, hit 4 should be variant 1,
 *  hit 5 should be variant 2, etc.  Any deviation flips the verdict to
 *  Random.
 *
 *  Inconclusive = fewer than 2 strikes (we just don't have enough data
 *  to distinguish a cycle from random — even a 1-strike result that
 *  happens to "fit" the cycle is too weak to commit to). */
Ordering classifyOrdering (const std::vector<HitOutcome>& hits, int variantCount)
{
    int strikes = 0;
    for (const auto& h : hits) if (h.isStrike) ++strikes;
    if (strikes < 2 || variantCount <= 0)
        return Ordering::Inconclusive;

    bool cyclic = true;
    for (std::size_t i = 0; i < hits.size(); ++i)
    {
        if (! hits[i].isStrike) continue;
        // hits are 1-based: hit at position (i+1) under a strict cycle
        // would be variants[((i+1)-1) % variantCount + 1].
        const int expected = static_cast<int> (
            i % static_cast<std::size_t> (variantCount)) + 1;
        if (hits[i].variantIndex != expected)
        {
            cyclic = false;
            break;
        }
    }
    return cyclic ? Ordering::Cyclic : Ordering::Random;
}

int chooseSuggestion (int variantCount, Ordering ordering, bool hitMaxWithoutStrike)
{
    if (hitMaxWithoutStrike)
        return std::max (6, variantCount);   // lower bound; oversample anyway
    if (variantCount <= 1)
        return 1;
    switch (ordering)
    {
        case Ordering::Cyclic:        return variantCount;       // one full cycle
        case Ordering::Random:        return std::max (6, variantCount);
        case Ordering::Inconclusive:  return std::max (6, variantCount);
    }
    return std::max (6, variantCount);
}

void populateLegacyFields (Result& result)
{
    if (! result.pairwiseCorrelations.empty())
    {
        const double sum = std::accumulate (result.pairwiseCorrelations.begin(),
                                              result.pairwiseCorrelations.end(),
                                              0.0);
        result.meanCorrelation = static_cast<float> (
            sum / static_cast<double> (result.pairwiseCorrelations.size()));
    }
    else if (result.variantCount <= 1)
    {
        // No cross-comparisons happened (e.g. single-hit run): a
        // single-variant patch correlates with itself perfectly.
        result.meanCorrelation = 1.0f;
    }

    if      (result.variantCount <= 1) result.verdict = Verdict::None;
    else if (result.variantCount <= 4) result.verdict = Verdict::Partial;
    else                                result.verdict = Verdict::Distinct;
}

}  // namespace

const char* orderingToString (Ordering o) noexcept
{
    switch (o)
    {
        case Ordering::Cyclic:        return "cyclic";
        case Ordering::Random:        return "random";
        case Ordering::Inconclusive:  return "inconclusive";
    }
    return "inconclusive";
}

Result classifyHits (const std::vector<Fingerprint>& hitFingerprints,
                      const Options&                  opts)
{
    Result result;
    if (hitFingerprints.empty())
    {
        populateLegacyFields (result);
        return result;
    }

    // Walk the hits one at a time, growing the variant list and recording
    // strikes until we either run out of hits or exceed maxStrikes.
    std::vector<const Fingerprint*> variantFps;
    int strikes = 0;
    for (std::size_t i = 0; i < hitFingerprints.size(); ++i)
    {
        const auto& hit = hitFingerprints[i];
        int matchIdx = -1;
        for (std::size_t v = 0; v < variantFps.size(); ++v)
        {
            const float envCorr = nccWithLag (hit.envelope, variantFps[v]->envelope,
                                               opts.envelopeMaxLagFrames);
            result.pairwiseCorrelations.push_back (envCorr);

            if (envCorr < opts.sameThreshold)
                continue;

            // Envelope passed; now require the spectrum to also match
            // when both fingerprints carry a spectrum.  Skipping the
            // spectrum check when either side is empty keeps the
            // envelope-only test API working unchanged.
            if (! hit.spectrum.empty() && ! variantFps[v]->spectrum.empty())
            {
                const float specCorr = ncc (hit.spectrum, variantFps[v]->spectrum);
                if (specCorr < opts.sameSpecThreshold)
                    continue;
            }

            if (matchIdx < 0)
                matchIdx = static_cast<int> (v);
        }

        if (matchIdx < 0)
        {
            variantFps.push_back (&hit);
            const int variantIdx = static_cast<int> (variantFps.size());
            result.hits.push_back ({ variantIdx, /*isStrike*/ false });
            result.variantFirstHit.push_back (static_cast<int> (i) + 1);
        }
        else
        {
            result.hits.push_back ({ matchIdx + 1, /*isStrike*/ true });
            ++strikes;
            if (strikes >= opts.maxStrikes)
                break;
        }
    }

    result.hitsProbed         = static_cast<int> (result.hits.size());
    result.strikes            = strikes;
    result.variantCount       = static_cast<int> (variantFps.size());
    result.hitMaxWithoutStrike = (strikes == 0
                                       && result.hitsProbed == opts.maxHits);
    result.ordering           = classifyOrdering (result.hits, result.variantCount);
    result.suggestedRepetitions = chooseSuggestion (result.variantCount,
                                                       result.ordering,
                                                       result.hitMaxWithoutStrike);

    populateLegacyFields (result);
    return result;
}

Result classifyHits (const std::vector<std::vector<float>>& hitEnvelopes,
                      const Options&                          opts)
{
    std::vector<Fingerprint> fps;
    fps.reserve (hitEnvelopes.size());
    for (const auto& env : hitEnvelopes)
        fps.push_back (Fingerprint { env, /*spectrum*/ {} });
    return classifyHits (fps, opts);
}

Result run (hosting::HostedPluginManager& mgr,
             std::uint32_t                  pluginId,
             const schemas::Articulation&   articulation,
             int                            midiNote,
             int                            velocity,
             const Options&                 opts)
{
    if (opts.maxHits < 2)
        throw std::runtime_error ("RoundRobinCheck: maxHits must be >= 2");
    if (opts.maxStrikes < 1)
        throw std::runtime_error ("RoundRobinCheck: maxStrikes must be >= 1");

    auto* instance = mgr.getPluginInstance (pluginId);
    if (instance == nullptr)
        throw std::runtime_error ("RoundRobinCheck: plugin not loaded (id="
                                   + std::to_string (pluginId) + ")");

    measure::OfflineRenderer::Options renderOpts;
    renderOpts.sampleRate  = opts.sampleRate;
    renderOpts.blockSize   = opts.blockSize;
    renderOpts.numChannels = std::min (2, std::max (1, instance->getTotalNumOutputChannels()));

    // Render hits one at a time and dispatch to the pure-function
    // classifier — keeps the strike / cyclic / random logic testable
    // without spinning up a plugin host.  We stop early on strikes by
    // letting classifyHits decide the cut-off, but we never render past
    // maxHits to keep the worst case bounded.
    std::vector<Fingerprint> fingerprints;
    fingerprints.reserve (static_cast<std::size_t> (opts.maxHits));

    bool prefixSent = false;
    for (int w = 0; w < opts.warmupHits; ++w)
    {
        (void) renderOneHit (mgr, pluginId, articulation,
                             midiNote, velocity,
                             /*sendPrefix=*/(! prefixSent),
                             opts, renderOpts);
        prefixSent = true;
    }

    for (int hit = 0; hit < opts.maxHits; ++hit)
    {
        fingerprints.push_back (renderOneHit (mgr, pluginId, articulation,
                                                midiNote, velocity,
                                                /*sendPrefix=*/(! prefixSent),
                                                opts, renderOpts));
        prefixSent = true;

        // Re-classify after each hit so we can break early on maxStrikes
        // — saves rendering 11 hits when 5 will do.
        const auto partial = classifyHits (fingerprints, opts);
        if (partial.strikes >= opts.maxStrikes)
            return partial;
    }

    return classifyHits (fingerprints, opts);
}

}  // namespace vstdelayest::check::RoundRobinCheck
