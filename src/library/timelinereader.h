#pragma once

#include <QObject>
#include <atomic>
#include <functional>
#include <memory>
#include <span>

#include "analyzer/phraseboundary.h"
#include "analyzer/phrasemeter.h"
#include "library/timelineeditor.h"

namespace mixxx {

class TimelineReader final {
  public:
    enum class Request { Fingerprint,
        Waveform,
        Phrases };
    struct Grid {
        enum class Unit { Pulse,
            Bar,
            FourBeatBar };
        Grid()
                : unit(Unit::Pulse) {
        }
        Grid(const MusicalTimeline& timeline, std::span<const audio::FramePos> beats);
        Unit unit;
        std::vector<double> seconds;
    };
    struct Result {
        TimelineSource source;
        std::vector<float> peaks;
        std::vector<PhraseBoundary> boundaries;
        std::optional<PhraseMeter> meter;
    };

    TimelineReader() = default;
    TimelineReader(const TimelineReader&) = delete;
    TimelineReader& operator=(const TimelineReader&) = delete;
    ~TimelineReader();
    void cancel();
    void start(QObject* context,
            const QString& path,
            Request request,
            std::function<void(Result)> finished,
            Grid grid = {});

  private:
    std::shared_ptr<std::atomic_bool> m_cancelled;
};

} // namespace mixxx
