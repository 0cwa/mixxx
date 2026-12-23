#include "library/rekordbox/rekordboxsqlreader.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QUuid>
#include <QVariant>
#include <QXmlStreamReader>
#include <stdexcept>

#include "library/rekordbox/sqlcipher.h"

namespace mixxx {
namespace rekordbox {

const QByteArray kOneLibraryPassphrase = QByteArrayLiteral(
        "r8gddnr4k847830ar6cqzbkk0el6qytmb3trbbx805jm74vez64i5o8fnrqryqls");

const QByteArray kMasterDbPassphrase = QByteArrayLiteral(
        "402fd482c38817c35ffa8ffb8c7d93143b749e7d315df7a81732a1ff43608497");

namespace {

// Values of djmdCue.Kind. All others are hot cues.
constexpr int kCueKindMemory = 0;
constexpr int kCueKindActiveLoop = 4;

// Values of djmdPlaylist.Attribute. The others are playlists that are filled
// by rekordbox according to rules, whose contents are not stored.
constexpr int kPlaylistAttributeList = 0;
constexpr int kPlaylistAttributeFolder = 1;

/// A decrypted copy of a rekordbox database, which is deleted together with
/// this object.
class DecryptedDatabase {
  public:
    DecryptedDatabase(const QString& encryptedPath, const QByteArray& passphrase)
            : m_connectionName(QUuid::createUuid().toString()) {
        if (!m_directory.isValid()) {
            throw std::runtime_error(m_directory.errorString().toStdString());
        }
        const QString plainPath = m_directory.filePath(QStringLiteral("plain.db"));
        sqlcipher::decryptDatabase(encryptedPath, plainPath, passphrase);
        auto database = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), m_connectionName);
        database.setDatabaseName(plainPath);
        if (!database.open()) {
            const auto error = database.lastError().text().toStdString();
            database = QSqlDatabase();
            QSqlDatabase::removeDatabase(m_connectionName);
            throw std::runtime_error(error);
        }
    }
    ~DecryptedDatabase() {
        QSqlDatabase::database(m_connectionName).close();
        QSqlDatabase::removeDatabase(m_connectionName);
    }
    DecryptedDatabase(const DecryptedDatabase&) = delete;
    DecryptedDatabase& operator=(const DecryptedDatabase&) = delete;

    /// Calls visitor(query) for each row of the result.
    template<typename Visitor>
    void forEachRow(const QString& statement, Visitor visitor) const {
        QSqlQuery query(QSqlDatabase::database(m_connectionName));
        query.setForwardOnly(true);
        if (!query.exec(statement)) {
            throw std::runtime_error(query.lastError().text().toStdString());
        }
        while (query.next()) {
            visitor(query);
        }
    }

  private:
    const QTemporaryDir m_directory;
    const QString m_connectionName;
};

} // anonymous namespace

Library readOneLibrary(const QString& databasePath, const QString& devicePath) {
    const DecryptedDatabase database(databasePath, kOneLibraryPassphrase);

    Library library;
    database.forEachRow(
            QStringLiteral(
                    "SELECT c.content_id, c.title, artist.name, album.name, genre.name, "
                    "c.djComment, key.name, c.releaseYear, c.trackNo, c.length, "
                    "c.bitrate, c.rating, c.bpmx100, c.color_id, c.path, "
                    "c.analysisDataFilePath "
                    "FROM content c "
                    "LEFT JOIN artist ON artist.artist_id=c.artist_id_artist "
                    "LEFT JOIN album ON album.album_id=c.album_id "
                    "LEFT JOIN genre ON genre.genre_id=c.genre_id "
                    "LEFT JOIN key ON key.key_id=c.key_id "
                    "ORDER BY c.content_id"),
            [&](const QSqlQuery& query) {
                Track track;
                track.id = query.value(0).toLongLong();
                track.title = query.value(1).toString();
                track.artist = query.value(2).toString();
                track.album = query.value(3).toString();
                track.genre = query.value(4).toString();
                track.comment = query.value(5).toString();
                track.key = query.value(6).toString();
                track.year = query.value(7).toInt();
                track.trackNumber = query.value(8).toInt();
                track.durationSeconds = query.value(9).toInt();
                track.bitrate = query.value(10).toInt();
                track.rating = query.value(11).toInt();
                track.bpm = query.value(12).toInt() / 100.0;
                track.color = colorFromId(query.value(13).toInt());
                track.location = devicePath + query.value(14).toString();
                const QString analyzePath = query.value(15).toString();
                if (!analyzePath.isEmpty()) {
                    track.analyzePath = devicePath + analyzePath;
                }
                library.tracks.push_back(std::move(track));
            });

    QHash<qint64, std::vector<qint64>> trackIdsByPlaylist;
    database.forEachRow(
            QStringLiteral("SELECT playlist_id, content_id FROM playlist_content "
                           "ORDER BY playlist_id, sequenceNo"),
            [&](const QSqlQuery& query) {
                trackIdsByPlaylist[query.value(0).toLongLong()].push_back(
                        query.value(1).toLongLong());
            });
    database.forEachRow(
            QStringLiteral("SELECT playlist_id, playlist_id_parent, sequenceNo, "
                           "attribute, name FROM playlist"),
            [&](const QSqlQuery& query) {
                Playlist playlist;
                playlist.id = query.value(0).toLongLong();
                playlist.parentId = query.value(1).toLongLong();
                playlist.sortOrder = query.value(2).toLongLong();
                playlist.isFolder = query.value(3).toInt() == 1;
                playlist.name = query.value(4).toString();
                playlist.trackIds = trackIdsByPlaylist.value(playlist.id);
                library.playlists.push_back(std::move(playlist));
            });
    return library;
}

