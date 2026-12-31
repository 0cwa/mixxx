#include "analyzer/phrasemeter.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

#include "util/fpclassify.h"

namespace mixxx {
namespace {

constexpr int kFps = PhraseFeatures::kFramesPerSecond;
constexpr double kMinContrast = 0.10;
constexpr double kSwitchCost = 1.25;
constexpr size_t kWindow = 16; // Four bars in 4/4.

struct Pulse {
    double downbeat;
    double boundary;
};

double probability(float value) {
    return 1.0 / (1.0 + std::exp(-static_cast<double>(value)));
}

std::optional<PhraseMeter> choose(std::span<const Pulse> pulses, int offset) {
    const auto count = static_cast<int>(pulses.size());
    double best = 0;
    double runnerUp = 0;
    std::optional<PhraseMeter> result;
    for (int period : {3, 4}) {
        for (int phase = 0; phase < period; ++phase) {
            double strong = 0;
            double weak = 0;
            double aligned = 0;
            double total = 0;
            int downbeats = 0;
            for (int i = 0; i < count; ++i) {
                if ((i + offset) % period == phase) {
                    strong += pulses[i].downbeat;
                    aligned += pulses[i].boundary;
                    ++downbeats;
                } else {
                    weak += pulses[i].downbeat;
                }
                total += pulses[i].boundary;
            }
            if (downbeats == 0 || downbeats == count) {
                continue;
            }
            const double contrast = strong / downbeats - weak / (count - downbeats);
            // Section edges can break a near-tie between beat one and beat three.
            // They cannot establish a meter without downbeat support.
            const double bonus = total >= 1.5 ? 0.08 * aligned / total : 0;
            const double score = contrast >= kMinContrast ? contrast + bonus : contrast;
            if (score > best) {
                runnerUp = best;
                best = score;
                result = PhraseMeter{period, phase};
            } else {
                runnerUp = std::max(runnerUp, score);
            }
        }
    }
    if (best < kMinContrast || best - runnerUp < 0.05) {
        return std::nullopt;
    }
    return result;
}

// Reconsider an isolated disagreement only if independent section
// boundaries support the same downbeat at least four bars apart.
bool hasSectionSupport(std::span<const Pulse> all, PhraseMeter meter) {
    if (meter.pulses != 4) {
        return false;
    }
    size_t first = all.size();
    size_t last = 0;
    double aligned = 0;
    double other = 0;
    for (size_t i = 0; i < all.size(); ++i) {
        if (all[i].boundary > 0 && static_cast<int>(i % 4) == meter.firstDownbeat) {
            first = std::min(first, i);
            last = i;
            aligned += all[i].boundary;
        } else {
            other += all[i].boundary;
        }
    }
    return last >= first + kWindow && aligned >= 2 * other;
}

double downbeatSupport(std::span<const Pulse> pulses, size_t offset, PhraseMeter meter) {
    double sum = 0;
    int count = 0;
    for (size_t i = 0; i < pulses.size(); ++i) {
        if (static_cast<int>(i + offset) % meter.pulses == meter.firstDownbeat) {
            sum += pulses[i].downbeat;
            ++count;
        }
    }
    return sum / count;
}

// Keep a strong local veto. A smaller advantage must persist across
// neighboring windows to overrule both halves of a track.
bool contradictsMeter(std::span<const Pulse> all,
        size_t start,
        PhraseMeter meter,
        PhraseMeter local) {
    const auto window = all.subspan(start, kWindow);
    const double advantage = downbeatSupport(window, start, local) -
            downbeatSupport(window, start, meter);
    if ((kWindow / 4) * advantage >= kSwitchCost) {
        return true;
    }
    const size_t wider = std::min(start < kWindow / 2 ? 0 : start - kWindow / 2,
            all.size() - 2 * kWindow);
    // A section change on the competing phase is evidence of a real
    // displacement. Do not count the opening pickup as a section change.
    if (local.pulses == meter.pulses) {
        for (size_t i = std::max(wider, static_cast<size_t>(local.pulses));
                i < wider + 2 * kWindow;
                ++i) {
            if (static_cast<int>(i % local.pulses) == local.firstDownbeat &&
                    all[i].downbeat > 0.5 && all[i].boundary > 0) {
                return true;
            }
        }
    }
    const auto surrounding = choose(all.subspan(wider, 2 * kWindow), static_cast<int>(wider));
    return surrounding && *surrounding != meter;
}

// Follow a displaced four-beat pattern locally without offering a misleading
// global meter. Crossing an extra beat must outweigh several contrary bars.
std::vector<double> trackPhase(std::span<const Pulse> pulses, std::span<const double> grid) {
    constexpr int kPeriod = 4;
    std::array<double, kPeriod> costs{};
    std::vector<std::array<int, kPeriod>> previous(pulses.size());
    for (size_t i = 0; i < pulses.size(); ++i) {
        const auto best = std::min_element(costs.begin(), costs.end());
        auto next = costs;
        for (int phase = 0; phase < kPeriod; ++phase) {
            // Enter a new phase on the first supported downbeat. A tie on
            // an intervening pickup must not insert a phantom downbeat.
            const bool aligned = i % kPeriod == static_cast<size_t>(phase);
            const bool change = aligned && pulses[i].downbeat > 0.5 &&
                    *best + kSwitchCost < costs[phase];
            previous[i][phase] = change ? static_cast<int>(best - costs.begin()) : phase;
            next[phase] = change ? *best + kSwitchCost : costs[phase];
            if (aligned) {
                // Both boundary heads must agree. Give an edge at most
                // the weight of one strong downbeat, never a free switch.
                next[phase] -= std::max(0.0, pulses[i].downbeat - 0.5) +
                        0.5 * pulses[i].boundary;
            }
        }
        costs = next;
    }
    int phase = static_cast<int>(std::min_element(costs.begin(), costs.end()) - costs.begin());
    std::vector<double> times;
    size_t end = pulses.size();
    for (size_t i = pulses.size(); i-- > 0;) {
        // The last bar before a displacement may be extended. Do not
        // extrapolate a weak pulse into a pickup shorter than a full bar.
        const bool pickup = end < pulses.size() && end - i < kPeriod;
        if (i % kPeriod == static_cast<size_t>(phase) && (!pickup || pulses[i].downbeat > 0.5)) {
            times.push_back(grid[i]);
        }
        if (i == 0 || previous[i][phase] != phase) {
            // A vetoed global meter cannot be restored by a path that
            // never changed phase.
            if ((i == 0 && end == pulses.size()) || end - i < kWindow ||
                    choose(pulses.subspan(i, end - i), static_cast<int>(i)) !=
                            PhraseMeter{kPeriod, phase}) {
                return {};
            }
            end = i;
        }
        phase = previous[i][phase];
    }
    std::reverse(times.begin(), times.end());
    return times;
}

} // namespace

std::optional<PhraseMeter> PhraseMeter::estimate(
        std::span<const PhraseModel::Output> frames,
        std::span<const double> gridSeconds,
        std::vector<double>* pDownbeats) {
    if (pDownbeats) {
        pDownbeats->clear();
    }
    if (gridSeconds.size() < 2 * kWindow || frames.empty() || frames.size() > 2 * 60 * 60 * kFps ||
            gridSeconds.size() > frames.size()) {
        return std::nullopt;
    }
    std::vector<Pulse> strengths;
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
        Pulse pulse{};
        const int end = std::min(static_cast<int>(frames.size()), center + 2);
        for (int i = std::max(0, center - 1); i < end; ++i) {
            const auto& frame = frames[i];
            if (!std::all_of(frame.begin(), frame.begin() + 4, [](float x) {
                    return util_isfinite(static_cast<double>(x));
                })) {
                return std::nullopt;
            }
            beat = std::max(beat, probability(frame[2]));
            pulse.downbeat = std::max(pulse.downbeat, probability(frame[3]));
            const double edge = std::min(probability(frame[0]), probability(frame[1]));
            if (edge > 0.75) {
                pulse.boundary = std::max(pulse.boundary, edge);
            }
        }
        support += beat;
        strengths.push_back(pulse);
    }
    if (strengths.size() < 2 * kWindow || support < 0.53 * strengths.size()) {
        return std::nullopt;
    }
    const auto all = std::span<const Pulse>(strengths);
    const auto half = all.size() / 2;
    const auto result = choose(all, 0);
    const auto left = choose(all.first(half), 0);
    const auto right = choose(all.subspan(half), static_cast<int>(half));
    if (!result || left != result || right != result) {
        if (pDownbeats && left && right && left->pulses == 4 && right->pulses == 4 &&
                left->firstDownbeat != right->firstDownbeat) {
            *pDownbeats = trackPhase(all, gridSeconds);
        }
        return std::nullopt;
    }
    const bool anchored = hasSectionSupport(all, *result);
    bool checkedPath = false;
    bool previousConflict = false;
    const auto lastWindow = all.size() - kWindow;
    for (size_t start = 0;; start = std::min(start + kWindow, lastWindow)) {
        const auto local = choose(all.subspan(start, kWindow), static_cast<int>(start));
        const bool conflict = local && local != result;
        if (conflict) {
            // A fill may briefly favor another phase. Preserve supported
            // phase changes even if the global estimate looks convincing.
            std::vector<double> anchors;
            if (!checkedPath && result->pulses == 4 && local->pulses == 4) {
                checkedPath = true;
                anchors = trackPhase(all, gridSeconds);
            }
            if (!anchors.empty() || !anchored || previousConflict ||
                    contradictsMeter(all, start, *result, *local)) {
                if (pDownbeats) {
                    *pDownbeats = std::move(anchors);
                }
                return std::nullopt;
            }
        }
        previousConflict = conflict;
        if (start == lastWindow) {
            break;
        }
    }
    // Winning by contrast alone is misleading if all phases are weak.
    // Without independent section support, require the same margin above
    // neutral as above the other beats. Preserve local changes first.
    if (!anchored && downbeatSupport(all, 0, *result) < 0.5 + kMinContrast) {
        return std::nullopt;
    }
    if (pDownbeats) {
        for (size_t i = result->firstDownbeat; i < strengths.size(); i += result->pulses) {
            pDownbeats->push_back(gridSeconds[i]);
        }
    }
    return result;
}

} // namespace mixxx
