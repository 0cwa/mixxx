#ifdef __BUNGEE__

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <vector>

#include "engine/bufferscalers/enginebufferscalebungee.h"
#include "engine/readaheadmanager.h"
#include "util/fpclassify.h"
#include "util/sample.h"

namespace {

constexpr int kSampleRate = 44100;
constexpr double kPi = 3.14159265358979323846;

class ToneReadAhead final : public ReadAheadManager {
  public:
    explicit ToneReadAhead(SINT startFrame = 0)
            : m_cursorFrame(startFrame) {
    }

    SINT getNextSamples(double dRate,
            CSAMPLE* pOutput,
            SINT samples,
            mixxx::audio::ChannelCount channels) override {
        EXPECT_EQ(samples % channels, 0);
        if (m_zeroReadsRemaining > 0) {
            --m_zeroReadsRemaining;
            return 0;
        }
        const SINT frames = samples / static_cast<SINT>(channels);
        const int chCount = static_cast<int>(channels);
        const SINT step = dRate < 0.0 ? -1 : 1;
        for (SINT frame = 0; frame < frames; ++frame) {
            const double t = static_cast<double>(m_cursorFrame) / kSampleRate;
            const CSAMPLE value = static_cast<CSAMPLE>(
                    0.5 * std::sin(2.0 * kPi * 440.0 * t));
            for (int ch = 0; ch < chCount; ++ch) {
                pOutput[frame * chCount + ch] = value;
            }
            m_cursorFrame += step;
        }
        return samples;
    }

    SINT getNextSamplesUnfaded(double dRate,
            CSAMPLE* pOutput,
            SINT samples,
            mixxx::audio::ChannelCount channels,
            SINT,
            SINT,
            UnfadedRead* pRead) override {
        pRead->startFrame = m_cursorFrame;
        return getNextSamples(dRate, pOutput, samples, channels);
    }

    SINT cursorFrame() const {
        return m_cursorFrame;
    }

    void seekFrame(SINT frame) {
        m_cursorFrame = frame;
    }

    void injectZeroReads(int count) {
        m_zeroReadsRemaining = count;
    }

  private:
    SINT m_cursorFrame;
    int m_zeroReadsRemaining{0};
};

class SilenceAdvancingReadAhead final : public ReadAheadManager {
  public:
    SINT getNextSamples(double dRate,
            CSAMPLE* pOutput,
            SINT samples,
            mixxx::audio::ChannelCount channels) override {
        Q_UNUSED(dRate);
        EXPECT_EQ(samples % channels, 0);
        SampleUtil::clear(pOutput, samples);
        m_advancedFrames += samples / static_cast<SINT>(channels);
        return samples;
    }

    SINT getNextSamplesUnfaded(double dRate,
            CSAMPLE* pOutput,
            SINT samples,
            mixxx::audio::ChannelCount channels,
            SINT,
            SINT,
            UnfadedRead* pRead) override {
        pRead->startFrame = m_advancedFrames;
        return getNextSamples(dRate, pOutput, samples, channels);
    }

    SINT advancedFrames() const {
        return m_advancedFrames;
    }

  private:
    SINT m_advancedFrames{0};
};

/// A 440 Hz tone with a loop. With an odd number of half periods the loop end
/// is out of phase with its start, which is the worst case for a crossfade.
class LoopedToneReadAhead final : public ReadAheadManager {
  public:
    LoopedToneReadAhead(SINT loopStart, SINT loopFrames)
            : m_loopStart(loopStart),
              m_loopEnd(loopStart + loopFrames),
              m_frame(loopStart) {
    }

    SINT getNextSamples(double, CSAMPLE*, SINT, mixxx::audio::ChannelCount) override {
        ADD_FAILURE() << "The crossfade must not be used";
        return 0;
    }

    SINT getNextSamplesUnfaded(double dRate,
            CSAMPLE* pOutput,
            SINT samples,
            mixxx::audio::ChannelCount channels,
            SINT,
            SINT,
            UnfadedRead* pRead) override {
        const bool reverse = dRate < 0;
        const SINT toJump = reverse ? m_frame - m_loopStart : m_loopEnd - m_frame;
        const SINT frames = m_loopEnabled && toJump >= 0
                ? std::min<SINT>(toJump, samples / channels)
                : samples / channels;
        pRead->startFrame = m_frame;
        readTrackFrames(m_frame, frames, reverse, pOutput, channels);
        m_frame += reverse ? -frames : frames;
        if (m_loopEnabled && frames == toJump) {
            m_frame = reverse ? m_loopEnd : m_loopStart;
        }
        return frames * channels;
    }