Library readMasterDb(const QString& databasePath) {
    const DecryptedDatabase database(databasePath, kMasterDbPassphrase);
    const QDir shareDir(QFileInfo(databasePath).dir().filePath(QStringLiteral("share")));

    QHash<qint64, std::vector<Cue>> cuesByTrack;
    database.forEachRow(
            QStringLiteral("SELECT ContentID, Kind, InMsec, OutMsec, Color, "
                           "ColorTableIndex, Comment, ActiveLoop "
                           "FROM djmdCue WHERE rb_local_deleted=0 ORDER BY InMsec"),
            [&](const QSqlQuery& query) {
                Cue cue;
                const int kind = query.value(1).toInt();
                cue.startMillis = query.value(2).toDouble();
                const double endMillis = query.value(3).toDouble();
                if (endMillis > cue.startMillis) {
                    cue.endMillis = endMillis;
                    cue.isActiveLoop = kind == kCueKindActiveLoop ||
                            query.value(7).toInt() == 1;
                }
                if (kind == kCueKindMemory || kind == kCueKindActiveLoop) {
                    // -1 stands for no color
                    if (!query.value(4).isNull()) {
                        cue.color = colorFromId(query.value(4).toInt() + 1);
                    }
                } else {
                    // The number of the active loop is left out
                    cue.hotCueIndex = kind < kCueKindActiveLoop ? kind - 1 : kind - 2;
                    cue.color = hotCueColorFromIndex(query.value(5).toInt());
                }
                cue.label = query.value(6).toString();
                cuesByTrack[query.value(0).toLongLong()].push_back(std::move(cue));
            });

    Library library;
    database.forEachRow(
            QStringLiteral(
                    "SELECT c.ID, c.Title, artist.Name, album.Name, genre.Name, "
                    "c.Commnt, key.ScaleName, c.ReleaseYear, c.TrackNo, c.Length, "
                    "c.BitRate, c.Rating, c.BPM, c.ColorID, c.FolderPath, "
                    "c.OrgFolderPath, c.AnalysisDataPath "
                    "FROM djmdContent c "
                    "LEFT JOIN djmdArtist artist ON artist.ID=c.ArtistID "
                    "LEFT JOIN djmdAlbum album ON album.ID=c.AlbumID "
                    "LEFT JOIN djmdGenre genre ON genre.ID=c.GenreID "
                    "LEFT JOIN djmdKey key ON key.ID=c.KeyID "
                    "WHERE c.rb_local_deleted=0 "
                    "ORDER BY c.rowid"),
            [&](const QSqlQuery& query) {
                Track track;
                track.id = query.value(0).toLongLong();
                track.title = query.value(1).toString();
                track.artist = query.value(2).toString();
                track.album = query.value(3).toString();
                track.genre = query.value(4).toString();
                track.comment = query.value(5).toString();
                track.key = query.value(6).toString();
                track.year = query.value(7).toInt();
                track.trackNumber = query.value(8).toInt();
                track.durationSeconds = query.value(9).toInt();
                track.bitrate = query.value(10).toInt();
                track.rating = query.value(11).toInt();
                track.bpm = query.value(12).toInt() / 100.0;
                track.color = colorFromId(query.value(13).toInt());
                track.location = query.value(14).toString();
                // The first path of tracks that are synchronized with a cloud
                // service is not one on this computer
                const QString originalLocation = query.value(15).toString();
                if (!originalLocation.isEmpty() && !QFileInfo::exists(track.location)) {
                    track.location = originalLocation;
                }
                const QString analyzePath = query.value(16).toString();
                if (!analyzePath.isEmpty()) {
                    // Relative, although it starts with a slash
                    track.analyzePath = shareDir.path() + QChar('/') +
                            (analyzePath.startsWith(QChar('/')) ? analyzePath.mid(1)
                                                                : analyzePath);
                }
                // The analysis files on the computer only contain the beats
                Analysis analysis;
                analysis.cues = cuesByTrack.value(track.id);
                track.analysis = std::move(analysis);
                library.tracks.push_back(std::move(track));
            });

    QHash<qint64, std::vector<qint64>> trackIdsByPlaylist;
    database.forEachRow(
            QStringLiteral("SELECT PlaylistID, ContentID FROM djmdSongPlaylist "
                           "WHERE rb_local_deleted=0 ORDER BY PlaylistID, TrackNo"),
            [&](const QSqlQuery& query) {
                trackIdsByPlaylist[query.value(0).toLongLong()].push_back(
                        query.value(1).toLongLong());
            });
    database.forEachRow(
            QStringLiteral("SELECT ID, ParentID, Seq, Attribute, Name FROM djmdPlaylist "
                           "WHERE rb_local_deleted=0"),
            [&](const QSqlQuery& query) {
                const int attribute = query.value(3).toInt();
                if (attribute != kPlaylistAttributeList &&
                        attribute != kPlaylistAttributeFolder) {
                    return;
                }
                Playlist playlist;
                playlist.id = query.value(0).toLongLong();
                // "root" becomes 0
                playlist.parentId = query.value(1).toLongLong();
                playlist.sortOrder = query.value(2).toLongLong();
                playlist.isFolder = attribute == kPlaylistAttributeFolder;
                playlist.name = query.value(4).toString();
                playlist.trackIds = trackIdsByPlaylist.value(playlist.id);
                library.playlists.push_back(std::move(playlist));
            });
    return library;
}

