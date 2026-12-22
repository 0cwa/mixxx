#include "engine/readaheadmanager.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include "audio/frame.h"
#include "engine/cachingreader/cachingreader.h"
#include "engine/controls/cuecontrol.h"
#include "engine/controls/loopingcontrol.h"
#include "engine/controls/ratecontrol.h"
#include "util/defs.h"
#include "util/sample.h"

ReadAheadManager::ReadAheadManager()
        : m_pLoopingControl(nullptr),
          m_pCueControl(nullptr),
          m_pRateControl(nullptr),
          m_currentPosition(0),
          m_pReader(nullptr),
          m_pCrossFadeBuffer(SampleUtil::alloc(MAX_BUFFER_LEN)),
          m_fadeOutSamples(0),
          m_unfadedContextFrames(0),
          m_jumpCrossFaded(false),
          m_cacheMissCount(0),
          m_cacheMissExpected(false) {
    // For testing only: ReadAheadManagerMock
}

ReadAheadManager::ReadAheadManager(CachingReader* pReader,
        LoopingControl* pLoopingControl,
        CueControl* pCueControl)
        : m_pLoopingControl(pLoopingControl),
          m_pCueControl(pCueControl),
          m_pRateControl(nullptr),
          m_currentPosition(0),
          m_pReader(pReader),
          m_pCrossFadeBuffer(SampleUtil::alloc(MAX_BUFFER_LEN)),
          m_fadeOutSamples(0),
          m_unfadedContextFrames(0),
          m_jumpCrossFaded(false),
          m_cacheMissCount(0),
          m_cacheMissExpected(false) {
    DEBUG_ASSERT(m_pLoopingControl != nullptr);
    DEBUG_ASSERT(m_pCueControl != nullptr);
    DEBUG_ASSERT(m_pReader != nullptr);
}

ReadAheadManager::~ReadAheadManager() {
    SampleUtil::free(m_pCrossFadeBuffer);
}

SINT ReadAheadManager::getNextSamples(double dRate,
        CSAMPLE* pOutput,
        SINT requested_samples,
        mixxx::audio::ChannelCount channelCount) {
    m_unfadedContextFrames = 0;
    return readNextSamples(dRate, pOutput, requested_samples, channelCount, 0);
}

SINT ReadAheadManager::getNextSamplesUnfaded(double dRate,
        CSAMPLE* pOutput,
        SINT requested_samples,
        mixxx::audio::ChannelCount channelCount,
        SINT grainFrames,
        SINT contextFrames,
        UnfadedRead* pRead) {
    m_unfadedContextFrames = contextFrames;
    pRead->crossFaded = m_jumpCrossFaded;
    pRead->startFrame = SampleUtil::roundPlayPosToFrameStart(
                                m_currentPosition, channelCount) /
            channelCount;
    const SINT samples = readNextSamples(dRate,
            pOutput,
            requested_samples,
            channelCount,
            math_max<SINT>(grainFrames, 1));

    const auto loopStart = dRate < 0 ? m_nextTriggerPosition : m_nextTargetPosition;
    const auto loopEnd = dRate < 0 ? m_nextTargetPosition : m_nextTriggerPosition;
    pRead->inLoop = loopStart.isValid() && loopEnd.isValid() && loopStart < loopEnd;
    if (pRead->inLoop) {
        pRead->loopStartFrame = static_cast<SINT>(std::lround(loopStart.value()));
        pRead->loopEndFrame = static_cast<SINT>(std::lround(loopEnd.value()));
        const auto trackEnd = m_pLoopingControl->getTrackFrame();
        if (trackEnd.isValid()) {
            pRead->trackEndFrame = static_cast<SINT>(trackEnd.toLowerFrameBoundary().value());
        }
    }
    return samples;
}

CachingReader::ReadResult ReadAheadManager::readTrackFrames(SINT startFrame,
        SINT numFrames,
        bool reverse,
        CSAMPLE* pOutput,
        mixxx::audio::ChannelCount channelCount) {
    const SINT numSamples = numFrames * channelCount;
    const auto result = m_pReader->read(
            startFrame * channelCount, numSamples, reverse, pOutput, channelCount);
    if (result == CachingReader::ReadResult::UNAVAILABLE) {
        SampleUtil::clear(pOutput, numSamples);
    }
    return result;
}

