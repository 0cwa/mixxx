#include "library/dao/cuedao.h"

#include <QSet>
#include <QSqlError>
#include <QThread>
#include <QVariant>
#include <QtDebug>
#include <algorithm>

#include "engine/engine.h"
#include "library/queryutil.h"
#include "util/assert.h"
#include "util/color/predefinedcolorpalettes.h"
#include "util/color/rgbcolor.h"
#include "util/db/fwdsqlquery.h"
#include "util/logger.h"

namespace {

const mixxx::Logger kLogger = mixxx::Logger("CueDAO");

/// Wrap a `QString` label in a `QVariant`. The label column is not nullable,
/// so this function also makes sure that the label an empty string, not null.
inline const QVariant labelToQVariant(const QString& label) {
    if (label.isNull()) {
        return QLatin1String(""); // null -> empty
    } else {
        return label;
    }
}

/// Empty labels are read as null strings
inline QString labelFromQVariant(const QVariant& value) {
    const auto label = value.toString();
    if (label.isEmpty()) {
        return QString(); // empty -> null
    } else {
        return label;
    }
}

CuePointer cueFromRow(const QSqlRecord& row) {
    const auto id = DbId(row.value(row.indexOf("id")));
    TrackId trackId(row.value(row.indexOf("track_id")));
    auto type = static_cast<mixxx::CueType>(row.value(row.indexOf("type")).toInt());
    const auto position =
            mixxx::audio::FramePos::fromEngineSamplePosMaybeInvalid(
                    row.value(row.indexOf("position")).toDouble());
    double lengthFrames = row.value(row.indexOf("length")).toDouble() /
            mixxx::kEngineChannelOutputCount;
    int hotcue = row.value(row.indexOf("hotcue")).toInt();
    QString label = labelFromQVariant(row.value(row.indexOf("label")));
    mixxx::RgbColor::optional_t color = mixxx::RgbColor::fromQVariant(row.value(row.indexOf("color")));
    VERIFY_OR_DEBUG_ASSERT(color) {
        return CuePointer();
    }
    if (type == mixxx::CueType::Loop && lengthFrames == 0.0) {
        // These entries are likely added via issue #11283
        qWarning() << "Discard loop cue" << hotcue << "found in database with length of 0";
        return CuePointer();
    }
    if (type == mixxx::CueType::HotCue &&
            position == mixxx::audio::FramePos(0) &&
            *color == mixxx::RgbColor(0)) {
        // These entries are likely added via issue #11283
        qWarning() << "Discard black hot cue" << hotcue << "found in database at position 0";
        return CuePointer();
    }
    if (type == mixxx::CueType::Memory && *color == mixxx::RgbColor(0)) {
        // Earlier builds stored black if rekordbox had no color
        color = mixxx::PredefinedColorPalettes::kDefaultMemoryCueColor;
    }
    CuePointer pCue(new Cue(id,
            type,
            position,
            lengthFrames,
            hotcue,
            label,
            *color,
            row.value(row.indexOf("active_loop")).toBool()));
    return pCue;
}

bool isEqualMemoryCue(const Cue& lhs, const Cue& rhs) {
    return lhs.getType() == mixxx::CueType::Memory &&
            rhs.getType() == mixxx::CueType::Memory &&
            lhs.getPosition() == rhs.getPosition() &&
            lhs.getLengthFrames() == rhs.getLengthFrames() &&
            lhs.getLabel() == rhs.getLabel() &&
            lhs.getColor() == rhs.getColor() &&
            lhs.isActiveLoop() == rhs.isActiveLoop();
}

} // namespace

QList<CuePointer> CueDAO::getCuesForTrack(TrackId trackId) const {
    //qDebug() << "CueDAO::getCuesForTrack" << QThread::currentThread() << m_database.connectionName();
    QList<CuePointer> cues;

    FwdSqlQuery query(
            m_database,
            QStringLiteral("SELECT * FROM " CUE_TABLE " WHERE track_id=:id"));
    DEBUG_ASSERT(
            query.isPrepared() &&
            !query.hasError());
    query.bindValue(":id", trackId);
    if (!query.execPrepared()) {
        kLogger.warning()
                << "Failed to load cues of track"
                << trackId;
        DEBUG_ASSERT(!"failed query");
        return cues;
    }
    QMap<int, CuePointer> hotCuesByNumber;
    while (query.next()) {
        CuePointer pCue = cueFromRow(query.record());
        if (!pCue) {
            continue;
        }
        int hotCueNumber = pCue->getHotCue();
        if (hotCueNumber != Cue::kNoHotCue) {
            const auto pDuplicateCue = hotCuesByNumber.take(hotCueNumber);
            if (pDuplicateCue) {
                kLogger.warning()
                        << "Dropping hot cue"
                        << pDuplicateCue->getId()
                        << "with duplicate number"
                        << hotCueNumber;
                cues.removeOne(pDuplicateCue);
            }
            hotCuesByNumber.insert(hotCueNumber, pCue);
        }
        // Earlier builds added all memory cues again with every import. The
        // dropped ones are deleted when the track is saved.
        if (std::any_of(cues.cbegin(), cues.cend(), [&](const CuePointer& pOther) {
                return isEqualMemoryCue(*pCue, *pOther);
            })) {
            kLogger.debug() << "Dropping repeated memory cue" << pCue->getId();
            continue;
        }
        cues.push_back(pCue);
    }
    return cues;
}

