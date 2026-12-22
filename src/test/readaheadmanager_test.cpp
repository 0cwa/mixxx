#include "engine/readaheadmanager.h"

#include <gtest/gtest.h>

#include <QScopedPointer>
#include <QtDebug>
#include <algorithm>
#include <vector>

#include "control/controlobject.h"
#include "engine/cachingreader/cachingreader.h"
#include "engine/controls/cuecontrol.h"
#include "engine/controls/loopingcontrol.h"
#include "test/mixxxtest.h"
#include "util/assert.h"
#include "util/defs.h"
#include "util/math.h"
#include "util/sample.h"

namespace {
const QString kGroup = "[test]";
} // namespace

class StubReader : public CachingReader {
  public:
    StubReader()
            : CachingReader(kGroup, UserSettingsPointer(), mixxx::audio::ChannelCount::stereo()) {
    }

    CachingReader::ReadResult read(SINT startSample,
            SINT numSamples,
            bool reverse,
            CSAMPLE* buffer,
            mixxx::audio::ChannelCount channelCount) override {
        Q_UNUSED(startSample);
        Q_UNUSED(reverse);
        Q_UNUSED(channelCount);
        SampleUtil::clear(buffer, numSamples);
        return CachingReader::ReadResult::AVAILABLE;
    }
};

class StubLoopControl : public LoopingControl {
  public:
    StubLoopControl()
            : LoopingControl(kGroup, UserSettingsPointer()) {
    }

    void pushValues(double trigger, double target) {
        m_triggerReturnValues.push_back(
                mixxx::audio::FramePos::fromEngineSamplePosMaybeInvalid(trigger));
        m_targetReturnValues.push_back(
                mixxx::audio::FramePos::fromEngineSamplePosMaybeInvalid(target));
    }

    mixxx::audio::FramePos nextTrigger(bool reverse,
            mixxx::audio::FramePos currentPosition,
            mixxx::audio::FramePos* pTargetPosition) override {
        Q_UNUSED(reverse);
        Q_UNUSED(currentPosition);
        Q_UNUSED(pTargetPosition);
        RELEASE_ASSERT(!m_targetReturnValues.isEmpty());
        *pTargetPosition = m_targetReturnValues.takeFirst();
        RELEASE_ASSERT(!m_triggerReturnValues.isEmpty());
        return m_triggerReturnValues.takeFirst();
    }

  protected:
    QList<mixxx::audio::FramePos> m_triggerReturnValues;
    QList<mixxx::audio::FramePos> m_targetReturnValues;
};

class StubCueControl : public CueControl {
  public:
    StubCueControl()
            : CueControl(kGroup, UserSettingsPointer()) {
    }

    void pushValues(double trigger, double target) {
        m_triggerReturnValues.push_back(
                mixxx::audio::FramePos::fromEngineSamplePosMaybeInvalid(trigger));

        m_targetReturnValues.push_back(
                mixxx::audio::FramePos::fromEngineSamplePosMaybeInvalid(target));
    }

    mixxx::audio::FramePos nextTrigger(bool,
            mixxx::audio::FramePos,
            mixxx::audio::FramePos* pTargetPosition,
            mixxx::audio::FrameDiff_t) override {
        RELEASE_ASSERT(!m_targetReturnValues.isEmpty());
        *pTargetPosition = m_targetReturnValues.takeFirst();
        RELEASE_ASSERT(!m_triggerReturnValues.isEmpty());
        return m_triggerReturnValues.takeFirst();
    }

  protected:
    QList<mixxx::audio::FramePos> m_triggerReturnValues;
    QList<mixxx::audio::FramePos> m_targetReturnValues;
};

