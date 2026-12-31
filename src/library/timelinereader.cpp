#include "library/timelinereader.h"

#include <QFutureWatcher>
#include <QtConcurrentRun>
#include <utility>

namespace mixxx {

TimelineReader::Grid::Grid(
        const MusicalTimeline& timeline, std::span<const audio::FramePos> beats)
        : unit(Unit::Pulse) {
    const auto rate = timeline.identity().rate.value();
    const auto& meter = timeline.meter();
    if (meter.empty()) {
        for (auto beat : beats) {
            seconds.push_back(beat.value() / rate);
        }
        return;
    }
    // A reviewed meter has priority, including partial or unknown bars.
    // Never override it with a new model estimate or fill in missing bars.
    unit = meter.size() == 1 && meter.front().pulses == 4 && !meter.front().firstBarPulses
            ? Unit::FourBeatBar
            : Unit::Bar;
    using Kind = MusicalTimeline::Bar::Kind;
    for (const auto& bar : timeline.bars(beats)) {
        if (bar.kind != Kind::Unknown && bar.kind != Kind::Pickup) {
            seconds.push_back(bar.start.value() / rate);
        }
    }
}

TimelineReader::~TimelineReader() {
    cancel();
}

void TimelineReader::cancel() {
    if (m_cancelled) {
        m_cancelled->store(true);
        m_cancelled.reset();
    }
}

void TimelineReader::start(QObject* context,
        const QString& path,
        Request request,
        std::function<void(Result)> finished,
        Grid grid) {
    cancel();
    const auto cancelled = std::make_shared<std::atomic_bool>(false);
    m_cancelled = cancelled;
    auto* watcher = new QFutureWatcher<Result>(context);
    QObject::connect(watcher,
            &QFutureWatcher<Result>::finished,
            context,
            [watcher, cancelled, finished = std::move(finished)] {
                watcher->deleteLater();
                if (!cancelled->load()) {
                    finished(watcher->result());
                }
            });
    watcher->setFuture(QtConcurrent::run([cancelled, path, request, grid = std::move(grid)] {
        Result result;
        if (!cancelled->load()) {
            TimelineSource::Analysis analysis;
            result.source = TimelineSource::read(path,
                    request == Request::Waveform ? &result.peaks : nullptr,
                    cancelled.get(),
                    request == Request::Phrases ? &analysis : nullptr);
            if (!analysis.scores.empty() && !cancelled->load()) {
                std::vector<double> inferred;
                std::span<const double> downbeats(grid.seconds);
                if (grid.unit == Grid::Unit::Pulse) {
                    result.meter = PhraseMeter::estimate(analysis.scores, grid.seconds, &inferred);
                    downbeats = inferred;
                }
                if (grid.unit != Grid::Unit::FourBeatBar &&
                        (!result.meter || result.meter->pulses != 4)) {
                    analysis.levels.clear();
                }
                const auto& model = PhraseModel::embedded();
                result.boundaries = PhraseBoundary::decode(analysis.scores,
                        model.threshold(),
                        downbeats,
                        analysis.levels,
                        model.layout());
            }
        }
        return result;
    }));
}

} // namespace mixxx
