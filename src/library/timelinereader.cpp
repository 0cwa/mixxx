#include "library/timelinereader.h"

#include <QFutureWatcher>
#include <QtConcurrentRun>
#include <utility>

namespace mixxx {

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
        std::vector<double> gridSeconds) {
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
    watcher->setFuture(QtConcurrent::run([cancelled, path, request, grid = std::move(gridSeconds)] {
        Result result;
        if (!cancelled->load()) {
            std::vector<PhraseModel::Output> scores;
            result.source = TimelineSource::read(path,
                    request == Request::Waveform ? &result.peaks : nullptr,
                    cancelled.get(),
                    request == Request::Phrases ? &scores : nullptr);
            if (!scores.empty() && !cancelled->load()) {
                std::vector<double> downbeats;
                result.meter = PhraseMeter::estimate(scores, grid, &downbeats);
                result.boundaries = PhraseBoundary::decode(
                        scores, PhraseModel::embedded().threshold(), downbeats);
            }
        }
        return result;
    }));
}

} // namespace mixxx