bool ReadAheadManager::canJumpUnfaded(bool reverse, SINT grainFrames) const {
    const double loopFrames = reverse
            ? m_nextTargetPosition - m_nextTriggerPosition
            : m_nextTriggerPosition - m_nextTargetPosition;
    if (loopFrames > 0 && loopFrames < grainFrames) {
        return false;
    }
    // Without audio on the other side of both ends, there is nothing to join
    const auto firstPosition = std::min(m_nextTriggerPosition, m_nextTargetPosition);
    const auto lastPosition = std::max(m_nextTriggerPosition, m_nextTargetPosition);
    const auto trackEndPosition = m_pLoopingControl->getTrackFrame();
    return firstPosition - mixxx::audio::kStartFramePos >= grainFrames / 2 &&
            (!trackEndPosition.isValid() ||
                    trackEndPosition - lastPosition >= grainFrames / 2);
}

SINT ReadAheadManager::readNextSamples(double dRate,
        CSAMPLE* pOutput,
        SINT requested_samples,
        mixxx::audio::ChannelCount channelCount,
        SINT unfadedGrainFrames) {
    // qDebug() << "getNextSamples:" << m_currentPosition << requested_samples;

    int modSamples = requested_samples % channelCount;
    if (modSamples != 0) {
        qDebug() << "ERROR: Non-aligned requested_samples to ReadAheadManager::getNextSamples";
        requested_samples -= modSamples;
    }
    bool in_reverse = dRate < 0;

    mixxx::audio::FramePos targetPosition;
    // A loop (beat loop or track on repeat) will only limit the amount we
    // can read in one shot.
    const mixxx::audio::FramePos loopTriggerPosition =
            m_pLoopingControl->nextTrigger(in_reverse,
                    mixxx::audio::FramePos::fromSamplePosMaybeInvalid(
                            m_currentPosition, channelCount),
                    &targetPosition);
    const double loop_trigger = loopTriggerPosition.toSamplePosMaybeInvalid(channelCount);
    double target = targetPosition.toSamplePosMaybeInvalid(channelCount);

    // Distance to the next trigger, if there is one ahead
    bool triggerAhead = false;
    SINT preseek_samples = 0;
    double samplesToSeekTrigger = 0.0;

    if (loop_trigger != kNoTrigger) {
        samplesToSeekTrigger = in_reverse ? m_currentPosition - loop_trigger
                                          : loop_trigger - m_currentPosition;
        if (samplesToSeekTrigger >= 0.0) {
            // We can only read whole frames from the reader.
            // Use ceil here, to be sure to reach the loop trigger.
            preseek_samples = SampleUtil::ceilPlayPosToFrameStart(
                    samplesToSeekTrigger, channelCount);
            triggerAhead = true;
        }
    }

    mixxx::audio::FramePos jumpTargetPosition;
    // A saved jump cue will only limit the amount we can read in one shot.
    const mixxx::audio::FramePos jumpTriggerPosition =
            m_pCueControl->nextTrigger(in_reverse,
                    mixxx::audio::FramePos::fromSamplePosMaybeInvalid(
                            m_currentPosition, channelCount),
                    &jumpTargetPosition,
                    static_cast<mixxx::audio::FrameDiff_t>(requested_samples / channelCount));
    double jump_trigger = jumpTriggerPosition.toSamplePosMaybeInvalid(channelCount);

    // If there is both a loop and saved jump that are armed, and they both
    // cancel each other (Loop from A -> B, jump from A -> B), we no-op the jump
    // to prevent an infinite silent play loop
    if (jump_trigger != kNoTrigger && loop_trigger != kNoTrigger &&
            jumpTriggerPosition == targetPosition &&
            loopTriggerPosition == jumpTargetPosition) {
        jump_trigger = kNoTrigger;
    }

    mixxx::audio::FramePos triggerPosition = loopTriggerPosition;
    if (jump_trigger != kNoTrigger) {
        const double samplesToJumpTrigger = in_reverse
                ? m_currentPosition - jump_trigger
                : jump_trigger - m_currentPosition;
        if (samplesToJumpTrigger >= 0.0) {
            // We can only read whole frames from the reader.
            // Use ceil here, to be sure to reach the jump trigger.
            const SINT prejump_samples = SampleUtil::ceilPlayPosToFrameStart(
                    samplesToJumpTrigger, channelCount);
            // A loop end may be before the jump. If the jump is first, this
            // should be our new target
            if (!triggerAhead || prejump_samples < preseek_samples) {
                triggerAhead = true;
                preseek_samples = prejump_samples;
                samplesToSeekTrigger = samplesToJumpTrigger;
                target = jumpTargetPosition.toSamplePosMaybeInvalid(channelCount);
                targetPosition = jumpTargetPosition;
                triggerPosition = jumpTriggerPosition;
            }
        }
    }

    // By default, we are reading as many samples as requested, but not beyond
    // the trigger
    const bool reachedTrigger = triggerAhead && preseek_samples <= requested_samples;
    const SINT samples_from_reader = reachedTrigger ? preseek_samples : requested_samples;

    // Sanity checks.
    VERIFY_OR_DEBUG_ASSERT(samples_from_reader >= 0) {
        qDebug() << "Need negative samples in ReadAheadManager::getNextSamples. Ignoring read";
        return 0;
    }

    SINT start_sample = SampleUtil::roundPlayPosToFrameStart(
            m_currentPosition, channelCount);

    const auto readResult = m_pReader->read(
            start_sample, samples_from_reader, in_reverse, pOutput, channelCount);
    if (readResult == CachingReader::ReadResult::UNAVAILABLE) {
        // Cache miss - no samples written
        SampleUtil::clear(pOutput, samples_from_reader);
        // Set the cache miss flag to decide when to apply ramping
        // after the following read attempts.
        m_cacheMissCount++;
    } else if (m_cacheMissCount > 0) {
        // Previous read was a cache miss, but now we got something back.
        // Apply ramping gain, because the last buffer has unwanted silence
        // and new samples without fading are causing a pop.
        SampleUtil::applyRampingGain(pOutput,
                CSAMPLE_GAIN_ZERO,
                CSAMPLE_GAIN_ONE,
                samples_from_reader);
        // Reset the cache miss flag, because we are now back on track.
        if (!m_cacheMissExpected) {
            qDebug() << "ReadAheadManager: continue after number cache misses:" << m_cacheMissCount;
        }
        m_cacheMissCount = 0;
        m_cacheMissExpected = false;
    }

    m_nextTriggerPosition = triggerAhead ? triggerPosition : mixxx::audio::kInvalidFramePos;
    m_nextTargetPosition = triggerAhead ? targetPosition : mixxx::audio::kInvalidFramePos;
    double positionAfterSeek = target;
    if (triggerAhead && preseek_samples > 0) {
        // we are up to one frame ahead of the loop trigger
        const double overshoot = preseek_samples - samplesToSeekTrigger;
        // start the loop later accordingly to be sure the loop length is as desired
        // e.g. exactly one bar.
        positionAfterSeek += overshoot;

        // Example in frames;
        // loop start 1.1 loop end 3.3 loop length 2.2
        // m_currentPosition samplesToLoopTrigger preloop_samples
        // 2.0               1.3                  2
        // 1.8               1.5                  2
        // 1.6               1.7                  2
        // 1.4               1.9                  2
        // 1.2               2.1                  3
        // Average preloop_samples = 2.2
    }

    // Crossfade the last samples before the trigger with the samples before the
    // target. This may take more than one read.
    const SINT fadeOffset = math_max<SINT>(
            preseek_samples - kCrossFadeFrames * channelCount, 0);
    const bool crossFadeJump = m_nextTargetPosition.isValid() &&
            !(unfadedGrainFrames > 0 &&
                    canJumpUnfaded(in_reverse, unfadedGrainFrames));
    const SINT fadeInSamples = crossFadeJump
            ? samples_from_reader - fadeOffset
            : 0;
    SINT fadeInStart = 0;
    if (fadeInSamples > 0) {
        const SINT samplesToTarget = preseek_samples - fadeOffset;
        fadeInStart = SampleUtil::roundPlayPosToFrameStart(positionAfterSeek +
                        (in_reverse ? samplesToTarget : -samplesToTarget),
                channelCount);
    }

    if (fadeInSamples > 0 && m_fadeOutSamples > 0 && fadeInStart == m_fadeOut.sample) {
        // We are approaching the previous target again, for example after
        // changing the direction twice while scratching. Resume that crossfade
        // instead of starting a second one with the same samples. m_fadeOut is
        // mixed on top of m_fadeIn, so convert the gains to keep both levels.
        const CSAMPLE_GAIN fadeInLevel =
                m_fadeIn.gain * (CSAMPLE_GAIN_ONE - m_fadeOut.gain);
        std::swap(m_fadeIn, m_fadeOut);
        m_fadeIn.gain /= CSAMPLE_GAIN_ONE - fadeInLevel;
        m_fadeOut.gain = fadeInLevel;
        m_fadeOutSamples = SampleUtil::ceilPlayPosToFrameStart(
                m_fadeOut.gain * kCrossFadeFrames * channelCount, channelCount);
    }

    if (m_fadeIn.gain > CSAMPLE_GAIN_ZERO &&
            (fadeInSamples <= 0 || fadeInStart != m_fadeIn.sample)) {
        // The loop or jump was disabled or moved during the crossfade. Fade the
        // samples out again, independent of a crossfade to the new target. Only
        // a second change before this has finished cuts the fade out short.
        m_fadeOut = m_fadeIn;
        m_fadeOutSamples = SampleUtil::ceilPlayPosToFrameStart(
                m_fadeOut.gain * kCrossFadeFrames * channelCount, channelCount);
        m_fadeIn = CrossFade{};
    }

    if (fadeInSamples > 0) {
        // Ramp from the current gain to one at the trigger. This gives the same
        // result for any read size. If the trigger is less than kCrossFadeFrames
        // ahead when the loop is enabled, the ramp is steeper to still reach it.
        m_fadeIn.sample = fadeInStart;
        const CSAMPLE_GAIN newGain = reachedTrigger
                ? CSAMPLE_GAIN_ONE
                : m_fadeIn.gain +
                        (CSAMPLE_GAIN_ONE - m_fadeIn.gain) * fadeInSamples /
                                (preseek_samples - fadeOffset);
        crossFade(&m_fadeIn,
                pOutput + fadeOffset,
                fadeInSamples,
                newGain,
                in_reverse,
                channelCount);
    }

    const SINT fadeOutSamples = math_min(m_fadeOutSamples, samples_from_reader);
    if (fadeOutSamples > 0) {
        m_fadeOutSamples -= fadeOutSamples;
        crossFade(&m_fadeOut,
                pOutput,
                fadeOutSamples,
                m_fadeOut.gain * m_fadeOutSamples / (m_fadeOutSamples + fadeOutSamples),
                in_reverse,
                channelCount);
    }

    // Increment or decrement current read-ahead position
    // Mixing int and double here is desired, because the fractional frame should
    // be resist
    if (in_reverse) {
        addReadLogEntry(m_currentPosition, m_currentPosition - samples_from_reader);
        m_currentPosition -= samples_from_reader;
    } else {
        addReadLogEntry(m_currentPosition, m_currentPosition + samples_from_reader);
        m_currentPosition += samples_from_reader;
    }

    // Activate on this trigger if necessary
    if (reachedTrigger) {
        DEBUG_ASSERT(target != kNoTrigger);
        if (m_pRateControl) {
            m_pRateControl->notifyWrapAround(triggerPosition, targetPosition);
        }
        // TODO probably also useful for hotcue_X_indicator in CueControl::updateIndicators()

        m_jumpCrossFaded = fadeInSamples > 0;

        // Jump to other end of loop or track.
        m_currentPosition = positionAfterSeek;

        if (m_fadeIn.cacheMiss) {
            qDebug() << "ERROR: Couldn't get all needed samples for crossfade.";
            // We have faded to silence. Set the cache miss flag to apply ramping
            // after the following read attempts.
            m_cacheMissCount++;
        }
        m_fadeIn = CrossFade{};
    }

    // qDebug() << "read" << m_currentPosition << samples_from_reader;
    return samples_from_reader;
}

