#include "library/rekordbox/rekordboximporter.h"

#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QSqlQuery>
#include <QtDebug>
#include <algorithm>
#include <cmath>

#include "library/queryutil.h"
#include "library/rekordbox/rekordboxconstants.h"
#include "library/treeitem.h"
#include "track/beats.h"
#include "track/cue.h"
#include "track/keyutils.h"
#include "track/track.h"
#include "util/color/predefinedcolorpalettes.h"

namespace mixxx {
namespace rekordbox {

namespace {

const QString kPlaylistPathDelimiter = QStringLiteral("-->");

bool execQuery(const QSqlDatabase& database, const QString& statement) {
    QSqlQuery query(database);
    if (!query.exec(statement)) {
        LOG_FAILED_QUERY(query);
        return false;
    }
    return true;
}

/// Inserts playlists and maps the track ids of rekordbox to our own.
class PlaylistWriter {
  public:
    PlaylistWriter(const QSqlDatabase& database,
            QString playlistMarker)
            : m_playlistMarker(std::move(playlistMarker)),
              m_insertPlaylist(database),
              m_insertTrack(database) {
        m_insertPlaylist.prepare(QStringLiteral("INSERT INTO %1 (name) VALUES (:name)")
                        .arg(kPlaylistsTable));
        m_insertTrack.prepare(QStringLiteral(
                "INSERT INTO %1 (playlist_id, track_id, position) "
                "VALUES (:playlist_id, :track_id, :position)")
                        .arg(kPlaylistTracksTable));
    }

    void addTrackId(qint64 rekordboxId, const QVariant& rowId) {
        m_rowIds.insert(rekordboxId, rowId);
    }

    bool insertPlaylist(const QString& path, const std::vector<qint64>& trackIds) {
        m_insertPlaylist.bindValue(QStringLiteral(":name"), path);
        if (!m_insertPlaylist.exec()) {
            LOG_FAILED_QUERY(m_insertPlaylist) << "path:" << path;
            return false;
        }
        m_paths.insert(path);
        m_insertTrack.bindValue(QStringLiteral(":playlist_id"), m_insertPlaylist.lastInsertId());
        int position = 0;
        for (const qint64 trackId : trackIds) {
            const auto it = m_rowIds.constFind(trackId);
            if (it == m_rowIds.constEnd()) {
                qWarning() << "Rekordbox playlist" << path
                           << "refers to unknown track" << trackId;
                continue;
            }
            m_insertTrack.bindValue(QStringLiteral(":track_id"), it.value());
            m_insertTrack.bindValue(QStringLiteral(":position"), ++position);
            if (!m_insertTrack.exec()) {
                LOG_FAILED_QUERY(m_insertTrack) << "path:" << path;
                return false;
            }
        }
        return true;
    }

    bool insertChildren(const QMultiHash<qint64, const Playlist*>& playlistsByParent,
            qint64 parentId,
            const QString& parentPath,
            TreeItem* pParentItem) {
        auto children = playlistsByParent.values(parentId);
        std::sort(children.begin(), children.end(), [](const auto* pLhs, const auto* pRhs) {
            return std::tie(pLhs->sortOrder, pLhs->id) < std::tie(pRhs->sortOrder, pRhs->id);
        });
        for (const Playlist* pPlaylist : std::as_const(children)) {
            // Protects against folders that contain each other
            if (m_visitedPlaylists.contains(pPlaylist->id)) {
                continue;
            }
            m_visitedPlaylists.insert(pPlaylist->id);

            QString path = parentPath + kPlaylistPathDelimiter + pPlaylist->name;
            if (m_paths.contains(path)) {
                // Rekordbox allows siblings with the same name
                path += QStringLiteral(" #%1").arg(pPlaylist->id);
            }
            if (!insertPlaylist(path, pPlaylist->trackIds)) {
                return false;
            }
            TreeItem* pItem = pParentItem->appendChild(pPlaylist->name,
                    QVariant(QStringList{path, m_playlistMarker}));
            if (pPlaylist->isFolder &&
                    !insertChildren(playlistsByParent, pPlaylist->id, path, pItem)) {
                return false;
            }
        }
        return true;
    }

