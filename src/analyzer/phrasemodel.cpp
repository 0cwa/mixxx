#include "analyzer/phrasemodel.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <string_view>

#include "util/fpclassify.h"

namespace mixxx {

namespace {
constexpr int kInputs = PhraseFeatures::kInputs;
constexpr int kWidth = 32;
constexpr int kLayers = 6;
constexpr int kOutputs = static_cast<int>(PhraseModel::Output{}.size());
constexpr size_t kValues = 2 * kInputs + (3 * kInputs + 1) * kWidth +
        (kLayers - 1) * (3 * kWidth + 1) * kWidth + (kWidth + 1) * kOutputs;

float readFloat(const unsigned char* input) {
    return std::bit_cast<float>(static_cast<uint32_t>(input[0]) |
            (static_cast<uint32_t>(input[1]) << 8) | (static_cast<uint32_t>(input[2]) << 16) |
            (static_cast<uint32_t>(input[3]) << 24));
}
} // namespace

PhraseModel::PhraseModel(std::span<const unsigned char> data) {
    constexpr std::string_view kMagic = "MXPHR001";
    if (data.size() != kMagic.size() + 4 * (1 + kValues) ||
            !std::equal(kMagic.begin(), kMagic.end(), data.begin())) {
        return;
    }
    const auto* p = data.data() + kMagic.size();
    m_threshold = readFloat(p);
    if (!util_isfinite(static_cast<double>(m_threshold)) || !(m_threshold > 0 && m_threshold < 1)) {
        return;
    }
    m_weights.resize(kValues);
    for (auto& weight : m_weights) {
        p += 4;
        weight = readFloat(p);
        if (!util_isfinite(static_cast<double>(weight)) || std::abs(weight) > 1024) {
            m_weights.clear();
            return;
        }
    }
}

std::vector<PhraseModel::Output> PhraseModel::predict(std::span<const PhraseFeatures::Frame> inputs,
        const std::atomic_bool* cancel) const {
    if (!valid() || inputs.empty() ||
            inputs.size() > 2 * 60 * 60 * PhraseFeatures::kFramesPerSecond) {
        return {};
    }
    const auto cancelled = [cancel] { return cancel && cancel->load(); };
    if (cancelled()) {
        return {};
    }
    const auto count = static_cast<int>(inputs.size());
    const auto* weights = m_weights.data();
    std::vector<PhraseFeatures::Frame> normalized(count);
    for (int i = 0; i < count; ++i) {
        for (int j = 0; j < kInputs; ++j) {
            if (!util_isfinite(static_cast<double>(inputs[i][j]))) {
                return {};
            }
            normalized[i][j] = std::clamp(
                    (inputs[i][j] - weights[j]) * weights[kInputs + j], -5.0f, 5.0f);
        }
    }
    weights += kInputs * 2;
    using Hidden = std::array<float, kWidth>;
    std::vector<Hidden> x(count), y(count);
    for (int layer = 0; layer < kLayers; ++layer) {
        const int channels = layer ? kWidth : kInputs;
        const int dilation = 1 << layer;
        const auto* bias = weights + 3 * channels * kWidth;
        std::array<Hidden, 3 * kInputs> kernel;
        for (int k = 0; k < 3; ++k) {
            for (int in = 0; in < channels; ++in) {
                for (int out = 0; out < kWidth; ++out) {
                    kernel[k * channels + in][out] = weights[3 * (out * channels + in) + k];
                }
            }
        }
        for (int t = 0; t < count; ++t) {
            if (t % 64 == 0 && cancelled()) {
                return {};
            }
            auto& target = y[t];
            std::copy_n(bias, kWidth, target.begin());
            for (int k = 0; k < 3; ++k) {
                const int from = t + (k - 1) * dilation;
                if (from < 0 || from >= count) {
                    continue;
                }
                const auto* source = layer ? x[from].data() : normalized[from].data();
                for (int in = 0; in < channels; ++in) {
                    const auto& row = kernel[k * channels + in];
                    for (int out = 0; out < kWidth; ++out) {
                        target[out] += source[in] * row[out];
                    }
                }
            }
            for (int out = 0; out < kWidth; ++out) {
                const float v = target[out] + (layer ? x[t][out] : 0);
                target[out] = v < 0 ? 0.1f * v : v;
            }
        }
        weights = bias + kWidth;
        x.swap(y);
    }
    std::vector<Output> result(count);
    for (int t = 0; t < count; ++t) {
        for (int out = 0; out < kOutputs; ++out) {
            float v = weights[kWidth * kOutputs + out];
            for (int in = 0; in < kWidth; ++in) {
                v += x[t][in] * weights[out * kWidth + in];
            }
            if (!util_isfinite(static_cast<double>(v))) {
                return {};
            }
            result[t][out] = v;
        }
    }
    return result;
}

} // namespace mixxx