void ReadAheadManager::crossFade(CrossFade* pFade,
        CSAMPLE* pOutput,
        SINT numSamples,
        CSAMPLE_GAIN newGain,
        bool reverse,
        mixxx::audio::ChannelCount channelCount) {
    // Outside of the track the reader returns silence. After a cache miss we
    // continue with silence as well, even if the samples become available.
    if (!pFade->cacheMiss &&
            m_pReader->read(pFade->sample,
                    numSamples,
                    reverse,
                    m_pCrossFadeBuffer,
                    channelCount) == CachingReader::ReadResult::UNAVAILABLE) {
        pFade->cacheMiss = true;
    }
    SampleUtil::applyRampingGain(pOutput,
            CSAMPLE_GAIN_ONE - pFade->gain,
            CSAMPLE_GAIN_ONE - newGain,
            numSamples);
    if (!pFade->cacheMiss) {
        SampleUtil::addWithRampingGain(pOutput,
                m_pCrossFadeBuffer,
                pFade->gain,
                newGain,
                numSamples);
    }
    pFade->sample += reverse ? -numSamples : numSamples;
    pFade->gain = newGain;
}

void ReadAheadManager::addRateControl(RateControl* pRateControl) {
    m_pRateControl = pRateControl;
}

// Not thread-save, call from engine thread only
void ReadAheadManager::notifySeek(double seekPosition) {
    m_currentPosition = seekPosition;
    m_cacheMissCount = 0;
    m_cacheMissExpected = true;
    m_fadeIn = CrossFade{};
    m_fadeOutSamples = 0;
    m_jumpCrossFaded = false;
    m_nextTriggerPosition = mixxx::audio::kInvalidFramePos;
    m_nextTargetPosition = mixxx::audio::kInvalidFramePos;
    m_readAheadLog.clear();
}

