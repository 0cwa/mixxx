#include "analyzer/phrasemeter.h"

#include <algorithm>
#include <cmath>

#include "util/fpclassify.h"

namespace mixxx {

namespace {
constexpr int kFps = PhraseFeatures::kFramesPerSecond;

std::optional<PhraseMeter> choose(std::span<const double> strengths, int offset) {
    const auto count = static_cast<int>(strengths.size());
    double best = 0;
    double runnerUp = 0;
    std::optional<PhraseMeter> result;
    for (int pulses : {3, 4}) {
        for (int phase = 0; phase < pulses; ++phase) {
            double strong = 0;
            double weak = 0;
            int downbeats = 0;
            for (int i = 0; i < count; ++i) {
                if ((i + offset) % pulses == phase) {
                    strong += strengths[i];
                    ++downbeats;
                } else {
                    weak += strengths[i];
                }
            }
            if (downbeats == 0 || downbeats == count) {
                continue;
            }
            const double contrast = strong / downbeats - weak / (count - downbeats);
            if (contrast > best) {
                runnerUp = best;
                best = contrast;
                result = PhraseMeter{pulses, phase};
            } else {
                runnerUp = std::max(runnerUp, contrast);
            }
        }
    }
    if (best < 0.10 || best - runnerUp < 0.05) {
        return std::nullopt;
    }
    return result;
}
} // namespace

std::optional<PhraseMeter> PhraseMeter::estimate(
        std::span<const PhraseModel::Output> frames, std::span<const double> gridSeconds) {
    if (gridSeconds.size() < 32 || frames.empty() || frames.size() > 2 * 60 * 60 * kFps ||
            gridSeconds.size() > frames.size()) {
        return std::nullopt;
    }
    std::vector<double> strengths;
    strengths.reserve(gridSeconds.size());
    double last = -1;
    double support = 0;
    for (const double time : gridSeconds) {
        if (!util_isfinite(time) || time < 0 || time * kFps > frames.size() + 1.0 ||
                (last >= 0 && (time - last < 0.24 || time - last > 1.5))) {
            return std::nullopt;
        }
        last = time;
        const auto center = static_cast<int>(std::round(time * kFps));
        if (center >= static_cast<int>(frames.size())) {
            if (strengths.size() + 1 != gridSeconds.size()) {
                return std::nullopt;
            }
            break;
        }
        double beat = 0;
        double downbeat = 0;
        for (int i = std::max(0, center - 1);
                i <= std::min(static_cast<int>(frames.size()) - 1, center + 1);
                ++i) {
            if (!util_isfinite(static_cast<double>(frames[i][2])) ||
                    !util_isfinite(static_cast<double>(frames[i][3]))) {
                return std::nullopt;
            }
            beat = std::max(beat, 1.0 / (1.0 + std::exp(-static_cast<double>(frames[i][2]))));
            downbeat = std::max(downbeat,
                    1.0 / (1.0 + std::exp(-static_cast<double>(frames[i][3]))));
        }
        support += beat;
        strengths.push_back(downbeat);
    }
    if (strengths.size() < 32 || support < 0.53 * strengths.size()) {
        return std::nullopt;
    }
    const auto all = std::span<const double>(strengths);
    const auto half = all.size() / 2;
    const auto result = choose(all, 0);
    if (!result || choose(all.first(half), 0) != result ||
            choose(all.subspan(half), static_cast<int>(half)) != result) {
        return std::nullopt;
    }
    constexpr size_t kWindow = 16;
    const auto lastWindow = all.size() - kWindow;
    for (size_t start = 0;; start = std::min(start + kWindow, lastWindow)) {
        const auto local = choose(all.subspan(start, kWindow), static_cast<int>(start));
        if (local && local != result) {
            return std::nullopt;
        }
        if (start == lastWindow) {
            break;
        }
    }
    return result;
}

} // namespace mixxx
