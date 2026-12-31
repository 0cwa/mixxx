#include "library/dao/trackstructuredao.h"

#include <QSqlError>
#include <QSqlQuery>
#include <limits>
#include <utility>

namespace mixxx {
namespace {

constexpr int kFormatVersion = 1;

} // namespace

TrackStructureDao::TrackStructureDao(QSqlDatabase database)
        : m_database(std::move(database)) {
}

TrackStructureDao::ReadResult TrackStructureDao::load(TrackId track) const {
    QSqlQuery query(m_database);
    if (!query.prepare("SELECT format_version, revision, payload FROM "
                       "track_structure WHERE track_id = ?")) {
        return {ReadStatus::SqlError, track};
    }
    query.addBindValue(track.toVariant());
    if (!query.exec()) {
        return {ReadStatus::SqlError, track};
    }
    if (!query.next()) {
        return {query.lastError().isValid() ? ReadStatus::SqlError : ReadStatus::Missing, track};
    }
    if (query.value(0).toInt() != kFormatVersion) {
        return {ReadStatus::Unsupported, track};
    }

    auto payload = query.value(2).toByteArray();
    const auto decoded = MusicalTimeline::deserialize(payload);
    if (decoded.error == MusicalTimeline::DecodeError::UnsupportedVersion) {
        return {ReadStatus::Unsupported, track};
    }
    const auto revision = query.value(1).toLongLong();
    if (!decoded.snapshot || decoded.snapshot->identity().track != track ||
            revision < 0 || decoded.snapshot->editRevision() != static_cast<uint64_t>(revision)) {
        return {ReadStatus::Invalid, track};
    }
    ReadResult result(ReadStatus::Found, track);
    result.m_snapshot = decoded.snapshot;
    result.m_payload = std::move(payload);
    return result;
}

TrackStructureDao::WriteStatus TrackStructureDao::save(
        const ReadResult& before, const MusicalTimeline& after) const {
    const auto& identity = after.identity();
    const auto revision = after.editRevision();
    constexpr auto kMaxRevision = static_cast<uint64_t>(std::numeric_limits<qint64>::max());
    if (identity.track != before.m_track || revision > kMaxRevision) {
        return WriteStatus::Invalid;
    }
    if (before.status() != ReadStatus::Found && before.status() != ReadStatus::Missing) {
        return WriteStatus::Conflict;
    }
    if (before.snapshot() &&
            (before.snapshot()->identity().audioFingerprint != identity.audioFingerprint ||
                    before.snapshot()->identity().rate != identity.rate ||
                    before.snapshot()->identity().end != identity.end ||
                    before.snapshot()->editRevision() >= revision)) {
        return WriteStatus::Conflict;
    }

    QSqlQuery query(m_database);
    if (before.snapshot()) {
        if (!query.prepare(
                    "UPDATE track_structure SET revision = :revision, payload = :payload "
                    "WHERE track_id = :track AND format_version = :version "
                    "AND payload = :before AND revision = :beforeRevision "
                    "AND EXISTS (SELECT 1 FROM library WHERE id = :track)")) {
            return WriteStatus::SqlError;
        }
        query.bindValue(":before", before.m_payload);
        query.bindValue(":beforeRevision", static_cast<qint64>(before.snapshot()->editRevision()));
    } else {
        if (!query.prepare(
                    "INSERT INTO track_structure (track_id, format_version, revision, payload) "
                    "SELECT :track, :version, :revision, :payload FROM library WHERE id = :track "
                    "ON CONFLICT(track_id) DO NOTHING")) {
            return WriteStatus::SqlError;
        }
    }
    const auto payload = after.serialize();
    if (payload.isEmpty()) {
        return WriteStatus::Invalid;
    }
    query.bindValue(":track", identity.track.toVariant());
    query.bindValue(":version", kFormatVersion);
    query.bindValue(":revision", static_cast<qint64>(revision));
    query.bindValue(":payload", payload);
    if (!query.exec()) {
        return WriteStatus::SqlError;
    }
    return query.numRowsAffected() == 1 ? WriteStatus::Written : WriteStatus::Conflict;
}

} // namespace mixxx