    CachingReader::ReadResult readTrackFrames(SINT startFrame,
            SINT numFrames,
            bool reverse,
            CSAMPLE* pOutput,
            mixxx::audio::ChannelCount channels) override {
        bool anyMissing = false;
        for (SINT i = 0; i < numFrames; ++i) {
            const SINT frame = reverse ? startFrame - 1 - i : startFrame + i;
            const bool missing = frame < m_missingBefore || frame >= m_missingFrom;
            for (int ch = 0; ch < channels; ++ch) {
                pOutput[i * channels + ch] = missing
                        ? CSAMPLE_ZERO
                        : static_cast<CSAMPLE>(0.5 / (ch + 1) *
                                  std::sin(2.0 * kPi * 440.0 * frame / kSampleRate));
            }
            anyMissing |= missing;
        }
        m_wasMissing |= anyMissing;
        return anyMissing ? CachingReader::ReadResult::UNAVAILABLE
                          : CachingReader::ReadResult::AVAILABLE;
    }

    bool m_loopEnabled = true;
    SINT m_loopStart;
    SINT m_loopEnd;
    SINT m_missingBefore = std::numeric_limits<SINT>::min();
    SINT m_missingFrom = std::numeric_limits<SINT>::max();
    bool m_wasMissing = false;

  private:
    SINT m_frame;
};

struct ToneQuality {
    double lowestDb; // lowest level relative to the tone, over 10 ms
    double clickDb;  // largest sample that does not belong to the tone
};

ToneQuality toneQuality(const std::vector<CSAMPLE>& mono, double amplitude) {
    const double c = 2 * std::cos(2 * kPi * 440.0 / kSampleRate);
    double click = 0;
    double lowest = 1;
    double sum = 0;
    constexpr std::size_t kWindow = 451; // 4.5 periods
    for (std::size_t i = 1; i + 1 < mono.size(); ++i) {
        click = std::max(click, std::abs(mono[i + 1] - c * mono[i] + mono[i - 1]));
        sum += mono[i] * mono[i];
        if (i > kWindow) {
            sum -= mono[i - kWindow] * mono[i - kWindow];
            lowest = std::min(lowest, std::sqrt(2 * sum / kWindow) / amplitude);
        }
    }
    return {20 * std::log10(lowest), 20 * std::log10(click / amplitude)};
}

/// Runs the scaler and returns the given channel
std::vector<CSAMPLE> runScaler(EngineBufferScaleBungee* pScaler,
        SINT frames,
        double* pSourceFrames = nullptr,
        int channel = 0) {
    const int channels = pScaler->getOutputSignal().getChannelCount();
    std::vector<CSAMPLE> output(256 * channels);
    std::vector<CSAMPLE> mono;
    for (SINT done = 0; done < frames; done += 256) {
        const double sourceFrames = pScaler->scaleBuffer(
                output.data(), static_cast<SINT>(output.size()));
        if (pSourceFrames) {
            *pSourceFrames += sourceFrames;
        }
        for (SINT i = 0; i < 256; ++i) {
            mono.push_back(output[i * channels + channel]);
        }
    }
    return mono;
}

double goertzelPower(const std::vector<CSAMPLE>& mono, double hz) {
    const double coeff = 2.0 * std::cos(2.0 * kPi * hz / kSampleRate);
    double s1 = 0.0;
    double s2 = 0.0;
    for (CSAMPLE x : mono) {
        const double s0 = static_cast<double>(x) + coeff * s1 - s2;
        s2 = s1;
        s1 = s0;
    }
    return std::max(0.0, s1 * s1 + s2 * s2 - coeff * s1 * s2);
}

} // namespace

