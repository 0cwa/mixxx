#include "library/rekordbox/rekordboxsqlreader.h"

#include <QHash>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QUuid>
#include <QVariant>
#include <stdexcept>

#include "library/rekordbox/sqlcipher.h"

namespace mixxx {
namespace rekordbox {

const QByteArray kOneLibraryPassphrase = QByteArrayLiteral(
        "r8gddnr4k847830ar6cqzbkk0el6qytmb3trbbx805jm74vez64i5o8fnrqryqls");

namespace {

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

} // namespace rekordbox
} // namespace mixxx
