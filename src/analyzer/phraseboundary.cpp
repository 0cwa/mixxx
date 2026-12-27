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
    if (*strongest < 0.60 * frames.size()) {
        return std::nullopt;
    }
    return static_cast<PhraseBoundary::Role>(strongest - support.begin());
}

using Levels = PhraseFeatures::Levels;
using Output = PhraseModel::Output;

// The difference between bar medians in log amplitude is independent of
// the track's reference level. Isolated kick or snare hits have little sway.
Levels median(std::span<const Levels> bar) {
    std::array<float, 6 * kFps + 1> values{};
    const auto middle = values.begin() + bar.size() / 2;
    const auto end = values.begin() + bar.size();
    auto channel = [&](float Levels::* member) {
        std::transform(bar.begin(), bar.end(), values.begin(), [member](const Levels& level) {
            return level.*member;
        });
        std::nth_element(values.begin(), middle, end);
        return *middle;
    };
    return {channel(&Levels::full), channel(&Levels::subBass)};
}

double evidence(std::span<const Output> frames,
        std::span<const Levels> levels,
        int left,
        int center,
        int right) {
    const auto a = median(levels.subspan(left, center - left));
    const auto b = median(levels.subspan(center, right - center));
    // About 6 dB full-band or 12 dB below 83 Hz is a substantial change.
    const double full = std::abs(a.full - b.full) / std::log(2.0);
    const double bass = std::abs(a.subBass - b.subBass) / std::log(4.0);
    const auto coverage = [&](int start, int end) {
        double active = 0;
        for (int i = start; i < end; ++i) {
            active += 1.0 / (1.0 + std::exp(-static_cast<double>(frames[i][10])));
        }
        return active / (end - start);
    };
    // A missing vocal head is constant, so its contribution cancels.
    const double voice = std::abs(coverage(left, center) - coverage(center, right));
    // A lasting change of instrumentation can leave both levels unchanged.
    // A squared distance of 1/8 is about 20 degrees between unit spectra.
    const double spectral = 8.0 * levels[center].contrast;
    const double change = std::min(1.0, std::max({full, bass, voice, spectral}));
    const auto edge = std::max({frames[center - 1][0], frames[center][0], frames[center + 1][0]});
    const double soft = 1.0 / (1.0 + std::exp(-static_cast<double>(edge)));
    return 0.5 * soft + 0.5 * change;
}

// Maximize the joint evidence of a chain of cuts, with a small cost for
// departing from the preferred length. A flat stretch may stay unsplit.
void subdivide(std::span<const Output> frames,
        std::span<const Levels> levels,
        std::span<const double> grid,
        double begin,
        double end,
        std::optional<PhraseBoundary::Role> role,
        std::vector<PhraseBoundary>* pResult) {
    using Role = PhraseBoundary::Role;
    if (role && role != Role::Intro && role != Role::Outro && role != Role::Groove) {
        return;
    }
    const auto first = std::lower_bound(grid.begin(), grid.end(), begin - 0.125);
    const auto last = std::lower_bound(first, grid.end(), end - 0.125);
    int bars = static_cast<int>(last - first);
    if (bars < 16) {
        return;
    }
    // Count only complete bars. A truncated outro or a shortened input
    // grid must not furnish a full phrase after the last proposed cut.
    const double barDuration = last[-1] - last[-2];
    if (end - last[-1] < barDuration - 0.125) {
        --bars;
    }
    const int preferred = bars >= 80 ? 32 : 16;
    struct Cut {
        double score = 0;
        double confidence = 0;
        int previous = 0;
        int bestAligned = 0;
    };
    std::vector<Cut> cuts(bars);
    const auto step = [first](int i) { return static_cast<int>(std::round(first[i] * kFps)); };
    int best = 0;
    for (int i = 8; i <= bars - 8; ++i) {
        auto& cut = cuts[i];
        cut.bestAligned = cuts[i - 8].bestAligned;
        cut.confidence = evidence(frames, levels, step(i - 1), step(i), step(i + 1));
        // Require stronger corroboration for an unlabelled section.
        const double reward = cut.confidence - (role ? 0.48 : 0.65);
        if (reward <= 0) {
            continue;
        }
        for (int length : {8, 16, 32}) {
            if (i < length) {
                continue;
            }
            const double cost = length == preferred ? 0 : 0.10;
            const int start = i - length;
            // Allow up to seven pickup bars at the start of the chain.
            const double prefix = start < 8 ? -0.025 * start : cuts[start].score;
            if (start >= 8 && prefix == 0) {
                continue;
            }
            const double score = prefix + reward - cost;
            if (score > cut.score) {
                cut.score = score;
                cut.previous = start < 8 ? 0 : start;
            }
        }
        // Preserve the eight-bar phase across uneventful stretches. A
        // missing intermediate edge must not hide a much later change.
        if (i >= 24) {
            const int prior = cuts[i - 24].bestAligned;
            const double score = cuts[prior].score + reward - 0.15 - (prior ? 0 : 0.025 * (i % 8));
            if (score > cut.score) {
                cut.score = score;
                cut.previous = prior;
            }
        }
        if (cut.score > cuts[cut.bestAligned].score) {
            cut.bestAligned = i;
        }
        if (cut.score > cuts[best].score) {
            best = i;
        }
    }
    const size_t start = pResult->size();
    while (best > 0) {
        pResult->push_back({step(best), cuts[best].confidence, role, first[best]});
        best = cuts[best].previous;
    }
    std::reverse(pResult->begin() + start, pResult->end());
}
} // namespace

