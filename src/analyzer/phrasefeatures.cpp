#include "analyzer/phrasefeatures.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <numeric>
#include <utility>

#include "dsp/transforms/FFT.h"
#include "util/fpclassify.h"

namespace mixxx {

namespace {
constexpr int kMaxFrames = 2 * 60 * 60 * PhraseFeatures::kFramesPerSecond;

template<class T>
float dot(const T& a, const T& b) {
    return std::inner_product(a.begin(), a.end(), b.begin(), 0.0f);
}

float level(float value) {
    return std::log(std::max(value, 1.0e-6f));
}
} // namespace

PhraseFeatures::PhraseFeatures(int rate, int channels)
        : m_rate(rate),
          m_channels(channels) {
    if (rate < 8000 || rate > 192000 || channels < 1 || channels > 8) {
        return;
    }
    m_size = 512;
    while (m_size * 2 * kFramesPerSecond <= rate) {
        m_size *= 2;
    }
    m_fft = std::make_unique<FFTReal>(m_size);
    m_window.resize(m_size);
    m_input.resize(m_size);
    m_output.resize(m_size);
    m_bands.resize(m_size / 2 + 1);
    for (int i = 0; i < m_size; ++i) {
        m_window[i] = (1 - std::cos(2 * std::numbers::pi * i / m_size)) / m_size;
    }
    for (int bin = 1; bin <= m_size / 2; ++bin) {
        const double hz = static_cast<double>(bin) * rate / m_size;
        m_bands[bin] = std::clamp(static_cast<int>(4 * std::log2(hz / 35)), 0, kBands - 1);
    }
    m_offset = (rate / kFramesPerSecond - m_size) / 2;
}

PhraseFeatures::~PhraseFeatures() = default;

bool PhraseFeatures::append(std::span<const float> samples) {
    if (!m_fft || samples.size() % m_channels != 0 ||
            samples.size() > static_cast<size_t>(m_rate) * m_channels * 2 ||
            !std::all_of(samples.begin(), samples.end(), [](float v) {
                return util_isfinite(static_cast<double>(v)) &&
                        std::abs(v) < 64;
            })) {
        m_fft.reset();
        return false;
    }
    m_pending.insert(m_pending.end(), samples.begin(), samples.end());
    while (static_cast<size_t>((m_offset + m_size) * m_channels) <= m_pending.size()) {
        if (m_frames.size() >= kMaxFrames) {
            m_fft.reset();
            return false;
        }
        analyze(m_pending.data() + m_offset * m_channels);
        const auto n = static_cast<int64_t>(m_frames.size());
        m_offset += static_cast<int>(n * m_rate / kFramesPerSecond -
                (n - 1) * m_rate / kFramesPerSecond);
    }
    const auto consumed = std::min(m_offset, static_cast<int>(m_pending.size()) / m_channels);
    m_pending.erase(m_pending.begin(), m_pending.begin() + consumed * m_channels);
    m_offset -= consumed;
    return true;
}

void PhraseFeatures::analyze(const float* samples) {
    Spectrum spectrum{};
    for (int ch = 0; ch < m_channels; ++ch) {
        for (int i = 0; i < m_size; ++i) {
            m_input[i] = samples[i * m_channels + ch] * m_window[i];
        }
        m_fft->forwardMagnitude(m_input.data(), m_output.data());
        Spectrum channel{};
        for (int bin = 1; bin <= m_size / 2; ++bin) {
            channel[m_bands[bin]] += static_cast<float>(m_output[bin] * m_output[bin]);
        }
        for (int band = 0; band < kBands; ++band) {
            spectrum[band] += channel[band];
        }
    }
    Frame f{};
    float subBass = 0;
    for (int band = 0; band < kBands; ++band) {
        const float power = spectrum[band] / m_channels;
        // The first five quarter-octave bands extend to about 83 Hz.
        if (band < 5) {
            subBass += power;
        }
        f[0] += power;
        f[1 + (band >= 8) + (band >= 20)] += power;
        spectrum[band] = std::sqrt(std::sqrt(power));
    }
    m_levels.push_back({0.5f * std::log(std::max(f[0], 1.0e-10f)),
            0.5f * std::log(std::max(subBass, 1.0e-10f))});
    for (int j = 0; j < 4; ++j) {
        f[j] = 0.5f * level(f[j] + 1.0e-10f);
    }
    const auto norm = std::sqrt(dot(spectrum, spectrum));
    if (norm > 0.001f) {
        for (auto& x : spectrum) {
            x /= norm;
        }
    }
    if (!m_frames.empty()) {
        f[4] = f[0] - m_frames.back()[0];
        f[5] = f[1] - m_frames.back()[1];
        f[6] = std::max(0.0f, 1 - dot(spectrum, m_spectra.back()));
    }
    f[7] = f[1] - f[3];
    m_spectra.push_back(spectrum);
    m_frames.push_back(f);
}

std::vector<PhraseFeatures::Frame> PhraseFeatures::finish(
        const std::atomic_bool* cancel, std::vector<Levels>* pLevels) {
    if (pLevels) {
        pLevels->clear();
    }
    if (!m_fft || m_frames.size() < 2) {
        return {};
    }
    m_fft.reset();
    const int count = static_cast<int>(m_frames.size());
    const auto cancelled = [cancel] { return cancel && cancel->load(); };
    std::vector<float> levels;
    levels.reserve(count);
    for (const auto& frame : m_frames) {
        levels.push_back(frame[0]);
    }
    const auto loud = levels.begin() + count * 9 / 10;
    std::nth_element(levels.begin(), loud, levels.end());
    for (auto& frame : m_frames) {
        for (int j = 0; j < 4; ++j) {
            frame[j] -= *loud;
        }
    }
    int out = 8;
    for (const int width : {5, 10, 20, 40, 80}) {
        if (cancelled()) {
            return {};
        }
        std::array<std::array<double, kBands + 5>, 2> sums{};
        auto add = [&](int side, int index, int sign) {
            const int pos = std::clamp(index, 0, count - 1);
            for (int j = 0; j < kBands; ++j) {
                sums[side][j] += sign * m_spectra[pos][j];
            }
            for (int j = 0; j < 5; ++j) {
                sums[side][kBands + j] += sign * m_frames[pos][j == 4 ? 6 : j];
            }
        };
        for (int j = 0; j < width; ++j) {
            add(0, j - width, 1);
            add(1, j, 1);
        }
        for (int i = 0; i < count; ++i) {
            float left = 0, right = 0, cross = 0;
            for (int j = 0; j < kBands; ++j) {
                const auto a = static_cast<float>(sums[0][j] / width);
                const auto b = static_cast<float>(sums[1][j] / width);
                left += a * a;
                right += b * b;
                cross += a * b;
            }
            auto& f = m_frames[i];
            f[out] = std::max(0.0f, left + right - 2 * cross);
            f[out + 1] = f[out] / std::max(0.04f, 2 - left - right + 0.04f);
            f[out + 2] = right - left;
            for (int j = 0; j < 5; ++j) {
                f[out + 3 + j] = static_cast<float>(
                        (sums[1][kBands + j] - sums[0][kBands + j]) / width);
            }
            add(0, i - width, -1);
            add(0, i, 1);
            add(1, i, -1);
            add(1, i + width, 1);
        }
        out += 8;
    }
    for (auto& f : m_frames) {
        std::fill(f.begin() + out, f.end(), 1.0f);
    }
    constexpr int kMatch = kFramesPerSecond;
    std::vector<double> prefix(count + 1);
    for (int lag = kMatch; lag <= 16 * kMatch && lag + kMatch < count; ++lag) {
        if (cancelled()) {
            return {};
        }
        const int col = out + 2 * ((lag > 20) + (lag > 40) + (lag > 80));
        for (int i = 0; i + lag < count; ++i) {
            prefix[i + 1] = prefix[i] + std::max(0.0f, 1 - dot(m_spectra[i], m_spectra[i + lag]));
            if (i + 1 >= kMatch) {
                const auto d = static_cast<float>(
                        (prefix[i + 1] - prefix[i + 1 - kMatch]) / kMatch);
                auto& before = m_frames[i + lag][col];
                auto& after = m_frames[i + 1 - kMatch][col + 1];
                before = std::min(before, d);
                after = std::min(after, d);
            }
        }
    }
    if (pLevels) {
        *pLevels = std::move(m_levels);
    }
    return std::move(m_frames);
}
} // namespace mixxx
