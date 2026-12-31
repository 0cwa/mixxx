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
        bool withPeaks,
        std::function<void(Result)> finished) {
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
    watcher->setFuture(QtConcurrent::run([cancelled, path, withPeaks] {
        Result result;
        if (!cancelled->load()) {
            result.source = TimelineSource::read(
                    path, withPeaks ? &result.peaks : nullptr, cancelled.get());
        }
        return result;
    }));
}

} // namespace mixxx
