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
    int step;
    double confidence;
    std::optional<Role> role;
    static std::vector<PhraseBoundary> decode(
            std::span<const PhraseModel::Output> frames, float threshold);
};

} // namespace mixxx