void ReadAheadManager::hintReader(double dRate,
        gsl::not_null<HintVector*> pHintList,
        mixxx::audio::ChannelCount channelCount) {
    bool in_reverse = dRate < 0;
    Hint current_position;

    // SoundTouch can read up to 2 chunks ahead. Always keep 2 chunks ahead in
    // cache.
    SINT frameCountToCache = 2 * CachingReaderChunk::kFrames;
    current_position.frameCount = frameCountToCache;

    // this called after the precious chunk was consumed
    if (in_reverse) {
        current_position.frame =
                static_cast<SINT>(ceil(m_currentPosition / channelCount)) -
                frameCountToCache;
    } else {
        current_position.frame =
                static_cast<SINT>(floor(m_currentPosition / channelCount));
    }

    // If we are trying to cache before the start of the track,
    // Then we don't need to cache because it's all zeros!
    if (current_position.frame + current_position.frameCount >= 0) {
        // top priority, we need to read this data immediately
        current_position.type = Hint::Type::CurrentPosition;
        pHintList->append(current_position);
    }

    if (m_nextTargetPosition.isValid() && m_unfadedContextFrames > 0) {
        // The scaler reads on both sides of the trigger and of the target
        for (const auto position : {m_nextTriggerPosition, m_nextTargetPosition}) {
            const SINT frame = static_cast<SINT>(position.toLowerFrameBoundary().value());
            pHintList->append(Hint{
                    frame - m_unfadedContextFrames,
                    2 * m_unfadedContextFrames,
                    Hint::Type::LoopStartEnabled});
        }
    } else if (m_nextTargetPosition.isValid()) {
        // The samples for the crossfade are located before the target and may
        // be in a chunk that is not covered by the hints for the target itself.
        const SINT targetFrame = static_cast<SINT>(
                m_nextTargetPosition.toLowerFrameBoundary().value());
        pHintList->append(Hint{
                in_reverse ? targetFrame : targetFrame - kCrossFadeFrames,
                kCrossFadeFrames + 1,
                Hint::Type::LoopStartEnabled});
    }
}

