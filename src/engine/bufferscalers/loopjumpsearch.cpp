#include "engine/bufferscalers/loopjumpsearch.h"

#include <dsp/transforms/FFT.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <utility>

#include "engine/readaheadmanager.h"
#include "util/math.h"

namespace {

// ReadAheadManager rounds both ends of a loop to frames
constexpr SINT kRoundingFrames = 2;

double square(double value) {
    return value * value;
}

} // namespace

LoopJumpSearch::LoopJumpSearch(SINT grainFrames, mixxx::audio::SampleRate sampleRate)
        : m_grainFrames(grainFrames),
          m_maxOffsetFrames(static_cast<SINT>(sampleRate.value() / 20)), // 50 ms
          m_pFft(std::make_unique<FFT>(static_cast<int>(grainFrames))),
          m_window(grainFrames),
          m_binWeights(grainFrames / 2 + 1),
          m_loopEndAudio(grainFrames),
          m_loopStartAudio(grainFrames),
          m_real(grainFrames),
          m_imag(grainFrames) {
    for (SINT i = 0; i < grainFrames; ++i) {
        m_window[i] = 0.5 - 0.5 * std::cos(2 * M_PI * i / grainFrames);
    }
    // Without a weight, the many high frequencies would count too much
    for (SINT bin = 1; bin <= grainFrames / 2; ++bin) {
        m_binWeights[bin] = 1 / std::sqrt(static_cast<double>(bin));
    }
    clear();
}

LoopJumpSearch::~LoopJumpSearch() = default;

void LoopJumpSearch::clear() {
    m_hasLoop = false;
    m_loopStartFrame = 0;
    m_loopEndFrame = 0;
    m_lastCandidate = 0;
    m_nextCandidate = 0;
    m_bestCandidate = 0;
    m_bestDifference = std::numeric_limits<double>::max();
}

void LoopJumpSearch::setLoop(SINT startFrame, SINT endFrame) {
    if (m_hasLoop && startFrame == m_loopStartFrame && endFrame == m_loopEndFrame) {
        return;
    }
    clear();
    m_hasLoop = true;
    m_loopStartFrame = startFrame;
    m_loopEndFrame = endFrame;
    m_lastCandidate = std::min(m_maxOffsetFrames, (endFrame - startFrame) / 4);
    m_nextCandidate = -m_lastCandidate;
}

std::optional<SINT> LoopJumpSearch::offsetFrames() const {
    if (!m_hasLoop || m_nextCandidate <= m_lastCandidate) {
        return std::nullopt;
    }
    return m_bestCandidate;
}

bool LoopJumpSearch::isLoopJump(SINT fromFrame, SINT toFrame, bool reverse) const {
    if (reverse) {
        std::swap(fromFrame, toFrame);
    }
    return m_hasLoop && std::abs(fromFrame - m_loopEndFrame) <= kRoundingFrames &&
            std::abs(toFrame - m_loopStartFrame) <= kRoundingFrames;
}

bool LoopJumpSearch::readWindowed(ReadAheadManager* pReadAheadManager,
        SINT centerFrame,
        CSAMPLE* pBuffer,
        SINT bufferFrames,
        mixxx::audio::ChannelCount channelCount,
        std::vector<double>* pOutput) const {
    const SINT firstFrame = centerFrame - m_grainFrames / 2;
    for (SINT done = 0; done < m_grainFrames;) {
        const SINT frames = std::min(bufferFrames, m_grainFrames - done);
        // Silence next to the track would be a bad match for everything
        if (pReadAheadManager->readTrackFrames(
                    firstFrame + done, frames, false, pBuffer, channelCount) !=
                CachingReader::ReadResult::AVAILABLE) {
            return false;
        }
        for (SINT frame = 0; frame < frames; ++frame) {
            CSAMPLE sum = 0;
            for (int channel = 0; channel < channelCount; ++channel) {
                sum += pBuffer[frame * channelCount + channel];
            }
            (*pOutput)[done + frame] = sum * m_window[done + frame];
        }
        done += frames;
    }
    return true;
}

void LoopJumpSearch::searchStep(ReadAheadManager* pReadAheadManager,
        CSAMPLE* pBuffer,
        SINT bufferFrames,
        mixxx::audio::ChannelCount channelCount) {
    if (!m_hasLoop || m_nextCandidate > m_lastCandidate) {
        return;
    }
    if (!readWindowed(pReadAheadManager,
                m_loopEndFrame - m_nextCandidate,
                pBuffer,
                bufferFrames,
                channelCount,
                &m_loopEndAudio) ||
            !readWindowed(pReadAheadManager,
                    m_loopStartFrame - m_nextCandidate,
                    pBuffer,
                    bufferFrames,
                    channelCount,
                    &m_loopStartAudio)) {
        return;
    }

    // Transform both real signals with a single complex FFT
    m_pFft->process(false,
            m_loopEndAudio.data(),
            m_loopStartAudio.data(),
            m_real.data(),
            m_imag.data());
    double difference = 0;
    double sum = 0;
    for (SINT bin = 1; bin <= m_grainFrames / 2; ++bin) {
        const SINT mirror = m_grainFrames - bin;
        const double endReal = m_real[bin] + m_real[mirror];
        const double endImag = m_imag[bin] - m_imag[mirror];
        const double startReal = m_imag[bin] + m_imag[mirror];
        const double startImag = m_real[mirror] - m_real[bin];
        difference += m_binWeights[bin] *
                (square(endReal - startReal) + square(endImag - startImag));
        sum += m_binWeights[bin] *
                (square(endReal) + square(endImag) +
                        square(startReal) + square(startImag));
    }
    if (sum > 0 && difference / sum < m_bestDifference) {
        m_bestDifference = difference / sum;
        m_bestCandidate = m_nextCandidate;
    }
    m_nextCandidate += m_grainFrames / 32;
}
