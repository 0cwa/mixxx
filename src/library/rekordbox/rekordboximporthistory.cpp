#include "library/rekordbox/rekordboximporthistory.h"

#include <QCryptographicHash>
#include <QSqlQuery>
#include <QStringList>
#include <algorithm>
#include <cmath>

#include "library/dao/playlistdao.h"
#include "library/queryutil.h"
#include "library/rekordbox/rekordboximporter.h"
#include "track/beats.h"
#include "track/cue.h"
#include "track/track.h"

namespace mixxx {
namespace rekordbox {

namespace {

const QString kImportedTracksTable = QStringLiteral("rekordbox_imported_tracks");
const QString kImportedPlaylistsTable = QStringLiteral("rekordbox_imported_playlists");

/// Stored for data that was not imported completely, because the track already
/// had its own. Differs from all fingerprints.
const QString kNotImported = QStringLiteral("-");

QString hash(const QByteArray& data) {
    return QString::fromLatin1(
            QCryptographicHash::hash(data, QCryptographicHash::Sha1).toHex());
}

/// Only considers the kinds of cues that are imported.
QString cuesFingerprint(const ::Track& track) {
    // Saving a track may change the last digits
    const auto toString = [](audio::FramePos position) {
        return position.isValid()
                ? QString::number(std::llround(position.value() * 1000))
                : QString();
    };
    QStringList lines;
    const QList<CuePointer> cuePoints = track.getCuePoints();
    for (const CuePointer& pCue : cuePoints) {
        const auto type = pCue->getType();
        const int hotCue = pCue->getHotCue();
        if (hotCue == ::Cue::kNoHotCue && type != CueType::Memory) {
            continue;
        }
        const auto position = pCue->getStartAndEndPosition();
        lines.append(QStringList{
                QString::number(static_cast<int>(type)),
                QString::number(hotCue),
                toString(position.startPosition),
                // Hot cues can have an unused end position
                type == CueType::HotCue ? QString() : toString(position.endPosition),
                RgbColor::toQString(pCue->getColor()),
                pCue->getLabel(),
                pCue->isActiveLoop() ? QStringLiteral("active") : QString()}
                        .join(QChar('\t')));
    }
    lines.sort();
    return hash(lines.join(QChar('\n')).toUtf8());
}

QString beatsFingerprint(const ::Track& track) {
    const auto pBeats = track.getBeats();
    return pBeats ? hash(pBeats->toByteArray()) : QString();
}

QString tracksFingerprint(const QList<TrackId>& trackIds) {
    QStringList ids;
    ids.reserve(trackIds.size());
    for (const TrackId& trackId : trackIds) {
        ids.append(trackId.toString());
    }
    return hash(ids.join(QChar(',')).toLatin1());
}

/// Kinds of cues that rekordbox doesn't have are left alone.
void removeReplacedCues(::Track* pTrack, const Analysis& analysis) {
    const bool hasHotCues = std::any_of(analysis.cues.cbegin(),
            analysis.cues.cend(),
            [](const Cue& cue) { return cue.hotCueIndex.has_value(); });
    const bool hasMemoryCues = std::any_of(analysis.cues.cbegin(),
            analysis.cues.cend(),
            [](const Cue& cue) { return !cue.hotCueIndex; });
    const QList<CuePointer> cuePoints = pTrack->getCuePoints();
    for (const CuePointer& pCue : cuePoints) {
        if (pCue->getType() == CueType::Memory
                        ? hasMemoryCues
                        : hasHotCues && pCue->getHotCue() != ::Cue::kNoHotCue) {
            pTrack->removeCue(pCue);
        }
    }
}

/// Whether the track has exactly the cues that the import would add, for
/// example because it has been loaded from the rekordbox library before.
bool hasSameCues(const ::Track& track, const Analysis& analysis, double timingOffsetMillis) {
    const auto pExpected = ::Track::newTemporary();
    pExpected->setAudioProperties(track.getChannels(),
            track.getSampleRate(),
            audio::Bitrate(),
            Duration::fromSeconds(track.getDuration()));
    applyAnalysis(pExpected.get(), analysis, timingOffsetMillis);
    return cuesFingerprint(*pExpected) == cuesFingerprint(track);
}

} // anonymous namespace

ImportHistory::ImportHistory(const QSqlDatabase& database)
        : m_database(database) {
    for (const auto& statement : {
                 QStringLiteral("CREATE TABLE IF NOT EXISTS %1 ("
                                "track_id INTEGER PRIMARY KEY, "
                                "source TEXT, cues TEXT, beats TEXT)")
                         .arg(kImportedTracksTable),
                 QStringLiteral("CREATE TABLE IF NOT EXISTS %1 ("
                                "source TEXT PRIMARY KEY, "
                                "playlist_id INTEGER, name TEXT, tracks TEXT)")
                         .arg(kImportedPlaylistsTable)}) {
        QSqlQuery query(m_database);
        if (!query.exec(statement)) {
            LOG_FAILED_QUERY(query);
        }
    }
}

ImportHistory::Result ImportHistory::importTrack(
        ::Track* pTrack, Analysis analysis, double timingOffsetMillis) const {
    const QString source = hash(
            toJson(analysis) + QByteArray::number(timingOffsetMillis));
    QSqlQuery query(m_database);
    query.prepare(QStringLiteral("SELECT source, cues, beats FROM %1 WHERE track_id=:id")
                    .arg(kImportedTracksTable));
    query.bindValue(QStringLiteral(":id"), pTrack->getId().toVariant());
    if (!query.exec()) {
        LOG_FAILED_QUERY(query);
        return Result::KeptEdited;
    }

    auto result = Result::Imported;
    bool cuesImported = true;
    bool beatsImported = true;
    if (query.next()) {
        if (query.value(0).toString() == source) {
            return Result::Unchanged;
        }
        result = Result::Updated;
        cuesImported = query.value(1).toString() == cuesFingerprint(*pTrack);
        beatsImported = query.value(2).toString() == beatsFingerprint(*pTrack);
        if (cuesImported) {
            removeReplacedCues(pTrack, analysis);
        } else {
            analysis.cues.clear();
            result = Result::KeptEdited;
        }
        if (!beatsImported) {
            analysis.beatMillis.clear();
            analysis.tempoMarkers.clear();
        }
    } else if (!hasSameCues(*pTrack, analysis, timingOffsetMillis)) {
        const auto cueCount = analysis.cues.size();
        removeExistingData(&analysis, *pTrack);
        cuesImported = analysis.cues.size() == cueCount;
    }
    applyAnalysis(pTrack, analysis, timingOffsetMillis);

    query.prepare(QStringLiteral(
            "REPLACE INTO %1 (track_id, source, cues, beats) "
            "VALUES (:id, :source, :cues, :beats)")
                    .arg(kImportedTracksTable));
    query.bindValue(QStringLiteral(":id"), pTrack->getId().toVariant());
    query.bindValue(QStringLiteral(":source"), source);
    query.bindValue(QStringLiteral(":cues"),
            cuesImported ? cuesFingerprint(*pTrack) : kNotImported);
    query.bindValue(QStringLiteral(":beats"),
            beatsImported ? beatsFingerprint(*pTrack) : kNotImported);
    if (!query.exec()) {
        LOG_FAILED_QUERY(query);
    }
    return result;
}

ImportHistory::Result ImportHistory::importPlaylist(PlaylistDAO* pPlaylistDao,
        const QString& source,
        const QString& name,
        const QList<TrackId>& trackIds) const {
    QSqlQuery query(m_database);
    query.prepare(QStringLiteral("SELECT playlist_id, name, tracks FROM %1 WHERE source=:source")
                    .arg(kImportedPlaylistsTable));
    query.bindValue(QStringLiteral(":source"), source);
    if (!query.exec()) {
        LOG_FAILED_QUERY(query);
        return Result::KeptEdited;
    }

    auto result = Result::Imported;
    int playlistId = kInvalidPlaylistId;
    QString mixxxName = name;
    if (query.next()) {
        const int lastId = query.value(0).toInt();
        const auto currentIds = pPlaylistDao->getTrackIdsInPlaylistOrder(lastId);
        const bool isSameContent = tracksFingerprint(currentIds) == query.value(2).toString();
        const QString currentName = pPlaylistDao->getPlaylistName(lastId);
        // The id of a deleted playlist may be used by another one now
        if (pPlaylistDao->playlistExists(lastId) &&
                pPlaylistDao->getHiddenType(lastId) == PlaylistDAO::PLHT_NOT_HIDDEN &&
                (isSameContent || currentName == query.value(1).toString())) {
            if (currentIds == trackIds) {
                return Result::Unchanged;
            }
            if (!isSameContent || pPlaylistDao->isPlaylistLocked(lastId)) {
                return Result::KeptEdited;
            }
            result = Result::Updated;
            playlistId = lastId;
            mixxxName = currentName;
            QList<int> positions;
            for (int position = 1; position <= currentIds.size(); ++position) {
                positions.append(position);
            }
            pPlaylistDao->removeTracksFromPlaylist(playlistId, positions);
        }
    }
    if (playlistId == kInvalidPlaylistId) {
        if (trackIds.isEmpty()) {
            return Result::Unchanged;
        }
        playlistId = pPlaylistDao->createUniquePlaylist(&mixxxName);
        if (playlistId == kInvalidPlaylistId) {
            return Result::KeptEdited;
        }
    }
    pPlaylistDao->appendTracksToPlaylist(trackIds, playlistId);

    query.prepare(QStringLiteral(
            "REPLACE INTO %1 (source, playlist_id, name, tracks) "
            "VALUES (:source, :id, :name, :tracks)")
                    .arg(kImportedPlaylistsTable));
    query.bindValue(QStringLiteral(":source"), source);
    query.bindValue(QStringLiteral(":id"), playlistId);
    query.bindValue(QStringLiteral(":name"), mixxxName);
    query.bindValue(QStringLiteral(":tracks"),
            tracksFingerprint(pPlaylistDao->getTrackIdsInPlaylistOrder(playlistId)));
    if (!query.exec()) {
        LOG_FAILED_QUERY(query);
    }
    return result;
}

} // namespace rekordbox
} // namespace mixxx