class ReadAheadManagerTest : public MixxxTest {
  public:
    ReadAheadManagerTest()
            : m_beatClosestCO(ConfigKey(kGroup, "beat_closest")),
              m_beatNextCO(ConfigKey(kGroup, "beat_next")),
              m_beatPrevCO(ConfigKey(kGroup, "beat_prev")),
              m_playCO(ConfigKey(kGroup, "play")),
              m_stopCO(ConfigKey(kGroup, "stop")),
              m_vinylControlCO(ConfigKey(kGroup, "vinylcontrol_enabled")),
              m_vinylControlModeCO(ConfigKey(kGroup, "vinylcontrol_mode")),
              m_passthroughCO(ConfigKey(kGroup, "passthrough")),
              m_indicator250msCO(ConfigKey("[App]", "indicator_250ms")),
              m_indicator500msCO(ConfigKey("[App]", "indicator_500ms")),
              m_quantizeCO(ConfigKey(kGroup, "quantize")),
              m_repeatCO(ConfigKey(kGroup, "repeat")),
              m_slipEnabledCO(ConfigKey(kGroup, "slip_enabled")),
              m_trackSamplesCO(ConfigKey(kGroup, "track_samples")),
              m_pBuffer(SampleUtil::alloc(MAX_BUFFER_LEN)) {
    }

  protected:
    void SetUp() override {
        SampleUtil::clear(m_pBuffer, MAX_BUFFER_LEN);
        m_pReader.reset(new StubReader());
        m_pLoopControl.reset(new StubLoopControl());
        m_pCueControl.reset(new StubCueControl());
        m_pReadAheadManager.reset(new ReadAheadManager(m_pReader.data(),
                m_pLoopControl.data(),
                m_pCueControl.data()));
    }

    ControlObject m_beatClosestCO;
    ControlObject m_beatNextCO;
    ControlObject m_beatPrevCO;
    ControlObject m_playCO;
    ControlObject m_stopCO;
    ControlObject m_vinylControlCO;
    ControlObject m_vinylControlModeCO;
    ControlObject m_passthroughCO;
    ControlObject m_indicator250msCO;
    ControlObject m_indicator500msCO;
    ControlObject m_quantizeCO;
    ControlObject m_repeatCO;
    ControlObject m_slipEnabledCO;
    ControlObject m_trackSamplesCO;
    CSAMPLE* m_pBuffer;
    QScopedPointer<StubReader> m_pReader;
    QScopedPointer<StubLoopControl> m_pLoopControl;
    QScopedPointer<StubCueControl> m_pCueControl;
    QScopedPointer<ReadAheadManager> m_pReadAheadManager;
};

TEST_F(ReadAheadManagerTest, SavedJump) {
    m_pReadAheadManager->notifySeek(0.5);

    for (int i = 0; i < 2; i++) {
        m_pLoopControl->pushValues(kNoTrigger, kNoTrigger);
    }

    m_pCueControl->pushValues(20, 6);
    m_pCueControl->pushValues(kNoTrigger, kNoTrigger);

    EXPECT_EQ(20,
            m_pReadAheadManager->getNextSamples(
                    1.0, m_pBuffer, 30, mixxx::audio::ChannelCount::stereo()));
    EXPECT_NEAR(6.5, m_pReadAheadManager->getPlaypos(), 1);
    EXPECT_EQ(80,
            m_pReadAheadManager->getNextSamples(
                    1.0, m_pBuffer, 80, mixxx::audio::ChannelCount::stereo()));

    EXPECT_NEAR(86.5, m_pReadAheadManager->getPlaypos(), 1);
}

TEST_F(ReadAheadManagerTest, TriggerOnJumpOrLoop) {
    m_pReadAheadManager->notifySeek(0);

    // The jump trigger is located before the loop end
    m_pLoopControl->pushValues(50, 10);
    m_pCueControl->pushValues(40, 20);

    EXPECT_EQ(40,
            m_pReadAheadManager->getNextSamples(
                    1.0, m_pBuffer, 100, mixxx::audio::ChannelCount::stereo()));
    EXPECT_NEAR(20, m_pReadAheadManager->getPlaypos(), 1);

    m_pReadAheadManager->notifySeek(0);

    // The jump trigger is located after the loop end
    m_pLoopControl->pushValues(50, 40);
    m_pCueControl->pushValues(60, 30);

    EXPECT_EQ(50,
            m_pReadAheadManager->getNextSamples(
                    1.0, m_pBuffer, 100, mixxx::audio::ChannelCount::stereo()));
    EXPECT_NEAR(40, m_pReadAheadManager->getPlaypos(), 1);

    m_pReadAheadManager->notifySeek(60);

    // The jump trigger is ahead, but the loop end has already been passed
    m_pLoopControl->pushValues(50, 10);
    m_pCueControl->pushValues(80, 20);

    EXPECT_EQ(20,
            m_pReadAheadManager->getNextSamples(
                    1.0, m_pBuffer, 100, mixxx::audio::ChannelCount::stereo()));
    EXPECT_NEAR(20, m_pReadAheadManager->getPlaypos(), 1);
}