std::vector<PhraseBoundary> PhraseBoundary::decode(
        std::span<const PhraseModel::Output> frames,
        float threshold,
        std::span<const double> downbeats,
        std::span<const Levels> levels,
        PhraseModel::Layout layout) {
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
        // MXPHR002 is calibrated on the soft head. Its hard head
        // distinguishes major changes from subdivisions of the same role.
        scores.push_back(layout == PhraseModel::Layout::Context
                        ? sigmoid(frame[0])
                        : std::sqrt(sigmoid(frame[0]) * sigmoid(frame[1])));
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
    const auto opening = classify(frames.first(result.empty() ? count : result.front().step));
    auto previous = opening;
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
    // A sparse break can resemble the outro. Reserve edge labels for the
    // first change (possibly after a pickup) and the final structural span.
    // Later subdivisions of those spans can carry the same role.
    for (size_t i = 0; i < result.size(); ++i) {
        auto& role = result[i].role;
        if ((role == Role::Intro && i != 0) ||
                (role == Role::Outro && i + 1 != result.size())) {
            role.reset();
        }
    }
    if (levels.size() != frames.size() || downbeats.size() < 16 ||
            !std::all_of(levels.begin(), levels.end(), [](Levels level) {
                return util_isfinite(static_cast<double>(level.full)) &&
                        util_isfinite(static_cast<double>(level.subBass)) &&
                        util_isfinite(static_cast<double>(level.contrast));
            })) {
        return result;
    }
    // Four consecutive beats, each 0.24–1.5 s apart. This also bounds the
    // one-bar windows used by the median and keeps adjacent steps distinct.
    const double meanBar = (downbeats.back() - downbeats.front()) / (downbeats.size() - 1);
    for (size_t i = 1; i < downbeats.size(); ++i) {
        const double bar = downbeats[i] - downbeats[i - 1];
        // Allow small tempo drift, but do not count through a missing
        // downbeat or a large tempo change as if this were a steady grid.
        if (bar < 0.95 || bar > 6.01 || std::abs(bar - meanBar) > 0.2 * meanBar) {
            return result;
        }
    }
    std::vector<PhraseBoundary> phrases;
    double begin = 0;
    auto role = opening == Role::Outro ? std::nullopt : opening;
    for (const auto& edge : result) {
        subdivide(frames, levels, downbeats, begin, edge.seconds, role, &phrases);
        phrases.push_back(edge);
        role = edge.role;
        begin = edge.seconds;
    }
    subdivide(frames, levels, downbeats, begin, static_cast<double>(count) / kFps, role, &phrases);
    return phrases;
}

} // namespace mixxx
