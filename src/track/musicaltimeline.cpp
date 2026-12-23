#include "track/musicaltimeline.h"

#include <algorithm>
#include <iterator>
#include <limits>
#include <utility>

namespace mixxx {

MusicalTimeline::MusicalTimeline(Identity identity)
        : m_identity(std::move(identity)) {
}

MusicalTimeline::Snapshot MusicalTimeline::create(Identity identity) {
    if (!identity.track.isValid() || identity.audioFingerprint.isEmpty() ||
            !identity.rate.isValid() || !identity.end.isValid() ||
            identity.end.value() <= 0) {
        return {};
    }
    return Snapshot(new MusicalTimeline(std::move(identity)));
}

MusicalTimeline::Job MusicalTimeline::job() const {
    return {m_identity, m_editRevision, m_analysisGeneration, m_pendingRequest};
}

bool MusicalTimeline::validPoint(const Point& point) const {
    return !point.id.isNull() && point.frame.isValid() && point.frame.value() >= 0 &&
            point.frame < m_identity.end;
}

bool MusicalTimeline::suppressed(const Point& point) const {
    return std::any_of(m_dismissals.begin(), m_dismissals.end(), [&](const Dismissal& decision) {
        return point.id == decision.id ||
                (point.kind == decision.kind &&
                        point.frame >= decision.start && point.frame < decision.end);
    });
}

void MusicalTimeline::put(Point point) {
    std::erase_if(m_points, [&](const Point& old) { return old.id == point.id; });
    m_points.push_back(std::move(point));
    std::sort(m_points.begin(), m_points.end(), [](const Point& a, const Point& b) {
        return a.frame == b.frame ? a.id < b.id : a.frame < b.frame;
    });
}

MusicalTimeline::Snapshot MusicalTimeline::edit(uint64_t expectedRevision, Point point) const {
    if (expectedRevision != m_editRevision || m_editRevision == std::numeric_limits<uint64_t>::max() ||
            !validPoint(point) || point.source == Source::Generated ||
            (point.source == Source::Imported && suppressed(point)) ||
            std::any_of(m_dismissals.begin(), m_dismissals.end(), [&](const Dismissal& old) {
                return old.id == point.id && old.kind != point.kind;
            })) {
        return {};
    }
    auto next = std::unique_ptr<MusicalTimeline>(new MusicalTimeline(*this));
    const auto existing = std::find_if(m_points.begin(), m_points.end(),
            [&](const Point& old) { return old.id == point.id; });
    if (existing != m_points.end() && (existing->kind != point.kind ||
                (point.source == Source::Imported && existing->source != Source::Generated))) {
        return {};
    }
    const auto overlap = [&](const Point& old) {
        return old.id != point.id && old.kind == point.kind && old.frame == point.frame;
    };
    if (std::any_of(m_points.begin(), m_points.end(), [&](const Point& old) {
            return overlap(old) && old.source != Source::Generated;
        })) {
        return {};
    }
    std::erase_if(next->m_points, overlap);
    std::erase_if(next->m_dismissals, [&](const Dismissal& old) { return old.id == point.id; });
    next->put(std::move(point));
    ++next->m_editRevision;
    next->m_pendingRequest.reset();
    return Snapshot(std::move(next));
}

MusicalTimeline::Snapshot MusicalTimeline::dismiss(uint64_t expectedRevision, Dismissal decision) const {
    if (expectedRevision != m_editRevision || m_editRevision == std::numeric_limits<uint64_t>::max() ||
            decision.id.isNull() || !decision.start.isValid() || !decision.end.isValid() ||
            decision.start.value() < 0 || decision.start >= decision.end || decision.end > m_identity.end) {
        return {};
    }
    const auto target = std::find_if(m_points.begin(), m_points.end(), [&](const Point& point) {
        return point.id == decision.id && point.kind == decision.kind &&
                point.frame >= decision.start && point.frame < decision.end;
    });
    if (target == m_points.end()) {
        return {};
    }
    auto next = std::unique_ptr<MusicalTimeline>(new MusicalTimeline(*this));
    next->m_dismissals.push_back(decision);
    std::erase_if(next->m_points, [&](const Point& point) { return point.id == decision.id; });
    ++next->m_editRevision;
    next->m_pendingRequest.reset();
    return Snapshot(std::move(next));
}

MusicalTimeline::Snapshot MusicalTimeline::restoreEdits(
        uint64_t expectedRevision, const MusicalTimeline& earlier) const {
    if (expectedRevision != m_editRevision ||
            m_editRevision == std::numeric_limits<uint64_t>::max() ||
            earlier.m_editRevision >= m_editRevision ||
            m_identity.track != earlier.m_identity.track ||
            m_identity.audioFingerprint != earlier.m_identity.audioFingerprint ||
            m_identity.rate != earlier.m_identity.rate ||
            m_identity.end != earlier.m_identity.end) {
        return {};
    }
    auto next = std::unique_ptr<MusicalTimeline>(new MusicalTimeline(*this));
    next->m_points.clear();
    std::copy_if(earlier.m_points.begin(), earlier.m_points.end(), std::back_inserter(next->m_points),
            [](const Point& point) { return point.source != Source::Generated; });
    next->m_dismissals = earlier.m_dismissals;
    ++next->m_editRevision;
    next->m_pendingRequest.reset();
    return Snapshot(std::move(next));
}

MusicalTimeline::Snapshot MusicalTimeline::withGrid(QByteArray digest, uint64_t generation) const {
    if (generation <= m_identity.gridGeneration) {
        return {};
    }
    auto next = std::unique_ptr<MusicalTimeline>(new MusicalTimeline(*this));
    next->m_identity.gridDigest = std::move(digest);
    next->m_identity.gridGeneration = generation;
    std::erase_if(next->m_points, [](const Point& point) { return point.source == Source::Generated; });
    next->m_pendingRequest.reset();
    return Snapshot(std::move(next));
}

MusicalTimeline::Snapshot MusicalTimeline::beginAnalysis(uint64_t generation) const {
    if (generation <= m_analysisGeneration) {
        return {};
    }
    auto next = std::unique_ptr<MusicalTimeline>(new MusicalTimeline(*this));
    next->m_analysisGeneration = generation;
    next->m_pendingRequest = std::make_shared<const AnalysisRequest>();
    return Snapshot(std::move(next));
}

MusicalTimeline::Snapshot MusicalTimeline::publish(const Job& completed, const std::vector<Point>& proposals) const {
    if (!m_pendingRequest || completed.request != m_pendingRequest ||
            completed.identity != m_identity ||
            completed.editRevision != m_editRevision || completed.analysisGeneration != m_analysisGeneration) {
        return {};
    }
    auto next = std::unique_ptr<MusicalTimeline>(new MusicalTimeline(*this));
    std::erase_if(next->m_points, [](const Point& point) { return point.source == Source::Generated; });
    for (const Point& point : proposals) {
        if (!validPoint(point) || point.source != Source::Generated) {
            return {};
        }
        if (suppressed(point)) {
            continue;
        }
        const auto conflict = std::find_if(next->m_points.begin(), next->m_points.end(), [&](const Point& old) {
            return old.id == point.id || (old.kind == point.kind && old.frame == point.frame);
        });
        if (conflict == next->m_points.end()) {
            next->m_points.push_back(point);
        } else if (conflict->source == Source::Generated) {
            return {};
        }
    }
    std::sort(next->m_points.begin(), next->m_points.end(), [](const Point& a, const Point& b) {
        return a.frame == b.frame ? a.id < b.id : a.frame < b.frame;
    });
    next->m_pendingRequest.reset();
    return Snapshot(std::move(next));
}

} // namespace mixxx
