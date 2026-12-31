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
    // Soft and hard edges, beat and downbeat, six roles, vocal activity.
    // Classic models leave the final logit constant.
    using Output = std::array<float, 11>;
    using Layout = PhraseFeatures::Layout;
    explicit PhraseModel(std::span<const unsigned char> data);
    static const PhraseModel& embedded();
    bool valid() const {
        return !m_weights.empty();
    }
    Layout layout() const {
        return m_layout;
    }
    float threshold() const {
        return m_threshold;
    }
    std::vector<Output> predict(std::span<const PhraseFeatures::Frame> inputs,
            const std::atomic_bool* cancel = nullptr) const;

    std::vector<Output> predict(std::span<const PhraseFeatures::ContextFrame> inputs,
            const std::atomic_bool* cancel = nullptr) const;

  private:
    Layout m_layout{Layout::Classic};
    float m_threshold{0};
    std::vector<float> m_weights;
};

} // namespace mixxx
