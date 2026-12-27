#include <QSet>
#include <algorithm>
#include <optional>
#include <set>

#include "proto/musicaltimeline.pb.h"
#include "track/musicaltimeline.h"

namespace mixxx {
namespace {

using Timeline = MusicalTimeline;
using Record = proto::MusicalTimelineRecord;
constexpr int kVersion = 1;
constexpr int kMeterVersion = 2;
constexpr int kMaxBytes = 4 * 1024 * 1024;

Record::Kind encode(Timeline::Kind kind) {
    return kind == Timeline::Kind::PlayableCut ? Record::PLAYABLE_CUT : Record::SECTION_EDGE;
}

std::optional<Timeline::Kind> decode(Record::Kind kind) {
    switch (kind) {
    case Record::PLAYABLE_CUT:
        return Timeline::Kind::PlayableCut;
    case Record::SECTION_EDGE:
        return Timeline::Kind::SectionEdge;
    default:
        return std::nullopt;
    }
}

Record::Source encode(Timeline::Source source) {
    switch (source) {
    case Timeline::Source::Manual:
        return Record::MANUAL;
    case Timeline::Source::Accepted:
        return Record::ACCEPTED;
    case Timeline::Source::Imported:
        return Record::IMPORTED;
    default:
        return Record::SOURCE_UNSPECIFIED;
    }
}

std::optional<Timeline::Source> decode(Record::Source source) {
    switch (source) {
    case Record::MANUAL:
        return Timeline::Source::Manual;
    case Record::ACCEPTED:
        return Timeline::Source::Accepted;
    case Record::IMPORTED:
        return Timeline::Source::Imported;
    default:
        return std::nullopt;
    }
}
} // namespace

QByteArray MusicalTimeline::serialize() const {
    Record record;
    record.set_format_version(m_meter.empty() ? kVersion : kMeterVersion);
    for (const auto& section : m_meter) {
        auto* row = record.add_meter();
        row->set_phase_known(section.origin.has_value());
        if (section.origin) {
            row->set_origin_frame(section.origin->value());
        }
        row->set_pulses(section.pulses);
        row->set_denominator(section.denominator);
        for (const auto group : section.groups) {
            row->add_groups(group);
        }
        row->set_first_bar_pulses(section.firstBarPulses);
        row->set_restart_numbering(section.restartNumbering);
    }
    record.set_track_id(m_identity.track.toVariant().toInt());
    record.set_audio_fingerprint(m_identity.audioFingerprint.toStdString());
    record.set_sample_rate(m_identity.rate.value());
    record.set_end_frame(m_identity.end.value());
    record.set_grid_digest(m_identity.gridDigest.toStdString());
    record.set_edit_revision(m_editRevision);
    for (const Point& point : m_points) {
        if (point.source == Source::Generated) {
            continue;
        }
        auto* row = record.add_points();
        row->set_id(point.id.toRfc4122().toStdString());
        row->set_frame(point.frame.value());
        row->set_kind(encode(point.kind));
        row->set_source(encode(point.source));
        row->set_role(point.role.toStdString());
    }
    for (const Dismissal& dismissal : m_dismissals) {
        auto* row = record.add_dismissals();
        row->set_id(dismissal.id.toRfc4122().toStdString());
        row->set_kind(encode(dismissal.kind));
        row->set_first_frame(dismissal.start.value());
        row->set_end_frame(dismissal.end.value());
    }
    const auto size = record.ByteSizeLong();
    if (size > kMaxBytes) {
        return {};
    }
    const auto byteCount = static_cast<int>(size);
    QByteArray bytes(byteCount, Qt::Uninitialized);
    return record.SerializeToArray(bytes.data(), byteCount) ? bytes : QByteArray{};
}

MusicalTimeline::DecodeResult MusicalTimeline::deserialize(const QByteArray& bytes) {
    const DecodeResult invalid{{}, DecodeError::Invalid};
    Record record;
    if (bytes.isEmpty() || bytes.size() > kMaxBytes ||
            !record.ParseFromArray(bytes.constData(), static_cast<int>(bytes.size()))) {
        return invalid;
    }
    if (record.format_version() != kVersion && record.format_version() != kMeterVersion) {
        return {{}, DecodeError::UnsupportedVersion};
    }
    Identity identity{TrackId(QVariant(record.track_id())),
            QByteArray::fromStdString(record.audio_fingerprint()),
            audio::SampleRate(record.sample_rate()),
            audio::FramePos(record.end_frame()),
            QByteArray::fromStdString(record.grid_digest()),
            0};
    auto next = create(std::move(identity));
    if (!next) {
        return invalid;
    }
    auto restored = std::unique_ptr<MusicalTimeline>(new MusicalTimeline(*next));
    if ((record.format_version() == kVersion) != record.meter().empty() ||
            record.meter_size() > 4096) {
        return invalid;
    }
    for (const auto& row : record.meter()) {
        MeterSection section;
        if (row.phase_known()) {
            section.origin = audio::FramePos(row.origin_frame());
        } else if (row.origin_frame() != 0) {
            return invalid;
        }
        section.pulses = row.pulses();
        section.denominator = row.denominator();
        section.groups.assign(row.groups().begin(), row.groups().end());
        section.firstBarPulses = row.first_bar_pulses();
        section.restartNumbering = row.restart_numbering();
        restored->m_meter.push_back(std::move(section));
    }
    if (!restored->validMeter(restored->m_meter)) {
        return invalid;
    }
    QSet<QUuid> seen;
    std::set<std::pair<Kind, double>> positions;
    for (const auto& row : record.points()) {
        const auto id = QUuid::fromRfc4122(QByteArray::fromStdString(row.id()));
        const auto kind = decode(row.kind());
        const auto source = decode(row.source());
        if (!kind || !source || seen.contains(id)) {
            return invalid;
        }
        Point point{id,
                audio::FramePos(row.frame()),
                *kind,
                *source,
                QString::fromStdString(row.role())};
        if (!restored->validPoint(point) ||
                !positions.emplace(*kind, point.frame.value()).second) {
            return invalid;
        }
        seen.insert(id);
        restored->m_points.push_back(std::move(point));
    }
    std::sort(restored->m_points.begin(),
            restored->m_points.end(),
            [](const Point& a, const Point& b) {
                return a.frame == b.frame ? a.id < b.id : a.frame < b.frame;
            });
    for (const auto& row : record.dismissals()) {
        const auto id = QUuid::fromRfc4122(QByteArray::fromStdString(row.id()));
        const auto kind = decode(row.kind());
        const audio::FramePos start(row.first_frame()), end(row.end_frame());
        if (id.isNull() || seen.contains(id) || !kind || !start.isValid() || !end.isValid() ||
                start.value() < 0 || start >= end || end > restored->m_identity.end) {
            return invalid;
        }
        seen.insert(id);
        restored->m_dismissals.push_back({id, *kind, start, end});
    }
    restored->m_editRevision = record.edit_revision();
    return {Snapshot(std::move(restored)), DecodeError::None};
}

} // namespace mixxx
