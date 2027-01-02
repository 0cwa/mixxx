#pragma once

#include <optional>
#include <span>
#include <vector>

#include "analyzer/phrasemodel.h"

namespace mixxx {

struct PhraseMeter final {
    int pulses;
    int firstDownbeat;
    bool operator==(const PhraseMeter&) const = default;
    /// Return a steady meter only when the whole grid agrees. For a sustained
    /// phase change, pDownbeats may still contain locally supported anchors.
    static std::optional<PhraseMeter> estimate(
            std::span<const PhraseModel::Output> frames,
            std::span<const double> gridSeconds,
            std::vector<double>* pDownbeats = nullptr);
};

} // namespace mixxx