TEST_F(ReadAheadManagerTest, FractionalFrameLoop) {
    // If we are in reverse, a loop is enabled, and the current playposition
    // is before of the loop, we should seek to the out point of the loop.
    m_pReadAheadManager->notifySeek(0.5);
    // Trigger value means, the sample that triggers the loop (loop in) and the
    // sample we should seek to.
    m_pLoopControl->pushValues(20.2, 3.3);
    m_pLoopControl->pushValues(20.2, 3.3);
    m_pLoopControl->pushValues(20.2, 3.3);
    m_pLoopControl->pushValues(20.2, 3.3);
    m_pLoopControl->pushValues(20.2, 3.3);
    m_pLoopControl->pushValues(20.2, kNoTrigger);

    for (int i = 0; i < 6; i++) {
        m_pCueControl->pushValues(kNoTrigger, kNoTrigger);
    }

    // read from start to loop trigger, overshoot 0.3
    EXPECT_EQ(20,
            m_pReadAheadManager->getNextSamples(
                    1.0, m_pBuffer, 100, mixxx::audio::ChannelCount::stereo()));
    // read loop
    EXPECT_EQ(18,
            m_pReadAheadManager->getNextSamples(
                    1.0, m_pBuffer, 80, mixxx::audio::ChannelCount::stereo()));
    // read loop
    EXPECT_EQ(16,
            m_pReadAheadManager->getNextSamples(
                    1.0, m_pBuffer, 62, mixxx::audio::ChannelCount::stereo()));
    // read loop
    EXPECT_EQ(18,
            m_pReadAheadManager->getNextSamples(
                    1.0, m_pBuffer, 46, mixxx::audio::ChannelCount::stereo()));
    // read loop
    EXPECT_EQ(16,
            m_pReadAheadManager->getNextSamples(
                    1.0, m_pBuffer, 28, mixxx::audio::ChannelCount::stereo()));
    // read loop
    EXPECT_EQ(12,
            m_pReadAheadManager->getNextSamples(
                    1.0, m_pBuffer, 12, mixxx::audio::ChannelCount::stereo()));

    // start 0.5 to 20.2 = 19.7
    // loop 3.3 to 20.2 = 16.9
    // 100 - 19,7 - 4 * 16,9 = 12,7
    // 12.7 + 3.3 = 16

    // The rounding error must not exceed a half frame (one samples in stereo)
    EXPECT_NEAR(16, m_pReadAheadManager->getPlaypos(), 1);
}

namespace {

constexpr SINT kTrackFrames = 20000;
constexpr SINT kFadeFrames = ReadAheadManager::kCrossFadeFrames;

/// A slow ramp, silence outside of the track. Neighboring frames are almost
/// equal, so a larger step in the output is a click.
CSAMPLE trackSample(SINT frame, int channel) {
    if (frame < 0 || frame >= kTrackFrames) {
        return CSAMPLE_ZERO;
    }
    return (0.1f + 0.8f * static_cast<float>(frame) / kTrackFrames) /
            static_cast<float>(channel + 1);
}

class RampReader : public StubReader {
  public:
    CachingReader::ReadResult read(SINT startSample,
            SINT numSamples,
            bool reverse,
            CSAMPLE* buffer,
            mixxx::audio::ChannelCount channelCount) override {
        const SINT startFrame = startSample / channelCount;
        const SINT frames = numSamples / channelCount;
        const SINT firstFrame = reverse ? startFrame - frames : startFrame;
        if (firstFrame < m_missBeforeFrame) {
            return CachingReader::ReadResult::UNAVAILABLE;
        }
        for (SINT i = 0; i < frames; ++i) {
            const SINT frame = reverse ? startFrame - 1 - i : startFrame + i;
            for (int c = 0; c < channelCount; ++c) {
                buffer[i * channelCount + c] = trackSample(frame, c);
            }
        }
        return CachingReader::ReadResult::AVAILABLE;
    }

