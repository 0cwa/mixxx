#pragma once

#include <QObject>
#include <atomic>
#include <functional>
#include <memory>

#include "library/timelineeditor.h"

namespace mixxx {

class TimelineReader final {
  public:
    struct Result {
        TimelineSource source;
        std::vector<float> peaks;
    };

    TimelineReader() = default;
    TimelineReader(const TimelineReader&) = delete;
    TimelineReader& operator=(const TimelineReader&) = delete;
    ~TimelineReader();
    void cancel();
    void start(QObject* context,
            const QString& path,
            bool withPeaks,
            std::function<void(Result)> finished);

  private:
    std::shared_ptr<std::atomic_bool> m_cancelled;
};

} // namespace mixxx