TEST(EngineBufferScaleBungeeTest, TempoAndPitchIndependentWithExactSourceAccounting) {
    constexpr SINT kCallbackFrames = 256;
    constexpr SINT kTotalFrames = 2 * kSampleRate;

    auto runCase = [&](double baseRate, double tempo, double pitch) {
        ToneReadAhead readAhead;
        EngineBufferScaleBungee scaler(&readAhead);
        scaler.setSignal(mixxx::audio::SampleRate(kSampleRate),
                mixxx::audio::ChannelCount::stereo());
        double tempoArg = tempo;
        double pitchArg = pitch;
        scaler.setScaleParameters(baseRate, &tempoArg, &pitchArg);

        std::vector<CSAMPLE> mono;
        mono.reserve(kTotalFrames);
        std::array<CSAMPLE, kCallbackFrames * 2> output{};
        double sourceFrames = 0.0;
        for (SINT done = 0; done < kTotalFrames; done += kCallbackFrames) {
            const SINT frames = std::min(kCallbackFrames, kTotalFrames - done);
            sourceFrames += scaler.scaleBuffer(output.data(), frames * 2);
            for (SINT i = 0; i < frames; ++i) {
                EXPECT_TRUE(util_isfinite(static_cast<double>(output[i * 2])));
                EXPECT_TRUE(util_isfinite(static_cast<double>(output[i * 2 + 1])));
                mono.push_back(output[i * 2]);
            }
        }
        return std::pair{mono, sourceFrames};
    };

    const auto [keylockedAudio, keylockedSource] = runCase(1.0, 0.85, 1.0);
    EXPECT_NEAR(keylockedSource, kTotalFrames * 0.85, 1.0);
    std::vector<CSAMPLE> steadyKeylocked(
            keylockedAudio.begin() + kSampleRate / 2, keylockedAudio.end());
    EXPECT_GT(goertzelPower(steadyKeylocked, 440.0),
            goertzelPower(steadyKeylocked, 374.0) * 100.0);

    const auto [pitchedAudio, pitchedSource] = runCase(1.0, 0.85, 1.25);
    EXPECT_NEAR(pitchedSource, kTotalFrames * 0.85, 1.0);
    std::vector<CSAMPLE> steadyPitched(
            pitchedAudio.begin() + kSampleRate / 2, pitchedAudio.end());
    EXPECT_GT(goertzelPower(steadyPitched, 550.0),
            goertzelPower(steadyPitched, 440.0) * 100.0);

    const auto [nonUnityAudio, nonUnitySource] = runCase(1.125, 0.85, 1.0);
    Q_UNUSED(nonUnityAudio);
    EXPECT_NEAR(nonUnitySource, kTotalFrames * 1.125 * 0.85, 1.0);
}

TEST(EngineBufferScaleBungeeTest, ReversePlaybackAndDirectionSwitchStayFinite) {
    ToneReadAhead readAhead(kSampleRate * 4);
    EngineBufferScaleBungee scaler(&readAhead);
    scaler.setSignal(mixxx::audio::SampleRate(kSampleRate),
            mixxx::audio::ChannelCount::stereo());

    double tempo = -0.85;
    double pitch = 1.0;
    scaler.setScaleParameters(1.0, &tempo, &pitch);

    std::array<CSAMPLE, 512> output{};
    double reverseSource = 0.0;
    double energy = 0.0;
    for (int i = 0; i < 64; ++i) {
        reverseSource += scaler.scaleBuffer(output.data(), output.size());
        for (CSAMPLE sample : output) {
            ASSERT_TRUE(util_isfinite(static_cast<double>(sample)));
            energy += static_cast<double>(sample) * static_cast<double>(sample);
        }
    }
    EXPECT_NEAR(reverseSource, 64 * 256 * 0.85, 1.0);
    EXPECT_LT(readAhead.cursorFrame(), kSampleRate * 4);
    EXPECT_GT(energy, 1.0);

    // Reverse back to forward and verify continuity without NaN/Inf.
    const SINT cursorBeforeForward = readAhead.cursorFrame();
    tempo = 1.0;
    scaler.setScaleParameters(1.0, &tempo, &pitch);
    double forwardSource = 0.0;
    for (int i = 0; i < 32; ++i) {
        forwardSource += scaler.scaleBuffer(output.data(), output.size());
        ASSERT_TRUE(std::all_of(output.begin(), output.end(), [](CSAMPLE sample) {
            return util_isfinite(static_cast<double>(sample));
        }));
    }
    EXPECT_NEAR(forwardSource, 32 * 256 * 1.0, 1.0);
    EXPECT_GT(readAhead.cursorFrame(), cursorBeforeForward);
}