// Not thread-save, call from engine thread only
void ReadAheadManager::addReadLogEntry(double virtualPlaypositionStart,
                                       double virtualPlaypositionEndNonInclusive) {
    ReadLogEntry newEntry(virtualPlaypositionStart,
                          virtualPlaypositionEndNonInclusive);
    if (m_readAheadLog.size() > 0) {
        ReadLogEntry& last = m_readAheadLog.back();
        if (last.merge(newEntry)) {
            return;
        }
    }
    m_readAheadLog.push_back(newEntry);
}

// Not thread-save, call from engine thread only
double ReadAheadManager::getFilePlaypositionFromLog(
        double currentFilePlayposition,
        double numConsumedSamples) {
    if (numConsumedSamples == 0) {
        return currentFilePlayposition;
    }

    if (m_readAheadLog.size() == 0) {
        // No log entries to read from.
        qDebug() << this << "No read ahead log entries to read from. Case not currently handled.";
        // TODO(rryan) log through a stats pipe eventually
        return currentFilePlayposition;
    }

    double filePlayposition = 0;
    while (m_readAheadLog.size() > 0 && numConsumedSamples > 0) {
        ReadLogEntry& entry = m_readAheadLog.front();
        // Advance our idea of the current virtual playposition to this
        // ReadLogEntry's start position.
        filePlayposition = entry.advancePlayposition(&numConsumedSamples);

        if (entry.length() == 0) {
            // This entry is empty now.
            m_readAheadLog.pop_front();
        }
    }

    return filePlayposition;
}

mixxx::audio::FramePos ReadAheadManager::getFilePlaypositionFromLog(
        mixxx::audio::FramePos currentPosition,
        mixxx::audio::FrameDiff_t numConsumedFrames,
        mixxx::audio::ChannelCount channelCount) {
    const double positionSamples =
            getFilePlaypositionFromLog(currentPosition.toSamplePos(channelCount),
                    numConsumedFrames * channelCount);
    return mixxx::audio::FramePos::fromSamplePos(positionSamples, channelCount);
}
