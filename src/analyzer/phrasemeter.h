#pragma once

#include <optional>
#include <span>

#include "analyzer/phrasemodel.h"

namespace mixxx {

struct PhraseMeter final {
    int pulses;
    int firstDownbeat;
    bool operator==(const PhraseMeter&) const = default;
    static std::optional<PhraseMeter> estimate(
            std::span<const PhraseModel::Output> frames, std::span<const double> gridSeconds);
};

} // namespace mixxx
