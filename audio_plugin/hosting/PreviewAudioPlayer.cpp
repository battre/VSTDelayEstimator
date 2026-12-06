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
#include "PreviewAudioPlayer.h"

#include <algorithm>
#include <cmath>

namespace vstdelayest::hosting
{

void PreviewAudioPlayer::reclaimRetiredLocked()
{
    std::erase_if (retiredClips, [] (const std::shared_ptr<const Clip>& c)
    {
        return c.use_count() == 1;
    });
}

void PreviewAudioPlayer::playBuffer (const void*                     ownerTag,
                                      const juce::AudioBuffer<float>& buffer,
                                      const PlayOptions&              options)
{
    if (buffer.getNumChannels() <= 0
        || buffer.getNumSamples() <= 0
        || options.sampleRate <= 0.0)
    {
        stop (ownerTag);
        return;
    }

    auto clip              = std::make_shared<Clip>();
    clip->owner            = ownerTag;
    clip->buffer.makeCopyOf (buffer);
    clip->sourceSampleRate = options.sampleRate;
    clip->loop             = options.loop;

    const double totalSamples = static_cast<double> (buffer.getNumSamples());
    if (options.loop && options.loopEndSeconds > options.loopStartSeconds)
    {
        clip->loopStartSample = std::clamp (options.loopStartSeconds * options.sampleRate,
                                            0.0, totalSamples);
        clip->loopEndSample   = std::clamp (options.loopEndSeconds * options.sampleRate,
                                            clip->loopStartSample, totalSamples);
    }
    else
    {
        clip->loopStartSample = 0.0;
        clip->loopEndSample   = totalSamples;
    }

    const double startSample = std::clamp (options.startSeconds * options.sampleRate,
                                           0.0, totalSamples);
    const double startSec    = startSample / options.sampleRate;

    std::scoped_lock lock (clipMutex);
    clip->generation = nextGeneration++;
    if (publishedClip != nullptr)
        retiredClips.push_back (std::move (publishedClip));
    publishedClip = std::move (clip);
    reclaimRetiredLocked();

    currentOwner.store   (ownerTag, std::memory_order_release);
    positionSec.store    (startSec, std::memory_order_release);
    pendingSeekSec.store (startSec, std::memory_order_release);
    playing.store        (true,     std::memory_order_release);
}

void PreviewAudioPlayer::stop (const void* ownerTag)
{
    std::scoped_lock lock (clipMutex);
    if (ownerTag != nullptr
        && currentOwner.load (std::memory_order_acquire) != ownerTag)
        return;

    playing.store        (false,   std::memory_order_release);
    currentOwner.store   (nullptr, std::memory_order_release);
    positionSec.store    (0.0,     std::memory_order_release);
    pendingSeekSec.store (-1.0,    std::memory_order_release);

    if (publishedClip != nullptr)
        retiredClips.push_back (std::move (publishedClip));
    reclaimRetiredLocked();
}

void PreviewAudioPlayer::setPositionSeconds (const void* ownerTag, double seconds)
{
    if (ownerTag != nullptr
        && currentOwner.load (std::memory_order_acquire) != ownerTag)
        return;

    const double clamped = std::max (0.0, seconds);
    pendingSeekSec.store (clamped, std::memory_order_release);
    positionSec.store    (clamped, std::memory_order_release);
}

bool PreviewAudioPlayer::isPlaying (const void* ownerTag) const noexcept
{
    if (! playing.load (std::memory_order_acquire))
        return false;
    if (ownerTag != nullptr
        && currentOwner.load (std::memory_order_acquire) != ownerTag)
        return false;
    return true;
}

double PreviewAudioPlayer::getPositionSeconds (const void* ownerTag) const noexcept
{
    if (ownerTag != nullptr
        && currentOwner.load (std::memory_order_acquire) != ownerTag)
        return 0.0;
    return positionSec.load (std::memory_order_acquire);
}

void PreviewAudioPlayer::processBlock (juce::AudioBuffer<float>& outBuffer)
{
    const int numSamples  = outBuffer.getNumSamples();
    const int outChannels = outBuffer.getNumChannels();
    if (numSamples <= 0 || outChannels <= 0)
        return;

    // Adopt any new clip published by the message thread (or drop a stopped
    // clip).  Both operations keep the old clip's refcount >= 1 via
    // retiredClips, so zero deallocation occurs on the audio thread.
    {
        std::unique_lock<std::mutex> lock (clipMutex, std::try_to_lock);
        if (lock.owns_lock())
        {
            if (publishedClip == nullptr)
            {
                if (activeClip != nullptr)
                {
                    activeClip.reset();
                    lastGenerationSeen = 0;
                    readPosSamples     = 0.0;
                }
            }
            else if (publishedClip->generation != lastGenerationSeen)
            {
                activeClip         = publishedClip;
                lastGenerationSeen = activeClip->generation;
                const double seek  = pendingSeekSec.exchange (-1.0, std::memory_order_acq_rel);
                readPosSamples     = (seek >= 0.0)
                                         ? seek * activeClip->sourceSampleRate
                                         : 0.0;
            }
        }
    }

    if (! playing.load (std::memory_order_acquire) || activeClip == nullptr)
        return;

    const auto& clip        = *activeClip;
    const int   srcChannels = clip.buffer.getNumChannels();
    const int   srcLength   = clip.buffer.getNumSamples();
    if (srcChannels <= 0 || srcLength <= 0 || clip.sourceSampleRate <= 0.0)
        return;

    const double seekSec = pendingSeekSec.exchange (-1.0, std::memory_order_acq_rel);
    if (seekSec >= 0.0)
        readPosSamples = std::clamp (seekSec * clip.sourceSampleRate,
                                     0.0, static_cast<double> (srcLength));

    const double hostSr = hostSampleRate.load (std::memory_order_acquire);
    if (hostSr <= 0.0)
        return;

    const double step      = clip.sourceSampleRate / hostSr;
    const double loopStart = clip.loopStartSample;
    const double loopEnd   = clip.loopEndSample;
    const double endLimit  = clip.loop ? loopEnd : static_cast<double> (srcLength);

    bool finished = false;
    for (int i = 0; i < numSamples; ++i)
    {
        if (readPosSamples >= endLimit)
        {
            if (clip.loop && loopEnd > loopStart)
            {
                readPosSamples = loopStart
                    + std::fmod (readPosSamples - loopStart, loopEnd - loopStart);
            }
            else
            {
                finished = true;
                break;
            }
        }

        const int   idx0 = std::clamp (static_cast<int> (readPosSamples), 0, srcLength - 1);
        const int   idx1 = std::min (idx0 + 1, srcLength - 1);
        const float frac = static_cast<float> (readPosSamples - static_cast<double> (idx0));

        for (int ch = 0; ch < outChannels; ++ch)
        {
            const int    srcCh  = std::min (ch, srcChannels - 1);
            const float* rd     = clip.buffer.getReadPointer (srcCh);
            const float  sample = rd[idx0] + frac * (rd[idx1] - rd[idx0]);
            outBuffer.addSample (ch, i, sample);
        }

        readPosSamples += step;
    }

    if (finished)
    {
        playing.store     (false, std::memory_order_release);
        positionSec.store (static_cast<double> (srcLength) / clip.sourceSampleRate,
                           std::memory_order_release);
    }
    else
    {
        positionSec.store (readPosSamples / clip.sourceSampleRate,
                           std::memory_order_release);
    }
}

}  // namespace vstdelayest::hosting
