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
        const double max = *std::max_element(first, first + support.size());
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
    if (*strongest < 0.55 * frames.size()) {
        return std::nullopt;
    }
    return static_cast<PhraseBoundary::Role>(strongest - support.begin());
}
} // namespace

std::vector<PhraseBoundary> PhraseBoundary::decode(
        std::span<const PhraseModel::Output> frames,
        float threshold,
        std::span<const double> downbeats) {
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
    double last = -1;
    for (double time : downbeats) {
        if (!util_isfinite(time) || time <= last || time < 0 || time * kFps >= count) {
            downbeats = {};
            break;
        }
        last = time;
    }
    auto anchor = downbeats.begin();
    for (int step : peaks) {
        if (suppressed[step] || step < kMargin || step >= count - kMargin) {
            continue;
        }
        // Only correct small frame-localization errors. Keep the model step
        // intact for dismissals and preserve the original grid's precision.
        constexpr double kTolerance = 0.125;
        double time = static_cast<double>(step) / kFps;
        while (anchor != downbeats.end() && *anchor < time - kTolerance) {
            ++anchor;
        }
        if (anchor != downbeats.end() && *anchor <= time + kTolerance &&
                *anchor * kFps >= kMargin && *anchor * kFps < count - kMargin) {
            time = *anchor;
        }
        result.push_back({step, scores[step], std::nullopt, time});
    }
    if (result.empty()) {
        return result;
    }
    auto previous = classify(frames.first(result.front().step));
    size_t kept = 0;
    for (size_t i = 0; i < result.size(); ++i) {
        const int step = result[i].step;
        const int next = i + 1 < result.size() ? result[i + 1].step : count;
        auto role = classify(frames.subspan(step, next - step));
        // Repeated labels can still mark distinct phrases. Preserve a clear
        // hard edge, and do not coalesce two unlabeled spans.
        if (role && role == previous && frames[step][1] < std::log(4.0)) {
            continue;
        }
        result[i].role = role;
        result[kept++] = result[i];
        previous = role;
    }
    result.resize(kept);
    return result;
}

} // namespace mixxx
