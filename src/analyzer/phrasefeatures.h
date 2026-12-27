#pragma once

#include <array>
#include <atomic>
#include <memory>
#include <span>
#include <vector>

class FFTReal;

namespace mixxx {

class PhraseFeatures final {
  public:
    static constexpr int kFramesPerSecond = 10;
    static constexpr int kInputs = 56;
    using Frame = std::array<float, kInputs>;
    struct Levels {
        float full;
        float subBass;
    };

    PhraseFeatures(int rate, int channels);
    ~PhraseFeatures();
    bool append(std::span<const float> samples);
    std::vector<Frame> finish(const std::atomic_bool* cancel = nullptr,
            std::vector<Levels>* pLevels = nullptr);

  private:
    static constexpr int kBands = 32;
    using Spectrum = std::array<float, kBands>;
    void analyze(const float* samples);
    std::unique_ptr<FFTReal> m_fft;
    int m_rate;
    int m_channels;
    int m_size{0};
    int m_offset{0};
    std::vector<int> m_bands;
    std::vector<double> m_window;
    std::vector<double> m_input;
    std::vector<double> m_output;
    std::vector<float> m_pending;
    std::vector<Spectrum> m_spectra;
    std::vector<Frame> m_frames;
    std::vector<Levels> m_levels;
};

} // namespace mixxx
