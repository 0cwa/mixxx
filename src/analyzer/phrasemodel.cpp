#include "analyzer/phrasemodel.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <string_view>

#include "util/fpclassify.h"

namespace mixxx {

namespace {
using Output = PhraseModel::Output;

template<class Input, int Width, int Layers, bool Global>
struct Network {
    static constexpr int kInputs = static_cast<int>(Input{}.size());
    static constexpr int kOutputs = Global ? 11 : 10;
    static constexpr int kReadout = Global ? 2 * Width : Width;
    static constexpr size_t kValues = 2 * kInputs + (3 * kInputs + 1) * Width +
            (Layers - 1) * (3 * Width + 1) * Width + (kReadout + 1) * kOutputs;

    static std::vector<Output> predict(std::span<const Input> inputs,
            const float* weights,
            const std::atomic_bool* cancel);
};

using Classic = Network<PhraseFeatures::Frame, 32, 6, false>;
using Context = Network<PhraseFeatures::ContextFrame, 96, 11, true>;

float readFloat(const unsigned char* input) {
    return std::bit_cast<float>(static_cast<uint32_t>(input[0]) |
            (static_cast<uint32_t>(input[1]) << 8) | (static_cast<uint32_t>(input[2]) << 16) |
            (static_cast<uint32_t>(input[3]) << 24));
}

template<class Input, int Width, int Layers, bool Global>
std::vector<Output> Network<Input, Width, Layers, Global>::predict(
        std::span<const Input> inputs, const float* weights, const std::atomic_bool* cancel) {
    if (inputs.empty() || inputs.size() > 2 * 60 * 60 * PhraseFeatures::kFramesPerSecond) {
        return {};
    }
    const auto cancelled = [cancel] { return cancel && cancel->load(); };
    if (cancelled()) {
        return {};
    }
    const auto count = static_cast<int>(inputs.size());
    std::vector<Input> normalized(count);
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
    using Hidden = std::array<float, Width>;
    std::vector<Hidden> x(count), y(count);
    std::vector<Hidden> kernel(3 * std::max(kInputs, Width));
    for (int layer = 0; layer < Layers; ++layer) {
        const int channels = layer ? Width : kInputs;
        const int dilation = 1 << layer;
        const auto* bias = weights + 3 * channels * Width;
        for (int k = 0; k < 3; ++k) {
            for (int in = 0; in < channels; ++in) {
                for (int out = 0; out < Width; ++out) {
                    kernel[k * channels + in][out] = weights[3 * (out * channels + in) + k];
                }
            }
        }
        for (int t = 0; t < count; ++t) {
            if (t % 64 == 0 && cancelled()) {
                return {};
            }
            auto& target = y[t];
            std::copy_n(bias, Width, target.begin());
            for (int k = 0; k < 3; ++k) {
                const int from = t + (k - 1) * dilation;
                if (from < 0 || from >= count) {
                    continue;
                }
                const auto* source = layer ? x[from].data() : normalized[from].data();
                for (int in = 0; in < channels; ++in) {
                    const auto& row = kernel[k * channels + in];
                    for (int out = 0; out < Width; ++out) {
                        target[out] += source[in] * row[out];
                    }
                }
            }
            for (int out = 0; out < Width; ++out) {
                const float v = target[out] + (layer ? x[t][out] : 0);
                target[out] = v < 0 ? 0.1f * v : v;
            }
        }
        weights = bias + Width;
        x.swap(y);
    }
    // The global term in the linear readout is constant across the track.
    // Fold it into the bias instead of materializing a second hidden sequence.
    Output bias{};
    std::copy_n(weights + kReadout * kOutputs, kOutputs, bias.begin());
    if constexpr (Global) {
        std::array<double, Width> sums{};
        for (const auto& frame : x) {
            for (int in = 0; in < Width; ++in) {
                sums[in] += frame[in];
            }
        }
        for (int out = 0; out < kOutputs; ++out) {
            for (int in = 0; in < Width; ++in) {
                bias[out] += static_cast<float>(sums[in] / count) *
                        weights[out * kReadout + Width + in];
            }
        }
    }
    std::vector<Output> result(count);
    for (int t = 0; t < count; ++t) {
        if (t % 64 == 0 && cancelled()) {
            return {};
        }
        for (int out = 0; out < kOutputs; ++out) {
            float v = bias[out];
            for (int in = 0; in < Width; ++in) {
                v += x[t][in] * weights[out * kReadout + in];
            }
            if (!util_isfinite(static_cast<double>(v))) {
                return {};
            }
            result[t][out] = v;
        }
    }
    return result;
}
} // namespace

PhraseModel::PhraseModel(std::span<const unsigned char> data) {
    constexpr size_t kMagicSize = 8;
    if (data.size() < kMagicSize) {
        return;
    }
    const std::string_view magic(reinterpret_cast<const char*>(data.data()), kMagicSize);
    size_t count;
    if (magic == "MXPHR001") {
        count = Classic::kValues;
    } else if (magic == "MXPHR002") {
        count = Context::kValues;
        m_layout = Layout::Context;
    } else {
        return;
    }
    if (data.size() != kMagicSize + 4 * (1 + count)) {
        return;
    }
    const auto* p = data.data() + kMagicSize;
    m_threshold = readFloat(p);
    if (!util_isfinite(static_cast<double>(m_threshold)) || !(m_threshold > 0 && m_threshold < 1)) {
        return;
    }
    m_weights.resize(count);
    for (auto& weight : m_weights) {
        p += 4;
        weight = readFloat(p);
        if (!util_isfinite(static_cast<double>(weight)) || std::abs(weight) > 1024) {
            m_weights.clear();
            return;
        }
    }
    if (m_layout == Layout::Context &&
            !std::all_of(m_weights.begin() + Context::kInputs,
                    m_weights.begin() + 2 * Context::kInputs,
                    [](float value) { return value > 0 && value <= 100; })) {
        m_weights.clear();
    }
}

std::vector<PhraseModel::Output> PhraseModel::predict(
        std::span<const PhraseFeatures::Frame> inputs, const std::atomic_bool* cancel) const {
    if (!valid() || m_layout != Layout::Classic) {
        return {};
    }
    return Classic::predict(inputs, m_weights.data(), cancel);
}

std::vector<PhraseModel::Output> PhraseModel::predict(
        std::span<const PhraseFeatures::ContextFrame> inputs,
        const std::atomic_bool* cancel) const {
    if (!valid() || m_layout != Layout::Context) {
        return {};
    }
    return Context::predict(inputs, m_weights.data(), cancel);
}

} // namespace mixxx