  private:
    const QString m_playlistMarker;
    QSqlQuery m_insertPlaylist;
    QSqlQuery m_insertTrack;
    QHash<qint64, QVariant> m_rowIds;
    QSet<QString> m_paths;
    QSet<qint64> m_visitedPlaylists;
};

Analysis fromJson(const QByteArray& json) {
    const auto object = QJsonDocument::fromJson(json).object();
    Analysis analysis;
    const auto beats = object.value(QLatin1String("beats")).toArray();
    for (const auto& millis : beats) {
        analysis.beatMillis.push_back(millis.toDouble());
    }
    const auto tempoMarkers = object.value(QLatin1String("tempo")).toArray();
    for (const auto& marker : tempoMarkers) {
        const auto values = marker.toArray();
        analysis.tempoMarkers.push_back({values.at(0).toDouble(), values.at(1).toDouble()});
    }
    const auto cues = object.value(QLatin1String("cues")).toArray();
    for (const auto& value : cues) {
        const auto cueObject = value.toObject();
        Cue cue;
        cue.startMillis = cueObject.value(QLatin1String("start")).toDouble();
        cue.label = cueObject.value(QLatin1String("label")).toString();
        if (cueObject.contains(QLatin1String("hotcue"))) {
            cue.hotCueIndex = cueObject.value(QLatin1String("hotcue")).toInt();
        }
        if (cueObject.contains(QLatin1String("end"))) {
            cue.endMillis = cueObject.value(QLatin1String("end")).toDouble();
            cue.isActiveLoop = cueObject.value(QLatin1String("active")).toBool();
        }
        cue.color = RgbColor::fromQString(cueObject.value(QLatin1String("color")).toString());
        analysis.cues.push_back(std::move(cue));
    }
    return analysis;
}

/// Calculates the position of each beat until the end of the track.
std::vector<double> expandBeats(
        const std::vector<TempoMarker>& tempoMarkers, double durationMillis) {
    std::vector<double> beats;
    for (std::size_t i = 0; i < tempoMarkers.size(); ++i) {
        const TempoMarker& marker = tempoMarkers[i];
        const double beatLength = 60000 / marker.bpm;
        const bool isLast = i + 1 == tempoMarkers.size();
        // The next marker replaces a beat close to it
        const double end = isLast
                ? durationMillis
                : std::min(durationMillis, tempoMarkers[i + 1].startMillis - beatLength / 2);
        for (int beat = 0;; ++beat) {
            const double position = marker.startMillis + beat * beatLength;
            if (position >= end) {
                break;
            }
            beats.push_back(position);
        }
    }
    return beats;
}

void setHotCue(::Track* pTrack,
        int index,
        audio::FramePos startPosition,
        audio::FramePos endPosition,
        const Cue& cue) {
    const auto type = endPosition.isValid() ? CueType::Loop : CueType::HotCue;
    CuePointer pCue;
    const QList<CuePointer> cuePoints = pTrack->getCuePoints();
    for (const CuePointer& pExisting : cuePoints) {
        if (pExisting->getHotCue() == index) {
            pCue = pExisting;
            break;
        }
    }
    if (!pCue) {
        pCue = pTrack->createAndAddCue(type, index, startPosition, endPosition);
    } else if (type == CueType::HotCue) {
        // A hot cue must not have an end and a loop must have one, so the
        // order of these calls matters.
        pCue->setType(type);
        pCue->setStartAndEndPosition(startPosition, endPosition);
    } else {
        pCue->setStartAndEndPosition(startPosition, endPosition);
        pCue->setType(type);
    }
    pCue->setLabel(cue.label);
    pCue->setActiveLoop(cue.isActiveLoop);
    if (cue.color) {
        pCue->setColor(*cue.color);
    }
}

void setMemoryCue(::Track* pTrack,
        audio::FramePos startPosition,
        audio::FramePos endPosition,
        const Cue& cue) {
    // Positions are stored in milliseconds
    const double tolerance = pTrack->getSampleRate() / 1000.0;
    const auto isSame = [&](audio::FramePos lhs, audio::FramePos rhs) {
        return lhs.isValid() == rhs.isValid() &&
                (!lhs.isValid() || std::abs(lhs - rhs) < tolerance);
    };
    CuePointer pCue;
    const QList<CuePointer> cuePoints = pTrack->getCuePoints();
    for (const CuePointer& pExisting : cuePoints) {
        if (pExisting->getType() == CueType::Memory &&
                isSame(pExisting->getPosition(), startPosition) &&
                isSame(pExisting->getEndPosition(), endPosition)) {
            pCue = pExisting;
            break;
        }
    }
    if (!pCue) {
        pCue = pTrack->createAndAddCue(CueType::Memory,
                ::Cue::kNoHotCue,
                startPosition,
                endPosition,
                PredefinedColorPalettes::kDefaultMemoryCueColor);
    }
    pCue->setLabel(cue.label);
    pCue->setActiveLoop(cue.isActiveLoop);
    if (cue.color) {
        pCue->setColor(*cue.color);
    }
}

} // anonymous namespace

QByteArray toJson(const Analysis& analysis) {
    QJsonArray beats;
    for (const double millis : analysis.beatMillis) {
        beats.append(millis);
    }
    QJsonArray tempoMarkers;
    for (const TempoMarker& marker : analysis.tempoMarkers) {
        tempoMarkers.append(QJsonArray{marker.startMillis, marker.bpm});
    }
    QJsonArray cues;
    for (const Cue& cue : analysis.cues) {
        QJsonObject object{
                {QStringLiteral("start"), cue.startMillis},
                {QStringLiteral("label"), cue.label}};
        if (cue.hotCueIndex) {
            object.insert(QStringLiteral("hotcue"), *cue.hotCueIndex);
        }
        if (cue.endMillis) {
            object.insert(QStringLiteral("end"), *cue.endMillis);
            object.insert(QStringLiteral("active"), cue.isActiveLoop);
        }
        if (cue.color) {
            object.insert(QStringLiteral("color"), RgbColor::toQString(cue.color));
        }
        cues.append(object);
    }
    return QJsonDocument(QJsonObject{
                                 {QStringLiteral("beats"), beats},
                                 {QStringLiteral("tempo"), tempoMarkers},
                                 {QStringLiteral("cues"), cues}})
            .toJson(QJsonDocument::Compact);
}

void dropTables(const QSqlDatabase& database) {
    for (const auto& table : {kPlaylistTracksTable, kPlaylistsTable, kLibraryTable}) {
        execQuery(database, QStringLiteral("DROP TABLE IF EXISTS ") + table);
    }
}

bool recreateTables(const QSqlDatabase& database) {
    dropTables(database);
    return execQuery(database,
                   QStringLiteral(
                           "CREATE TABLE %1 ("
                           "    id INTEGER PRIMARY KEY AUTOINCREMENT,"
                           "    rb_id INTEGER,"
                           "    artist TEXT,"
                           "    title TEXT,"
                           "    album TEXT,"
                           "    year INTEGER,"
                           "    genre TEXT,"
                           "    tracknumber TEXT,"
                           "    location TEXT,"
                           "    comment TEXT,"
                           "    duration INTEGER,"
                           "    bitrate TEXT,"
                           "    bpm FLOAT,"
                           "    key TEXT,"
                           "    key_id INTEGER,"
                           "    rating INTEGER,"
                           "    analyze_path TEXT,"
                           "    analysis TEXT,"
                           "    device TEXT,"
                           "    color INTEGER"
                           ")")
                           .arg(kLibraryTable)) &&
            execQuery(database,
                    QStringLiteral("CREATE TABLE %1 ("
                                   "    id INTEGER PRIMARY KEY,"
                                   "    name TEXT UNIQUE"
                                   ")")
                            .arg(kPlaylistsTable)) &&
            execQuery(database,
                    QStringLiteral("CREATE TABLE %1 ("
                                   "    id INTEGER PRIMARY KEY AUTOINCREMENT,"
                                   "    playlist_id INTEGER REFERENCES %2(id),"
                                   "    track_id INTEGER REFERENCES %3(id),"
                                   "    position INTEGER"
                                   ")")
                            .arg(kPlaylistTracksTable, kPlaylistsTable, kLibraryTable));
}

bool importLibrary(const QSqlDatabase& database,
        const Library& library,
        const QString& rootPath,
        const QString& playlistMarker,
        TreeItem* pRootItem) {
    QSqlQuery query(database);
    query.prepare(QStringLiteral(
            "INSERT INTO %1 "
            "(rb_id,artist,title,album,year,genre,comment,tracknumber,bpm,bitrate,"
            "duration,location,rating,key,key_id,analyze_path,analysis,device,color) VALUES "
            "(:rb_id,:artist,:title,:album,:year,:genre,:comment,:tracknumber,:bpm,"
            ":bitrate,:duration,:location,:rating,:key,:key_id,:analyze_path,:analysis,"
            ":device,:color)")
                    .arg(kLibraryTable));

    PlaylistWriter playlists(database, playlistMarker);
    std::vector<qint64> allTrackIds;
    allTrackIds.reserve(library.tracks.size());
    for (const Track& track : library.tracks) {
        query.bindValue(QStringLiteral(":rb_id"), track.id);
        query.bindValue(QStringLiteral(":artist"), track.artist);
        query.bindValue(QStringLiteral(":title"), track.title);
        query.bindValue(QStringLiteral(":album"), track.album);
        query.bindValue(QStringLiteral(":genre"), track.genre);
        query.bindValue(QStringLiteral(":year"), QString::number(track.year));
        query.bindValue(QStringLiteral(":duration"), track.durationSeconds);
        query.bindValue(QStringLiteral(":location"), track.location);
        query.bindValue(QStringLiteral(":rating"), track.rating);
        query.bindValue(QStringLiteral(":comment"), track.comment);
        query.bindValue(QStringLiteral(":tracknumber"), QString::number(track.trackNumber));
        query.bindValue(QStringLiteral(":key"), track.key);
        // Store the semantic key alongside its Rekordbox spelling: it is what the
        // Key column is sorted by, and it lets the column be rendered in the
        // notation the user picked. Invalid keys fall back to the text above.
        query.bindValue(QStringLiteral(":key_id"),
                static_cast<int>(KeyUtils::guessKeyFromText(track.key)));
        query.bindValue(QStringLiteral(":bpm"), track.bpm);
        query.bindValue(QStringLiteral(":bitrate"), track.bitrate);
        query.bindValue(QStringLiteral(":analyze_path"), track.analyzePath);
        query.bindValue(QStringLiteral(":analysis"),
                track.analysis ? QVariant(QString::fromUtf8(toJson(*track.analysis)))
                               : QVariant());
        query.bindValue(QStringLiteral(":device"), rootPath);
        query.bindValue(QStringLiteral(":color"), RgbColor::toQVariant(track.color));
        if (!query.exec()) {
            LOG_FAILED_QUERY(query) << "location:" << track.location;
            continue;
        }
        playlists.addTrackId(track.id, query.lastInsertId());
        allTrackIds.push_back(track.id);
    }

    if (!playlists.insertPlaylist(rootPath, allTrackIds)) {
        return false;
    }

    QSet<qint64> folderIds;
    for (const Playlist& playlist : library.playlists) {
        if (playlist.isFolder) {
            folderIds.insert(playlist.id);
        }
    }
    QMultiHash<qint64, const Playlist*> playlistsByParent;
    for (const Playlist& playlist : library.playlists) {
        // Show orphans on the top level instead of hiding them
        playlistsByParent.insert(
                folderIds.contains(playlist.parentId) ? playlist.parentId : 0,
                &playlist);
    }
    return playlists.insertChildren(playlistsByParent, 0, rootPath, pRootItem);
}

void clearLibrary(const QSqlDatabase& database, const QString& rootPath) {
    // The names of all playlists start with the path of the root
    const QString prefix = rootPath + kPlaylistPathDelimiter;
    const QString playlistCondition = QStringLiteral(
            "(name=:root OR substr(name,1,%1)=:prefix)")
                                              .arg(prefix.size());
    QSqlQuery query(database);
    query.prepare(QStringLiteral(
            "DELETE FROM %1 WHERE playlist_id IN (SELECT id FROM %2 WHERE %3)")
                    .arg(kPlaylistTracksTable, kPlaylistsTable, playlistCondition));
    query.bindValue(QStringLiteral(":root"), rootPath);
    query.bindValue(QStringLiteral(":prefix"), prefix);
    if (!query.exec()) {
        LOG_FAILED_QUERY(query);
    }
    query.prepare(QStringLiteral("DELETE FROM %1 WHERE %2")
                    .arg(kPlaylistsTable, playlistCondition));
    query.bindValue(QStringLiteral(":root"), rootPath);
    query.bindValue(QStringLiteral(":prefix"), prefix);
    if (!query.exec()) {
        LOG_FAILED_QUERY(query);
    }
    query.prepare(QStringLiteral("DELETE FROM %1 WHERE device=:root").arg(kLibraryTable));
    query.bindValue(QStringLiteral(":root"), rootPath);
    if (!query.exec()) {
        LOG_FAILED_QUERY(query);
    }
}

ImportedTrack loadImportedTrack(const QSqlDatabase& database, const QVariant& rowId) {
    ImportedTrack track;
    QSqlQuery query(database);
    query.prepare(QStringLiteral("SELECT device, analysis FROM %1 WHERE id=:id")
                    .arg(kLibraryTable));
    query.bindValue(QStringLiteral(":id"), rowId);
    if (!query.exec()) {
        LOG_FAILED_QUERY(query);
        return track;
    }
    if (query.next()) {
        track.rootPath = query.value(0).toString();
        if (!query.value(1).isNull()) {
            track.analysis = fromJson(query.value(1).toString().toUtf8());
        }
    }
    return track;
}

bool isMainCueAtDefault(const ::Track& track) {
    const auto position = track.getMainCuePosition();
    if (!position.isValid()) {
        return true;
    }
    const CuePointer pSound = track.findCueByType(CueType::N60dBSound);
    return position ==
            (pSound && pSound->getPosition().isValid()
                            ? pSound->getPosition()
                            : audio::kStartFramePos);
}

void removeExistingData(Analysis* pAnalysis, const ::Track& track) {
    const auto pBeats = track.getBeats();
    // The beats that are derived from the BPM alone don't have a version
    if (pBeats && !pBeats->getSubVersion().isEmpty()) {
        pAnalysis->beatMillis.clear();
        pAnalysis->tempoMarkers.clear();
    }
    const QList<CuePointer> cuePoints = track.getCuePoints();
    const auto hasCue = [&](const auto& predicate) {
        return std::any_of(cuePoints.cbegin(), cuePoints.cend(), predicate);
    };
    const bool hasHotCues = hasCue([](const CuePointer& pCue) {
        return pCue->getHotCue() != ::Cue::kNoHotCue;
    });
    const bool hasMemoryCues = hasCue([](const CuePointer& pCue) {
        return pCue->getType() == CueType::Memory;
    });
    std::erase_if(pAnalysis->cues, [&](const Cue& cue) {
        return cue.hotCueIndex ? hasHotCues : hasMemoryCues;
    });
}

void applyAnalysis(::Track* pTrack, const Analysis& analysis, double timingOffsetMillis) {
    const auto sampleRate = pTrack->getSampleRate();
    if (!sampleRate.isValid()) {
        return;
    }
    const auto toFramePos = [&](double millis) {
        // Ensure no offset times are less than 1
        return audio::FramePos(
                sampleRate / 1000.0 * std::max(1.0, millis - timingOffsetMillis));
    };

    const auto& tempoMarkers = analysis.tempoMarkers;
    if (tempoMarkers.size() == 1) {
        pTrack->trySetBeats(Beats::fromConstTempo(sampleRate,
                toFramePos(tempoMarkers.front().startMillis).toNearestFrameBoundary(),
                Bpm(tempoMarkers.front().bpm),
                rekordboxconstants::beatsSubversion));
    }

    QVector<audio::FramePos> beats;
    const auto beatMillis = tempoMarkers.size() > 1
            ? expandBeats(tempoMarkers, pTrack->getDuration() * 1000)
            : analysis.beatMillis;
    beats.reserve(static_cast<int>(beatMillis.size()));
    for (const double millis : beatMillis) {
        const auto position = toFramePos(millis);
        // Several beats may end up at the start of the track
        if (beats.isEmpty() || position > beats.last()) {
            beats.append(position);
        }
    }
    if (beats.size() >= 2) {
        const auto pBeats = Beats::fromBeatPositions(
                sampleRate, beats, rekordboxconstants::beatsSubversion);
        if (pBeats) {
            pTrack->trySetBeats(pBeats);
        }
    }

    auto firstMemoryCue = audio::kInvalidFramePos;
    for (const Cue& cue : analysis.cues) {
        const auto startPosition = toFramePos(cue.startMillis);
        const auto endPosition = cue.endMillis
                ? toFramePos(*cue.endMillis)
                : audio::kInvalidFramePos;
        if (endPosition.isValid() && endPosition <= startPosition) {
            continue;
        }
        if (cue.hotCueIndex) {
            setHotCue(pTrack, *cue.hotCueIndex, startPosition, endPosition, cue);
            continue;
        }
        setMemoryCue(pTrack, startPosition, endPosition, cue);
        if (!endPosition.isValid() &&
                (!firstMemoryCue.isValid() || startPosition < firstMemoryCue)) {
            firstMemoryCue = startPosition;
        }
    }
    if (firstMemoryCue.isValid() && isMainCueAtDefault(*pTrack)) {
        pTrack->setMainCuePosition(firstMemoryCue);
    }
}

} // namespace rekordbox
} // namespace mixxx
