#include "library/rekordbox/rekordboximporter.h"

#include <QHash>
#include <QSet>
#include <QSqlQuery>
#include <QtDebug>
#include <algorithm>

#include "library/queryutil.h"
#include "library/rekordbox/rekordboxconstants.h"
#include "library/treeitem.h"
#include "track/beats.h"
#include "track/cue.h"
#include "track/keyutils.h"
#include "track/track.h"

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
    if (cue.color) {
        pCue->setColor(*cue.color);
    }
}

} // anonymous namespace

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
            "duration,location,rating,key,key_id,analyze_path,device,color) VALUES "
            "(:rb_id,:artist,:title,:album,:year,:genre,:comment,:tracknumber,:bpm,"
            ":bitrate,:duration,:location,:rating,:key,:key_id,:analyze_path,:device,"
            ":color)")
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

    QVector<audio::FramePos> beats;
    beats.reserve(static_cast<int>(analysis.beatMillis.size()));
    for (const double millis : analysis.beatMillis) {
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

    int lastHotCueIndex = 0;
    for (const Cue& cue : analysis.cues) {
        if (cue.hotCueIndex) {
            lastHotCueIndex = std::max(lastHotCueIndex, *cue.hotCueIndex);
        }
    }

    bool mainCueFound = false;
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
        } else if (!mainCueFound && !endPosition.isValid()) {
            // Set first chronological memory cue as Mixxx MainCue
            pTrack->setMainCuePosition(startPosition);
            const CuePointer pMainCue = pTrack->findCueByType(CueType::MainCue);
            if (pMainCue) {
                pMainCue->setLabel(cue.label);
                if (cue.color) {
                    pMainCue->setColor(*cue.color);
                }
            }
            mainCueFound = true;
        } else {
            setHotCue(pTrack, ++lastHotCueIndex, startPosition, endPosition, cue);
        }
    }
}

} // namespace rekordbox
} // namespace mixxx
