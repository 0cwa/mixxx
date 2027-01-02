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

bool MusicalTimeline::validMeter(const std::vector<MeterSection>& sections) const {
    constexpr uint32_t kMaxPulses = 64;
    if (sections.size() > 4096) {
        return false;
    }
    audio::FramePos previous;
    for (const auto& section : sections) {
        if (section.pulses > kMaxPulses || section.firstBarPulses > kMaxPulses ||
                (!section.pulses && section.firstBarPulses)) {
            return false;
        }
        if (section.origin) {
            if (!section.origin->isValid() || section.origin->value() < 0 ||
                    *section.origin >= m_identity.end ||
                    (previous.isValid() && *section.origin <= previous)) {
                return false;
            }
            previous = *section.origin;
        } else if (sections.size() != 1 || !section.pulses ||
                section.firstBarPulses || section.restartNumbering) {
            return false;
        }
        if (section.groups.empty()) {
            if (section.denominator) {
                return false;
            }
        } else {
            const auto unit = section.denominator;
            if (section.groups.size() != section.pulses || !unit || unit > 64 ||
                    (unit & (unit - 1))) {
                return false;
            }
            uint32_t total = 0;
            for (const auto beats : section.groups) {
                if (!beats || beats > kMaxPulses - total) {
                    return false;
                }
                total += beats;
            }
        }
    }
    return true;
}

MusicalTimeline::Snapshot MusicalTimeline::setMeter(
        uint64_t expectedRevision, std::vector<MeterSection> sections) const {
    if (expectedRevision != m_editRevision ||
            m_editRevision == std::numeric_limits<uint64_t>::max() ||
            sections == m_meter || !validMeter(sections)) {
        return {};
    }
    auto next = std::unique_ptr<MusicalTimeline>(new MusicalTimeline(*this));
    next->m_meter = std::move(sections);
    ++next->m_editRevision;
    next->m_pendingRequest.reset();
    return Snapshot(std::move(next));
}

std::vector<MusicalTimeline::Bar> MusicalTimeline::bars(
        std::span<const audio::FramePos> beats) const {
    if (m_meter.empty() || !m_meter.front().origin) {
        return {};
    }
    audio::FramePos previous;
    for (const auto beat : beats) {
        if (!beat.isValid() || beat.value() < 0 || beat > m_identity.end ||
                (previous.isValid() && beat <= previous)) {
            return {};
        }
        previous = beat;
    }

    std::vector<Bar> result;
    if (m_meter.front().origin->value() > 0) {
        result.push_back({audio::FramePos(0), *m_meter.front().origin, 0, Bar::Kind::Pickup});
    }
    uint64_t number = 1;
    for (size_t i = 0; i < m_meter.size(); ++i) {
        const auto& section = m_meter[i];
        const auto start = *section.origin;
        const auto end = i + 1 == m_meter.size() ? m_identity.end : *m_meter[i + 1].origin;
        const auto first = std::lower_bound(beats.begin(), beats.end(), start);
        if (!section.pulses || first == beats.end() || *first != start) {
            result.push_back({start, end, 0, Bar::Kind::Unknown});
            number = 1;
            continue;
        }
        if (section.restartNumbering) {
            number = 1;
        }
        auto beat = first;
        while (*beat < end) {
            const bool special = beat == first && section.firstBarPulses != 0;
            const auto count = special ? section.firstBarPulses : section.pulses;
            if (beats.end() - beat <= count || beat[count] > end) {
                result.push_back({*beat, end, number++, Bar::Kind::Partial});
                break;
            }
            result.push_back({*beat,
                    beat[count],
                    number++,
                    special ? Bar::Kind::Exceptional : Bar::Kind::Full});
            beat += count;
        }
    }
    return result;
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
    if (expectedRevision != m_editRevision ||
            m_editRevision == std::numeric_limits<uint64_t>::max() ||
            !validPoint(point) || point.source == Source::Generated ||
            (point.source == Source::Imported && suppressed(point)) ||
            std::any_of(m_dismissals.begin(),
                    m_dismissals.end(),
                    [&](const Dismissal& old) {
                        return old.id == point.id && old.kind != point.kind;
                    })) {
        return {};
    }
    auto next = std::unique_ptr<MusicalTimeline>(new MusicalTimeline(*this));
    const auto existing = std::find_if(m_points.begin(),
            m_points.end(),
            [&](const Point& old) { return old.id == point.id; });
    if (existing != m_points.end() &&
            (existing->kind != point.kind ||
                    (point.source == Source::Imported &&
                            existing->source != Source::Generated))) {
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

MusicalTimeline::Snapshot MusicalTimeline::dismiss(
        uint64_t expectedRevision, const Dismissal& decision) const {
    if (expectedRevision != m_editRevision ||
            m_editRevision == std::numeric_limits<uint64_t>::max() ||
            decision.id.isNull() || !decision.start.isValid() ||
            !decision.end.isValid() || decision.start.value() < 0 ||
            decision.start >= decision.end || decision.end > m_identity.end) {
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
    std::copy_if(earlier.m_points.begin(),
            earlier.m_points.end(),
            std::back_inserter(next->m_points),
            [](const Point& point) {
                return point.source != Source::Generated;
            });
    next->m_dismissals = earlier.m_dismissals;
    next->m_meter = earlier.m_meter;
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
    std::erase_if(next->m_points, [](const Point& point) {
        return point.source == Source::Generated;
    });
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

MusicalTimeline::Snapshot MusicalTimeline::publish(
        const Job& completed, const std::vector<Point>& proposals) const {
    if (!m_pendingRequest || completed.request != m_pendingRequest ||
            completed.identity != m_identity ||
            completed.editRevision != m_editRevision ||
            completed.analysisGeneration != m_analysisGeneration) {
        return {};
    }
    auto next = std::unique_ptr<MusicalTimeline>(new MusicalTimeline(*this));
    std::erase_if(next->m_points, [](const Point& point) {
        return point.source == Source::Generated;
    });
    for (const Point& point : proposals) {
        if (!validPoint(point) || point.source != Source::Generated) {
            return {};
        }
        if (suppressed(point)) {
            continue;
        }
        const auto conflict = std::find_if(next->m_points.begin(),
                next->m_points.end(),
                [&](const Point& old) {
                    return old.id == point.id ||
                            (old.kind == point.kind &&
                                    old.frame == point.frame);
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