    SINT m_missBeforeFrame = -kTrackFrames;
};

class LoopControlWithLoop : public StubLoopControl {
  public:
    mixxx::audio::FramePos nextTrigger(bool reverse,
            mixxx::audio::FramePos,
            mixxx::audio::FramePos* pTargetPosition) override {
        *pTargetPosition = reverse ? m_end : m_start;
        return reverse ? m_start : m_end;
    }

    void setLoop(double start, double end) {
        m_start = mixxx::audio::FramePos(start);
        m_end = mixxx::audio::FramePos(end);
    }

    void disableLoop() {
        m_start = mixxx::audio::kInvalidFramePos;
        m_end = mixxx::audio::kInvalidFramePos;
    }

  private:
    mixxx::audio::FramePos m_start;
    mixxx::audio::FramePos m_end;
};

class CueControlWithJump : public StubCueControl {
  public:
    mixxx::audio::FramePos nextTrigger(bool,
            mixxx::audio::FramePos currentPosition,
            mixxx::audio::FramePos* pTargetPosition,
            mixxx::audio::FrameDiff_t) override {
        if (!m_from.isValid() || currentPosition > m_from) {
            *pTargetPosition = mixxx::audio::kInvalidFramePos;
            return mixxx::audio::kInvalidFramePos;
        }
        *pTargetPosition = m_to;
        return m_from;
    }

    mixxx::audio::FramePos m_from;
    mixxx::audio::FramePos m_to;
};

} // namespace

class ReadAheadManagerCrossfadeTest : public ReadAheadManagerTest {
  protected:
    void SetUp() override {
        m_pRampReader = new RampReader();
        m_pReader.reset(m_pRampReader);
        m_pLoop = new LoopControlWithLoop();
        m_pLoopControl.reset(m_pLoop);
        m_pJump = new CueControlWithJump();
        m_pCueControl.reset(m_pJump);
        m_pReadAheadManager.reset(new ReadAheadManager(m_pReader.data(),
                m_pLoopControl.data(),
                m_pCueControl.data()));
    }

    void seek(double frame) {
        m_pReadAheadManager->notifySeek(frame * m_channelCount);
    }

    /// Reads exactly numFrames with requests of at most readFrames
    std::vector<CSAMPLE> readFrames(SINT numFrames, SINT readFrames, double rate = 1.0) {
        std::vector<CSAMPLE> result;
        const SINT numSamples = numFrames * m_channelCount;
        while (static_cast<SINT>(result.size()) < numSamples) {
            const SINT samples = m_pReadAheadManager->getNextSamples(rate,
                    m_pBuffer,
                    math_min<SINT>(readFrames * m_channelCount,
                            numSamples - static_cast<SINT>(result.size())),
                    m_channelCount);
            result.insert(result.end(), m_pBuffer, m_pBuffer + samples);
        }
        return result;
    }

    /// Largest difference between neighboring frames in the first channel
    CSAMPLE maxStep(const std::vector<CSAMPLE>& samples) const {
        CSAMPLE step = 0;
        for (std::size_t i = m_channelCount; i < samples.size(); i += m_channelCount) {
            step = math_max(step, std::abs(samples[i] - samples[i - m_channelCount]));
        }
        return step;
    }

    static void append(std::vector<CSAMPLE>* pTo, const std::vector<CSAMPLE>& from) {
        pTo->insert(pTo->end(), from.begin(), from.end());
    }

    mixxx::audio::ChannelCount m_channelCount = mixxx::audio::ChannelCount::stereo();
    RampReader* m_pRampReader;
    LoopControlWithLoop* m_pLoop;
    CueControlWithJump* m_pJump;
};

TEST_F(ReadAheadManagerCrossfadeTest, OnlyTheLastFramesAreFaded) {
    m_pLoop->setLoop(5000, 7000);
    seek(5000);
    const auto samples = readFrames(2001, 4096);
    const SINT fadeStart = 2000 - kFadeFrames;
    for (SINT i = 0; i < fadeStart; ++i) {
        ASSERT_FLOAT_EQ(trackSample(5000 + i, 0), samples[i * 2]) << i;
    }
    for (SINT i = 0; i < kFadeFrames; ++i) {
        const float gain = static_cast<float>(i + 1) / kFadeFrames;
        ASSERT_NEAR(trackSample(5000 + fadeStart + i, 0) * (1 - gain) +
                        trackSample(3000 + fadeStart + i, 0) * gain,
                samples[(fadeStart + i) * 2],
                1e-5)
                << i;
    }
    EXPECT_FLOAT_EQ(trackSample(5000, 0), samples[2000 * 2]);
}