QString masterDbDirectoryFromSettings(const QByteArray& settings) {
    QXmlStreamReader xml(settings);
    while (!xml.atEnd()) {
        if (xml.readNext() == QXmlStreamReader::StartElement &&
                xml.name() == QLatin1String("VALUE") &&
                xml.attributes().value(QLatin1String("name")) ==
                        QLatin1String("masterDbDirectory")) {
            return xml.attributes().value(QLatin1String("val")).toString();
        }
    }
    return {};
}

QString findMasterDb() {
#if defined(__WINDOWS__)
    const QString settingsBase = QDir::fromNativeSeparators(qEnvironmentVariable("APPDATA"));
    const QString databaseBase = settingsBase;
#elif defined(__APPLE__)
    const QString settingsBase = QDir::home().filePath(
            QStringLiteral("Library/Application Support"));
    const QString databaseBase = QDir::home().filePath(QStringLiteral("Library"));
#else
    // Rekordbox doesn't run on other systems
    const QString settingsBase;
    const QString databaseBase;
#endif
    if (settingsBase.isEmpty()) {
        return {};
    }
    QString directory;
    QFile settings(settingsBase + QStringLiteral("/Pioneer/rekordbox6/rekordbox3.settings"));
    if (settings.open(QIODevice::ReadOnly)) {
        directory = QDir::fromNativeSeparators(masterDbDirectoryFromSettings(settings.readAll()));
    }
    if (directory.isEmpty()) {
        directory = databaseBase + QStringLiteral("/Pioneer/rekordbox");
    }
    const QString path = QDir(directory).filePath(QStringLiteral("master.db"));
    return QFileInfo::exists(path) ? path : QString();
}

} // namespace rekordbox
} // namespace mixxx
