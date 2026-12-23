#include "analyzer/phraseboundary.h"

#include <algorithm>
#include <array>
#include <cmath>

#include "util/fpclassify.h"

namespace mixxx {

namespace {
constexpr int kFps = PhraseFeatures::kFramesPerSecond;
constexpr int kExclusion = kFps * 35 / 10;
constexpr int kMargin = kFps * 12 / 10;

std::optional<PhraseBoundary::Role> classify(std::span<const PhraseModel::Output> frames) {
    if (frames.size() < 2 * kFps) {
        return std::nullopt;
    }
    std::array<double, 6> support{};
    for (const auto& frame : frames) {
        const auto first = frame.begin() + 4;
        const double max = *std::max_element(first, frame.end());
        std::array<double, 6> weights{};
        double total = 0;
        for (size_t i = 0; i < weights.size(); ++i) {
            weights[i] = std::exp(first[i] - max);
            total += weights[i];
        }
        for (size_t i = 0; i < weights.size(); ++i) {
            support[i] += weights[i] / total;
        }
    }
    const auto strongest = std::max_element(support.begin(), support.end());
    if (*strongest < 0.8 * frames.size()) {
        return std::nullopt;
    }
    return static_cast<PhraseBoundary::Role>(strongest - support.begin());
}
} // namespace

std::vector<PhraseBoundary> PhraseBoundary::decode(
        std::span<const PhraseModel::Output> frames, float threshold) {
    if (frames.size() < 2 * kMargin + 1 || frames.size() > 2 * 60 * 60 * kFps ||
            !util_isfinite(static_cast<double>(threshold)) || threshold <= 0 || threshold >= 1) {
        return {};
    }
    const int count = static_cast<int>(frames.size());
    std::vector<double> scores;
    scores.reserve(count);
    for (const auto& frame : frames) {
        if (!std::all_of(frame.begin(), frame.end(), [](float x) {
                return util_isfinite(static_cast<double>(x));
            })) {
            return {};
        }
        const auto sigmoid = [](double x) { return 1.0 / (1.0 + std::exp(-x)); };
        scores.push_back(std::sqrt(sigmoid(frame[0]) * sigmoid(frame[1])));
    }
    std::vector<int> peaks;
    for (int i = 1; i < count - 1; ++i) {
        if (scores[i] < threshold || scores[i] <= scores[i - 1]) {
            continue;
        }
        const int start = i;
        while (i + 1 < count && scores[i + 1] == scores[start]) {
            ++i;
        }
        if (i + 1 < count && scores[i + 1] < scores[start]) {
            peaks.push_back((start + i) / 2);
        }
    }
    std::sort(peaks.begin(), peaks.end(), [&](int a, int b) {
        return scores[a] == scores[b] ? a < b : scores[a] > scores[b];
    });
    std::vector<bool> suppressed(count);
    for (int step : peaks) {
        if (suppressed[step]) {
            continue;
        }
        std::fill(suppressed.begin() + std::max(0, step - kExclusion + 1),
                suppressed.begin() + std::min(count, step + kExclusion),
                true);
        suppressed[step] = false;
    }
    std::vector<PhraseBoundary> result;
    std::sort(peaks.begin(), peaks.end());
    for (int step : peaks) {
        if (!suppressed[step] && step >= kMargin && step < count - kMargin) {
            result.push_back({step, scores[step], std::nullopt});
        }
    }
    for (size_t i = 0; i < result.size(); ++i) {
        const int step = result[i].step;
        const int next = i + 1 < result.size() ? result[i + 1].step : count;
        result[i].role = classify(frames.subspan(step, std::min(6 * kFps, next - step)));
    }
    return result;
}

} // namespace mixxx