TEST_F(ReadAheadManagerCrossfadeTest, IndependentOfReadSize) {
    struct Loop {
        double start;
        double end;
    };
    for (const auto channelCount : {mixxx::audio::ChannelCount::stereo(),
                 mixxx::audio::ChannelCount::stem()}) {
        m_channelCount = channelCount;
        for (const double rate : {1.0, -1.0}) {
            for (const auto& loop : {Loop{5000, 5700},
                         Loop{5000.3, 5700.8},
                         // shorter than the crossfade
                         Loop{5000.3, 5050.7},
                         // no samples before the start or after the end
                         Loop{0, 700},
                         Loop{40, 700},
                         Loop{kTrackFrames - 700, kTrackFrames}}) {
                m_pLoop->setLoop(loop.start, loop.end);
                const double start = rate > 0 ? loop.start : loop.end;
                seek(start);
                const auto expected = readFrames(3000, 4096, rate);
                const double expectedPosition = m_pReadAheadManager->getPlaypos();
                for (const SINT size : {SINT{1},
                             SINT{7},
                             SINT{100},
                             kFadeFrames,
                             kFadeFrames + 1,
                             SINT{512}}) {
                    seek(start);
                    const auto actual = readFrames(3000, size, rate);
                    for (std::size_t i = 0; i < expected.size(); ++i) {
                        ASSERT_NEAR(expected[i], actual[i], 1e-4)
                                << "sample " << i << " read size " << size
                                << " rate " << rate << " loop " << loop.start;
                    }
                    EXPECT_NEAR(expectedPosition, m_pReadAheadManager->getPlaypos(), 1e-6);
                }
            }
        }
    }
}

TEST_F(ReadAheadManagerCrossfadeTest, SavedJumpIndependentOfReadSize) {
    m_pJump->m_from = mixxx::audio::FramePos(5700.4);
    m_pJump->m_to = mixxx::audio::FramePos(12000.2);
    seek(5000);
    const auto expected = readFrames(2000, 4096);
    EXPECT_LT(maxStep(expected), 0.004f);
    for (const SINT size : {1, 100, 512}) {
        seek(5000);
        const auto actual = readFrames(2000, size);
        for (std::size_t i = 0; i < expected.size(); ++i) {
            ASSERT_NEAR(expected[i], actual[i], 1e-4) << i << " read size " << size;
        }
    }
}

TEST_F(ReadAheadManagerCrossfadeTest, NoStepAtTrackBoundary) {
    // The crossfade ends in the silence around the track
    m_pLoop->setLoop(0, 10000);
    seek(9000);
    const auto forward = readFrames(1000, 256);
    EXPECT_LT(maxStep(forward), 0.01f);
    EXPECT_NEAR(CSAMPLE_ZERO, forward[999 * 2], 1e-5);

    m_pLoop->setLoop(10000, kTrackFrames);
    seek(11000);
    const auto reverse = readFrames(1000, 256, -1.0);
    EXPECT_LT(maxStep(reverse), 0.01f);
    EXPECT_NEAR(CSAMPLE_ZERO, reverse[999 * 2], 1e-5);
}