bool CueDAO::deleteCuesForTrack(TrackId trackId) const {
    qDebug() << "CueDAO::deleteCuesForTrack" << QThread::currentThread() << m_database.connectionName();
    QSqlQuery query(m_database);
    query.prepare(QStringLiteral("DELETE FROM " CUE_TABLE " WHERE track_id=:track_id"));
    query.bindValue(":track_id", trackId.toVariant());
    if (query.exec()) {
        return true;
    } else {
        LOG_FAILED_QUERY(query);
    }
    return false;
}

bool CueDAO::deleteCuesForTracks(const QList<TrackId>& trackIds) const {
    qDebug() << "CueDAO::deleteCuesForTracks" << QThread::currentThread() << m_database.connectionName();

    QStringList idList;
    for (const auto& trackId: trackIds) {
        idList << trackId.toString();
    }

    QSqlQuery query(m_database);
    query.prepare(QStringLiteral("DELETE FROM " CUE_TABLE " WHERE track_id in (%1)")
                  .arg(idList.join(",")));
    if (query.exec()) {
        return true;
    } else {
        LOG_FAILED_QUERY(query);
    }
    return false;
}

void CueDAO::PendingSaves::acknowledgeCommit() {
    for (const auto& write : std::as_const(m_writes)) {
        if (auto cue = write.cue.lock()) {
            const QMutexLocker lock(&cue->m_mutex);
            cue->m_dbId = write.id;
            if (cue->m_editRevision == write.revision) {
                cue->m_bDirty = false;
            }
        }
    }
    m_writes.clear();
}

DbId CueDAO::saveCue(TrackId trackId,
        const CuePointer& cue,
        PendingSaves* pending) const {
    QSqlQuery query(m_database);
    const auto previous = cue->getId();
    if (previous.isValid()) {
        query.prepare(
                QStringLiteral("UPDATE " CUE_TABLE " SET "
                               "type=:type,position=:position,length=:length,"
                               "hotcue=:hotcue,label=:label,color=:color,"
                               "active_loop=:active_loop "
                               "WHERE id=:id AND track_id=:track_id"));
        query.bindValue(":id", previous.toVariant());
    } else {
        query.prepare(QStringLiteral(
                "INSERT INTO " CUE_TABLE
                " (track_id, type, position, length, hotcue, label, color, active_loop) "
                "VALUES (:track_id, :type, :position, :length, :hotcue, "
                ":label, :color, :active_loop)"));
    }
    query.bindValue(":track_id", trackId.toVariant());
    quint64 revision;
    {
        const QMutexLocker lock(&cue->m_mutex);
        if (cue->m_dbId != previous) {
            return {};
        }
        revision = cue->m_editRevision;
        query.bindValue(":type", static_cast<int>(cue->m_type));
        query.bindValue(":position", cue->m_startPosition.toEngineSamplePosMaybeInvalid());
        query.bindValue(":length",
                cue->lengthFramesWhileLocked() *
                        mixxx::kEngineChannelOutputCount);
        query.bindValue(":hotcue", cue->m_iHotCue);
        query.bindValue(":label", labelToQVariant(cue->m_label));
        query.bindValue(":color", mixxx::RgbColor::toQVariant(cue->m_color));
        query.bindValue(":active_loop", cue->m_bActiveLoop);
    }
    if (!query.exec() || query.numRowsAffected() != 1) {
        LOG_FAILED_QUERY(query);
        return {};
    }
    const auto id = previous.isValid() ? previous : DbId(query.lastInsertId());
    if (id.isValid()) {
        pending->m_writes.append({cue, id, revision});
    }
    return id;
}

bool CueDAO::saveTrackCues(TrackId trackId,
        const QList<CuePointer>& cueList,
        PendingSaves* pending) const {
    DEBUG_ASSERT(trackId.isValid());
    QSet<DbId> expected;
    QStringList cueIds;
    cueIds.reserve(cueList.size());
    for (const auto& pCue : cueList) {
        const auto id = pCue->isDirty() ? saveCue(trackId, pCue, pending) : pCue->getId();
        if (!id.isValid() || expected.contains(id)) {
            return false;
        }
        expected.insert(id);
        cueIds.append(id.toString());
    }

    QSqlQuery query(m_database);
    query.prepare(QStringLiteral("DELETE FROM " CUE_TABLE
                                 " WHERE track_id=:track_id AND id NOT IN (%1)")
                    .arg(cueIds.join(QChar(','))));
    query.bindValue(":track_id", trackId.toVariant());
    if (!query.exec()) {
        LOG_FAILED_QUERY(query);
        return false;
    }
    query.prepare(QStringLiteral("SELECT id FROM " CUE_TABLE " WHERE track_id=:track_id"));
    query.bindValue(":track_id", trackId.toVariant());
    if (!query.exec()) {
        LOG_FAILED_QUERY(query);
        return false;
    }
    while (query.next()) {
        if (!expected.remove(DbId(query.value(0)))) {
            return false;
        }
    }
    return !query.lastError().isValid() && expected.isEmpty();
}