TEST(EngineBufferScaleBungeeTest, HighRateAndSeekClearMaintainWindowBounds) {
    ToneReadAhead readAhead;
    EngineBufferScaleBungee scaler(&readAhead);
    scaler.setSignal(mixxx::audio::SampleRate(kSampleRate),
            mixxx::audio::ChannelCount::stereo());

    double tempo = 8.0;
    double pitch = 1.0;
    scaler.setScaleParameters(1.0, &tempo, &pitch);

    std::array<CSAMPLE, 1024> output{};
    double highRateSource = 0.0;
    for (int i = 0; i < 32; ++i) {
        highRateSource += scaler.scaleBuffer(output.data(), output.size());
        ASSERT_TRUE(std::all_of(output.begin(), output.end(), [](CSAMPLE sample) {
            return util_isfinite(static_cast<double>(sample));
        }));
    }
    EXPECT_NEAR(highRateSource, 32 * 512 * 8.0, 2.0);
    EXPECT_GT(readAhead.cursorFrame(), 100000);

    // Seek and clear must resume cleanly from the new source frame.
    readAhead.seekFrame(kSampleRate * 2);
    scaler.clear();
    tempo = 1.0;
    scaler.setScaleParameters(1.0, &tempo, &pitch);
    const double postSeekSource = scaler.scaleBuffer(output.data(), output.size());
    EXPECT_NEAR(postSeekSource, 512.0, 1.0);
    EXPECT_GT(readAhead.cursorFrame(), kSampleRate * 2);
    EXPECT_TRUE(std::all_of(output.begin(), output.end(), [](CSAMPLE sample) {
        return util_isfinite(static_cast<double>(sample));
    }));
}

TEST(EngineBufferScaleBungeeTest, CacheMissAdvancesAndTransientZeroReadRecovers) {
    SilenceAdvancingReadAhead silenceReadAhead;
    EngineBufferScaleBungee silenceScaler(&silenceReadAhead);
    silenceScaler.setSignal(mixxx::audio::SampleRate(kSampleRate),
            mixxx::audio::ChannelCount::stereo());
    double tempo = 1.0;
    double pitch = 1.0;
    silenceScaler.setScaleParameters(1.0, &tempo, &pitch);
    std::array<CSAMPLE, 1024> output{};

    double silenceSource = 0.0;
    for (int callback = 0; callback < 16; ++callback) {
        silenceSource += silenceScaler.scaleBuffer(output.data(), output.size());
        ASSERT_TRUE(std::all_of(output.begin(), output.end(), [](CSAMPLE sample) {
            return util_isfinite(static_cast<double>(sample));
        }));
    }
    EXPECT_GT(silenceSource, 0.0);
    EXPECT_GT(silenceReadAhead.advancedFrames(), 0);

    ToneReadAhead transientReadAhead;
    EngineBufferScaleBungee retryScaler(&transientReadAhead);
    retryScaler.setSignal(mixxx::audio::SampleRate(kSampleRate),
            mixxx::audio::ChannelCount::stereo());
    tempo = 0.85;
    pitch = 1.0;
    retryScaler.setScaleParameters(1.0, &tempo, &pitch);
    // Inject enough consecutive zero reads to exhaust one callback's zero-read
    // budget, then verify the next callback completes the pending grain.
    transientReadAhead.injectZeroReads(64);
    const double missedSource = retryScaler.scaleBuffer(output.data(), output.size());
    EXPECT_EQ(missedSource, 0.0);
    EXPECT_TRUE(std::all_of(output.begin(), output.end(), [](CSAMPLE sample) {
        return sample == 0.0f;
    }));

    const double recoveredSource = retryScaler.scaleBuffer(output.data(), output.size());
    EXPECT_NEAR(recoveredSource, 512.0 * 0.85, 1.0);
    EXPECT_TRUE(std::all_of(output.begin(), output.end(), [](CSAMPLE sample) {
        return util_isfinite(static_cast<double>(sample));
    }));
}

// The end of a loop must neither be heard as a dip nor as a click
TEST(EngineBufferScaleBungeeTest, JoinsLoopOfOppositePhase) {
    if (!EngineBufferScaleBungee::joinsJumps()) {
        GTEST_SKIP() << "This Bungee library has no spliceGrain()";
    }
    // 110.5, 40.5 and 27.5 periods of 100.23 frames, the last is shorter than
    // a grain of 4096 frames
    for (const SINT loopFrames : {11075, 4059, 2756}) {
        for (const double tempo : {1.0, 0.92, 1.4, -1.0, -0.8}) {
            for (const auto channels : {mixxx::audio::ChannelCount::stereo(),
                         mixxx::audio::ChannelCount::stem()}) {
                LoopedToneReadAhead readAhead(50000, loopFrames);
                EngineBufferScaleBungee scaler(&readAhead);
                scaler.setSignal(mixxx::audio::SampleRate(kSampleRate), channels);
                double tempoRatio = tempo;
                double pitchRatio = 1.0;
                scaler.setScaleParameters(1.0, &tempoRatio, &pitchRatio);
                runScaler(&scaler, 4096);
                double sourceFrames = 0;
                const int channel = channels - 1;
                const auto quality = toneQuality(
                        runScaler(&scaler, 2 * kSampleRate, &sourceFrames, channel),
                        0.5 / channels);
                SCOPED_TRACE(testing::Message()
                        << "loop " << loopFrames << " tempo " << tempo << " channels "
                        << channels);
                EXPECT_GT(quality.lowestDb, -1.0);
                EXPECT_LT(quality.clickDb, -60.0);
                EXPECT_NEAR(sourceFrames,
                        std::ceil(2.0 * kSampleRate / 256) * 256 *
                                std::abs(tempo),
                        2.0);
            }
        }
    }
}

