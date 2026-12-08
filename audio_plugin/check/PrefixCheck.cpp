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
#include "PrefixCheck.h"

#include <stdexcept>

#include "../measure/Features.h"
#include "../measure/MidiBuilders.h"
#include "../measure/OfflineRenderer.h"
#include "../measure/SampleConv.h"

namespace vstdelayest::check::PrefixCheck
{

namespace
{
constexpr int kPanicSettleMs = 5;
}

Result run (hosting::HostedPluginManager& mgr,
             std::uint32_t                  pluginId,
             const schemas::Articulation&   articulation,
             const Options&                 opts)
{
    auto* instance = mgr.getPluginInstance (pluginId);
    if (instance == nullptr)
        throw std::runtime_error ("PrefixCheck: plugin not loaded (id="
                                   + std::to_string (pluginId) + ")");

    juce::MidiBuffer midi;
    measure::appendPanic (midi, /*sampleStart*/ 0);

    const int prefixStart  = measure::msToSamples (kPanicSettleMs,  opts.sampleRate);
    const int tailStart    = measure::appendPrefix (midi, articulation,
                                                    prefixStart, opts.sampleRate);
    const int pdcSamples   = std::max (0, instance->getLatencySamples());
    const int totalSamples = tailStart + pdcSamples
                           + measure::msToSamples (opts.tailMs, opts.sampleRate);

    measure::OfflineRenderer::Options renderOpts;
    renderOpts.sampleRate  = opts.sampleRate;
    renderOpts.blockSize   = opts.blockSize;
    renderOpts.numChannels = std::min (2, std::max (1, instance->getTotalNumOutputChannels()));

    auto audio = measure::OfflineRenderer::render (mgr, pluginId, midi,
                                                     totalSamples, renderOpts);

    Result r;
    const float pk = measure::features::peak (audio, 0, audio.getNumSamples());
    r.peakDbfs = measure::features::linearToDbfs (pk);
    r.silent   = r.peakDbfs < opts.silenceFloorDbfs;
    r.audio    = std::move (audio);
    return r;
}

}  // namespace vstdelayest::check::PrefixCheck
