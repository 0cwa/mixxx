#pragma once

#include <optional>
#include <span>
#include <vector>

#include "analyzer/phrasemodel.h"

namespace mixxx {

struct PhraseBoundary final {
    enum class Role { Intro,
        Buildup,
        Drop,
        Breakdown,
        Outro,
        Groove };
    /// Model frame retained as the stable identity across grid corrections.
    int step;
    double confidence;
    std::optional<Role> role;
    double seconds;
    /// Only supply levels for subdivision on a steady four-beat grid.
    static std::vector<PhraseBoundary> decode(
            std::span<const PhraseModel::Output> frames,
            float threshold,
            std::span<const double> downbeats = {},
            std::span<const PhraseFeatures::Levels> levels = {},
            PhraseModel::Layout layout = PhraseModel::Layout::Classic);
};

} // namespace mixxx
