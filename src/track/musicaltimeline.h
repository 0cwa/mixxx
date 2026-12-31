#pragma once

#include <QByteArray>
#include <QString>
#include <QUuid>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

#include "audio/frame.h"
#include "audio/types.h"
#include "track/trackid.h"

namespace mixxx {

class MusicalTimeline final {
    struct AnalysisRequest {};

  public:
    enum class Kind { PlayableCut,
        SectionEdge };
    enum class Source { Manual,
        Accepted,
        Imported,
        Generated };

    struct Identity {
        TrackId track;
        QByteArray audioFingerprint;
        audio::SampleRate rate;
        audio::FramePos end;
        QByteArray gridDigest;
        uint64_t gridGeneration;
        bool operator==(const Identity&) const = default;
    };

    struct Point {
        QUuid id;
        audio::FramePos frame;
        Kind kind;
        Source source;
        QString role;
        bool operator==(const Point&) const = default;
    };

    struct Dismissal {
        QUuid id;
        Kind kind;
        audio::FramePos start;
        audio::FramePos end;
    };

    struct MeterSection {
        std::optional<audio::FramePos> origin;
        uint32_t pulses{0};
        uint32_t denominator{0};
        std::vector<uint32_t> groups;
        uint32_t firstBarPulses{0};
        bool restartNumbering{false};
        bool operator==(const MeterSection&) const = default;
    };

    struct Bar {
        enum class Kind { Pickup,
            Full,
            Exceptional,
            Partial,
            Unknown };
        audio::FramePos start;
        audio::FramePos end;
        uint64_t number;
        Kind kind;
        bool operator==(const Bar&) const = default;
    };

    struct Job {
        Identity identity;
        uint64_t editRevision;
        uint64_t analysisGeneration;
        std::shared_ptr<const AnalysisRequest> request;
    };

    using Snapshot = std::shared_ptr<const MusicalTimeline>;
    static Snapshot create(Identity identity);
    enum class DecodeError { None,
        Invalid,
        UnsupportedVersion };
    struct DecodeResult {
        Snapshot snapshot;
        DecodeError error;
    };
    QByteArray serialize() const;
    static DecodeResult deserialize(const QByteArray& bytes);

    Job job() const;
    Snapshot setMeter(uint64_t expectedRevision, std::vector<MeterSection> sections) const;
    const std::vector<MeterSection>& meter() const {
        return m_meter;
    }
    std::vector<Bar> bars(std::span<const audio::FramePos> beats) const;
    Snapshot edit(uint64_t expectedRevision, Point point) const;
    Snapshot dismiss(uint64_t expectedRevision, const Dismissal& decision) const;
    Snapshot restoreEdits(uint64_t expectedRevision, const MusicalTimeline& earlier) const;
    Snapshot withGrid(QByteArray digest, uint64_t generation) const;
    Snapshot beginAnalysis(uint64_t generation) const;
    Snapshot publish(const Job& job, const std::vector<Point>& proposals) const;

    const Identity& identity() const {
        return m_identity;
    }
    uint64_t editRevision() const {
        return m_editRevision;
    }
    const std::vector<Point>& points() const {
        return m_points;
    }
    const std::vector<Dismissal>& dismissals() const {
        return m_dismissals;
    }

  private:
    explicit MusicalTimeline(Identity identity);
    bool validMeter(const std::vector<MeterSection>& sections) const;
    bool validPoint(const Point& point) const;
    bool suppressed(const Point& point) const;
    void put(Point point);

    Identity m_identity;
    uint64_t m_editRevision{0};
    uint64_t m_analysisGeneration{0};
    std::shared_ptr<const AnalysisRequest> m_pendingRequest;
    std::vector<MeterSection> m_meter;
    std::vector<Point> m_points;
    std::vector<Dismissal> m_dismissals;
};

} // namespace mixxx