TEST_F(ReadAheadManagerCrossfadeTest, LoopChangedDuringCrossfade) {
    // The level differs by 0.4 between both ends of this loop
    constexpr double kStart = 5000;
    constexpr double kEnd = 15000;
    constexpr CSAMPLE kMaxStep = 0.4f / (kFadeFrames / 2) * 1.1f;
    const double middle = kEnd - kFadeFrames / 2;

    // Enabled
    m_pLoop->disableLoop();
    seek(middle - 100);
    auto samples = readFrames(100, 100);
    m_pLoop->setLoop(kStart, kEnd);
    append(&samples, readFrames(500, 100));
    EXPECT_LT(maxStep(samples), kMaxStep);
    EXPECT_FLOAT_EQ(trackSample(5000 + 500 - kFadeFrames / 2 - 1, 0),
            samples[samples.size() - 2]);

    // Disabled
    seek(middle - 200);
    samples = readFrames(200, 200);
    m_pLoop->disableLoop();
    append(&samples, readFrames(500, 25));
    EXPECT_LT(maxStep(samples), kMaxStep);
    EXPECT_FLOAT_EQ(trackSample(static_cast<SINT>(middle) + 499, 0),
            samples[samples.size() - 2]);

    // End moved
    m_pLoop->setLoop(kStart, kEnd);
    seek(middle - 200);
    samples = readFrames(200, 200);
    m_pLoop->setLoop(kStart, kEnd + 1000);
    append(&samples, readFrames(500, 100));
    EXPECT_LT(maxStep(samples), kMaxStep);
    EXPECT_FLOAT_EQ(trackSample(static_cast<SINT>(middle) + 499, 0),
            samples[samples.size() - 2]);
}

TEST_F(ReadAheadManagerCrossfadeTest, LoopStartMovedDuringCrossfade) {
    // The first case is halfway through the crossfade. In the second one, the
    // old samples are still fading out when the new loop start is reached.
    for (const SINT framesLeft : {kFadeFrames / 2, kFadeFrames / 4}) {
        const auto moveLoopStart = [&](SINT readSize) {
            m_pLoop->setLoop(5000, 15000);
            seek(15000 - framesLeft - 500);
            auto samples = readFrames(500, readSize);
            m_pLoop->setLoop(6000, 15000);
            append(&samples, readFrames(1000, readSize));
            return samples;
        };
        const auto expected = moveLoopStart(4096);
        EXPECT_LT(maxStep(expected), 0.4f / framesLeft * 1.5f);
        EXPECT_FLOAT_EQ(trackSample(6000 + 1000 - framesLeft - 1, 0),
                expected[expected.size() - 2]);
        for (const SINT size : {1, 16, 100}) {
            const auto actual = moveLoopStart(size);
            for (std::size_t i = 0; i < expected.size(); ++i) {
                ASSERT_NEAR(expected[i], actual[i], 1e-4)
                        << "sample " << i << " read size " << size;
            }
        }
    }
}

TEST_F(ReadAheadManagerCrossfadeTest, DirectionChangedDuringCrossfade) {
    // Scratching back and forth before the loop end. The level differs by
    // about 0.4 between both ends of the loop.
    constexpr CSAMPLE kMaxStep = 0.4f / kFadeFrames * 1.5f;
    for (const double offset : {0.0, 0.3, 0.5, 0.8}) {
        m_pLoop->setLoop(5000 + offset, 15000.4);
        seek(14500);
        auto samples = readFrames(400, 64);
        append(&samples, readFrames(20, 64, -1.0));
        append(&samples, readFrames(5, 64));
        append(&samples, readFrames(20, 64, -1.0));
        EXPECT_LT(maxStep(samples), kMaxStep) << "loop start offset " << offset;
        // The crossfade is complete when the loop end is reached
        append(&samples, readFrames(136, 64));
        EXPECT_LT(maxStep(samples), kMaxStep) << "loop start offset " << offset;
        EXPECT_NEAR(trackSample(5000, 0), samples[samples.size() - 2], 1e-3);
    }
}

TEST_F(ReadAheadManagerCrossfadeTest, DirectionChangedInShortLoop) {
    // The crossfades at both ends of the loop overlap, so that one is still
    // fading out when the other one starts.
    m_pLoop->setLoop(5000, 5400);
    seek(5200);
    auto samples = readFrames(150, 64);
    append(&samples, readFrames(140, 64, -1.0));
    append(&samples, readFrames(190, 64));
    EXPECT_LT(maxStep(samples), 3e-4f);
}

