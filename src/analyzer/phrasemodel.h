#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <span>
#include <vector>

#include "analyzer/phrasefeatures.h"

namespace mixxx {

class PhraseModel final {
  public:
    using Output = std::array<float, 10>;
    explicit PhraseModel(std::span<const unsigned char> data);
    static const PhraseModel& embedded();
    bool valid() const {
        return !m_weights.empty();
    }
    float threshold() const {
        return m_threshold;
    }
    std::vector<Output> predict(std::span<const PhraseFeatures::Frame> inputs,
            const std::atomic_bool* cancel = nullptr) const;

  private:
    float m_threshold{0};
    std::vector<float> m_weights;
};

} // namespace mixxx