TEST(EngineBufferScaleBungeeTest, LoopChangesStayClean) {
    if (!EngineBufferScaleBungee::joinsJumps()) {
        GTEST_SKIP() << "This Bungee library has no spliceGrain()";
    }
    LoopedToneReadAhead readAhead(50000, 11075);
    EngineBufferScaleBungee scaler(&readAhead);
    scaler.setSignal(mixxx::audio::SampleRate(kSampleRate),
            mixxx::audio::ChannelCount::stereo());
    double tempo = 1.0;
    double pitch = 1.0;
    scaler.setScaleParameters(1.0, &tempo, &pitch);
    runScaler(&scaler, 4096);
    std::vector<CSAMPLE> output;
    const auto run = [&](SINT frames) {
        const auto part = runScaler(&scaler, frames);
        output.insert(output.end(), part.begin(), part.end());
    };
    // Change the loop at many different distances to its end
    for (int i = 0; i < 40; ++i) {
        run(3000 + 256 * i);
        readAhead.m_loopEnd = 50000 + 11075 - 900 * (i % 7);
        run(2000);
        readAhead.m_loopStart = 50000 - 333 * (i % 5);
        tempo = i % 3 ? 1.0 : 1.1;
        scaler.setScaleParameters(1.0, &tempo, &pitch);
    }
    readAhead.m_loopEnabled = false;
    run(8192);
    const auto quality = toneQuality(output, 0.5);
    EXPECT_GT(quality.lowestDb, -1.5);
    EXPECT_LT(quality.clickDb, -50.0);
}

// Several jumps per grain, and more than are kept track of. ReadAheadManager
// crossfades such loops, but this must be safe nevertheless.
TEST(EngineBufferScaleBungeeTest, VeryShortLoopsStayBounded) {
    if (!EngineBufferScaleBungee::joinsJumps()) {
        GTEST_SKIP() << "This Bungee library has no spliceGrain()";
    }
    for (const SINT loopFrames : {1200, 330, 150, 7, 1}) {
        for (const double tempo : {1.0, -0.7, 6.0}) {
            LoopedToneReadAhead readAhead(50000, loopFrames);
            EngineBufferScaleBungee scaler(&readAhead);
            scaler.setSignal(mixxx::audio::SampleRate(kSampleRate),
                    mixxx::audio::ChannelCount::stereo());
            double tempoRatio = tempo;
            double pitchRatio = 1.0;
            scaler.setScaleParameters(1.0, &tempoRatio, &pitchRatio);
            double sourceFrames = 0;
            const auto output = runScaler(&scaler, 20 * 256, &sourceFrames);
            EXPECT_TRUE(std::all_of(output.begin(), output.end(), [](CSAMPLE sample) {
                return util_isfinite(static_cast<double>(sample)) && std::abs(sample) < 1.0f;
            })) << loopFrames;
            if (loopFrames >= 150) {
                EXPECT_NEAR(sourceFrames, 20 * 256 * std::abs(tempo), 2.0) << loopFrames;
            }
        }
    }
}

// The audio next to the loop is not cached
TEST(EngineBufferScaleBungeeTest, MissingAudioNextToLoopDoesNotClick) {
    if (!EngineBufferScaleBungee::joinsJumps()) {
        GTEST_SKIP() << "This Bungee library has no spliceGrain()";
    }
    LoopedToneReadAhead readAhead(50000, 11075);
    readAhead.m_missingBefore = 50000;
    readAhead.m_missingFrom = 50000 + 11075;
    EngineBufferScaleBungee scaler(&readAhead);
    scaler.setSignal(mixxx::audio::SampleRate(kSampleRate),
            mixxx::audio::ChannelCount::stereo());
    double tempo = 1.0;
    double pitch = 1.0;
    scaler.setScaleParameters(1.0, &tempo, &pitch);
    runScaler(&scaler, 4096);
    const auto quality = toneQuality(runScaler(&scaler, kSampleRate), 0.5);
    EXPECT_TRUE(readAhead.m_wasMissing);
    EXPECT_LT(quality.clickDb, -40.0);
}

#endif // __BUNGEE__