TEST_F(ReadAheadManagerCrossfadeTest, CacheMiss) {
    // Only the samples before the loop start are missing
    m_pRampReader->m_missBeforeFrame = 5000;
    m_pLoop->setLoop(5000, 15000);
    seek(14000);
    const auto expected = readFrames(1000, 1000);
    EXPECT_NEAR(CSAMPLE_ZERO, expected[999 * 2], 1e-5);
    // With 999 only one frame is left for the last read
    for (const SINT size : {50, 300, 999}) {
        seek(14000);
        const auto samples = readFrames(2000, size);
        EXPECT_LT(maxStep(samples), 0.01f) << "read size " << size;
        for (std::size_t i = 0; i < expected.size(); ++i) {
            ASSERT_NEAR(expected[i], samples[i], 1e-4)
                    << "sample " << i << " read size " << size;
        }
    }

    // The samples become available during the crossfade
    seek(14000);
    auto samples = readFrames(900, 900);
    m_pRampReader->m_missBeforeFrame = -kTrackFrames;
    append(&samples, readFrames(1100, 100));
    EXPECT_LT(maxStep(samples), 0.01f);
}

TEST_F(ReadAheadManagerCrossfadeTest, HintsCrossfadeSamples) {
    const auto hintReader = [this](double rate) {
        HintVector hints;
        m_pReadAheadManager->hintReader(rate, &hints, m_channelCount);
        return hints;
    };
    m_pLoop->setLoop(50000, 90000);
    seek(70000);
    readFrames(100, 100);
    auto hints = hintReader(1.0);
    ASSERT_EQ(2, hints.size());
    // The current position must be read first
    EXPECT_EQ(Hint::Type::CurrentPosition, hints[0].type);
    EXPECT_LE(hints[1].frame, 50000 - kFadeFrames);
    EXPECT_GE(hints[1].frame + hints[1].frameCount, 50000);

    readFrames(100, 100, -1.0);
    hints = hintReader(-1.0);
    ASSERT_EQ(2, hints.size());
    EXPECT_LE(hints[1].frame, 90000);
    EXPECT_GE(hints[1].frame + hints[1].frameCount, 90000 + kFadeFrames);

    // The target is unknown after a seek
    seek(70000);
    EXPECT_EQ(1, hintReader(1.0).size());

    // Nothing to read at the current position
    seek(-100000);
    readFrames(100, 100);
    hints = hintReader(1.0);
    ASSERT_EQ(1, hints.size());
    EXPECT_LE(hints[0].frame, 50000 - kFadeFrames);
}

TEST_F(ReadAheadManagerCrossfadeTest, UnfadedReportsJumps) {
    constexpr SINT kContextFrames = 3000;
    for (const double rate : {1.0, -1.0}) {
        const SINT step = rate > 0 ? 1 : -1;
        m_pLoop->setLoop(50000.3, 52100.6);
        double expectedPosition = 0;
        for (const bool unfaded : {false, true}) {
            seek(51000);
            SINT jumps = 0;
            SINT nextFrame = 51000;
            for (int i = 0; i < 60; ++i) {
                ReadAheadManager::UnfadedRead read{nextFrame, false};
                const SINT samples = unfaded
                        ? m_pReadAheadManager->getNextSamplesUnfaded(rate,
                                  m_pBuffer,
                                  300 * m_channelCount,
                                  m_channelCount,
                                  2000,
                                  kContextFrames,
                                  &read)
                        : m_pReadAheadManager->getNextSamples(rate,
                                  m_pBuffer,
                                  300 * m_channelCount,
                                  m_channelCount);
                const SINT startFrame = read.startFrame;
                EXPECT_EQ(unfaded, read.inLoop);
                if (read.inLoop) {
                    EXPECT_EQ(50000, read.loopStartFrame);
                    EXPECT_EQ(52101, read.loopEndFrame);
                }
                if (startFrame != nextFrame) {
                    EXPECT_FALSE(read.crossFaded);
                    ++jumps;
                    // Both ends are rounded to frames
                    EXPECT_NEAR(rate > 0 ? 52100.6 : 50000.3, nextFrame, 1.5);
                    EXPECT_NEAR(rate > 0 ? 50000.3 : 52100.6, startFrame, 1.5);
                }
                nextFrame = startFrame + step * samples / m_channelCount;
            }
            if (unfaded) {
                EXPECT_GE(jumps, 6);
                // The crossfade makes no difference for the position
                EXPECT_DOUBLE_EQ(expectedPosition, m_pReadAheadManager->getPlaypos());
            } else {
                expectedPosition = m_pReadAheadManager->getPlaypos();
            }
        }

        // Both sides of the loop start and end must stay in the cache
        HintVector hints;
        m_pReadAheadManager->hintReader(rate, &hints, m_channelCount);
        for (const SINT position : {50000, 52100}) {
            EXPECT_TRUE(std::any_of(hints.cbegin(), hints.cend(), [&](const Hint& hint) {
                return hint.frame <= position - kContextFrames &&
                        hint.frame + hint.frameCount >= position + kContextFrames;
            })) << position;
        }
    }
}

TEST_F(ReadAheadManagerCrossfadeTest, UnfadedSamplesContinueInTheTrack) {
    m_pLoop->setLoop(5000, 7000);
    seek(6900);
    ReadAheadManager::UnfadedRead read;
    const SINT samples = m_pReadAheadManager->getNextSamplesUnfaded(
            1.0, m_pBuffer, 300 * m_channelCount, m_channelCount, 2000, 1000, &read);
    ASSERT_EQ(100 * m_channelCount, samples);
    EXPECT_EQ(6900, read.startFrame);
    for (SINT i = 0; i < 100; ++i) {
        ASSERT_FLOAT_EQ(trackSample(6900 + i, 0), m_pBuffer[i * 2]);
    }
    const double position = m_pReadAheadManager->getPlaypos();
    EXPECT_EQ(CachingReader::ReadResult::AVAILABLE,
            m_pReadAheadManager->readTrackFrames(7000, 50, false, m_pBuffer, m_channelCount));
    EXPECT_FLOAT_EQ(trackSample(7000, 0), m_pBuffer[0]);
    EXPECT_FLOAT_EQ(trackSample(7049, 1), m_pBuffer[99]);
    m_pReadAheadManager->readTrackFrames(5000, 50, true, m_pBuffer, m_channelCount);
    EXPECT_FLOAT_EQ(trackSample(4999, 0), m_pBuffer[0]);
    EXPECT_FLOAT_EQ(trackSample(4950, 0), m_pBuffer[98]);
    EXPECT_EQ(position, m_pReadAheadManager->getPlaypos());

    m_pRampReader->m_missBeforeFrame = 5000;
    EXPECT_EQ(CachingReader::ReadResult::UNAVAILABLE,
            m_pReadAheadManager->readTrackFrames(5000, 50, true, m_pBuffer, m_channelCount));
    EXPECT_EQ(CSAMPLE_ZERO, m_pBuffer[0]);
}

TEST_F(ReadAheadManagerCrossfadeTest, UnfadedStillFadesShortLoops) {
    m_pLoop->setLoop(5000, 7000);
    seek(5000);
    const auto expected = readFrames(6000, 300);
    seek(5000);
    std::vector<CSAMPLE> samples;
    int jumps = 0;
    while (samples.size() < expected.size()) {
        ReadAheadManager::UnfadedRead read;
        const SINT numSamples = m_pReadAheadManager->getNextSamplesUnfaded(
                1.0, m_pBuffer, 300 * m_channelCount, m_channelCount, 2001, 1000, &read);
        if (!samples.empty() && read.startFrame == 5000) {
            ++jumps;
            EXPECT_TRUE(read.crossFaded);
        }
        samples.insert(samples.end(), m_pBuffer, m_pBuffer + numSamples);
    }
    EXPECT_EQ(2, jumps);
    for (std::size_t i = 0; i < expected.size(); ++i) {
        ASSERT_EQ(expected[i], samples[i]) << i;
    }
}

TEST_F(ReadAheadManagerCrossfadeTest, UnfadedStillFadesAtTrackStart) {
    for (const SINT loopStart : {999, 1000}) {
        m_pLoop->setLoop(loopStart, 9000);
        seek(8900);
        ReadAheadManager::UnfadedRead read;
        for (int i = 0; i < 2; ++i) {
            m_pReadAheadManager->getNextSamplesUnfaded(
                    1.0, m_pBuffer, 300 * m_channelCount, m_channelCount, 2000, 1000, &read);
        }
        EXPECT_EQ(loopStart, read.startFrame);
        EXPECT_EQ(loopStart < 1000, read.crossFaded);
    }
}
