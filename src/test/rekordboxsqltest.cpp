#include <gtest/gtest.h>

#include <QFile>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QtDebug>

#include "library/rekordbox/rekordboxonelibrarywriter.h"
#include "library/rekordbox/rekordboxsqlreader.h"
#include "library/rekordbox/sqlcipher.h"
#include "test/mixxxtest.h"

using namespace mixxx;

namespace {

class RekordboxSqlTest : public MixxxTest {
  protected:
    RekordboxSqlTest() {
        EXPECT_TRUE(m_directory.isValid());
    }

    QString path(const QString& name) const {
        return m_directory.filePath(name);
    }

    /// Executes the statements and returns the results of the last one.
    static QVariantList execute(const QString& databasePath, const QStringList& statements) {
        const QString connection = QStringLiteral("RekordboxSqlTest");
        QVariantList values;
        {
            auto database = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection);
            database.setDatabaseName(databasePath);
            EXPECT_TRUE(database.open());
            QSqlQuery query(database);
            for (const QString& statement : statements) {
                EXPECT_TRUE(query.exec(statement))
                        << qPrintable(statement) << qPrintable(query.lastError().text());
            }
            while (query.next()) {
                values.append(query.value(0));
            }
        }
        QSqlDatabase::removeDatabase(connection);
        return values;
    }

    static QByteArray readFile(const QString& path) {
        QFile file(path);
        EXPECT_TRUE(file.open(QIODevice::ReadOnly));
        return file.readAll();
    }

    static void writeFile(const QString& path, const QByteArray& content) {
        QFile file(path);
        EXPECT_TRUE(file.open(QIODevice::WriteOnly));
        EXPECT_EQ(content.size(), file.write(content));
    }

    const QTemporaryDir m_directory;
};

using SqlCipherTest = RekordboxSqlTest;

TEST_F(SqlCipherTest, RoundTrip) {
    sqlcipher::createPlainDatabase(path("plain.db"));
    execute(path("plain.db"),
            {QStringLiteral("CREATE TABLE numbers (value INTEGER)"),
                    // More than fits onto the first pages
                    QStringLiteral("WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL "
                                   "SELECT i+1 FROM n WHERE i<5000) "
                                   "INSERT INTO numbers SELECT i FROM n")});
    sqlcipher::encryptDatabase(path("plain.db"), path("encrypted.db"), "secret");
    EXPECT_FALSE(readFile(path("encrypted.db")).contains("SQLite"));
    EXPECT_FALSE(readFile(path("encrypted.db")).contains("numbers"));

    sqlcipher::decryptDatabase(path("encrypted.db"), path("decrypted.db"), "secret");
    EXPECT_EQ(QVariantList{5000 * 5001 / 2},
            execute(path("decrypted.db"), {QStringLiteral("SELECT sum(value) FROM numbers")}));
    EXPECT_EQ(QVariantList{QStringLiteral("ok")},
            execute(path("decrypted.db"), {QStringLiteral("PRAGMA integrity_check")}));
}

TEST_F(SqlCipherTest, DamagedFilesThrow) {
    sqlcipher::createPlainDatabase(path("plain.db"));
    execute(path("plain.db"), {QStringLiteral("CREATE TABLE t (value INTEGER)")});
    sqlcipher::encryptDatabase(path("plain.db"), path("encrypted.db"), "secret");
    const auto decrypt = [this](const QString& name, const QByteArray& passphrase) {
        sqlcipher::decryptDatabase(path(name), path("decrypted.db"), passphrase);
    };
    EXPECT_THROW(decrypt("encrypted.db", "other"), std::runtime_error);
    EXPECT_THROW(decrypt("missing.db", "secret"), std::runtime_error);

    QByteArray content = readFile(path("encrypted.db"));
    writeFile(path("truncated.db"), content.first(1000));
    EXPECT_THROW(decrypt("truncated.db", "secret"), std::runtime_error);
    content[2000] = static_cast<char>(content[2000] ^ 1);
    writeFile(path("modified.db"), content);
    EXPECT_THROW(decrypt("modified.db", "secret"), std::runtime_error);
}

TEST_F(RekordboxSqlTest, OneLibrary) {
    const auto library = rekordbox::readOneLibrary(
            getTestDir().filePath(QStringLiteral("rekordbox/exportLibrary.db")),
            QStringLiteral("/media/STICK"));
    ASSERT_EQ(5u, library.tracks.size());
    const auto& track = library.tracks[0];
    EXPECT_EQ(1, track.id);
    EXPECT_EQ(QStringLiteral("Test Track"), track.title);
    EXPECT_EQ(QStringLiteral("Test Artist"), track.artist);
    EXPECT_EQ(128, track.bpm);
    EXPECT_EQ(300, track.durationSeconds);
    EXPECT_EQ(5, track.rating);
    EXPECT_EQ(QStringLiteral("/media/STICK/Music/test.mp3"), track.location);
    EXPECT_TRUE(track.analyzePath.startsWith(
            QLatin1String("/media/STICK/PIONEER/USBANLZ/P001/0001/ANLZ0000")));

    ASSERT_EQ(5u, library.playlists.size());
    const auto findPlaylist = [&library](qint64 id) {
        for (const auto& playlist : library.playlists) {
            if (playlist.id == id) {
                return playlist;
            }
        }
        return rekordbox::Playlist{};
    };
    EXPECT_EQ(QStringLiteral("My Favorites"), findPlaylist(1).name);
    EXPECT_FALSE(findPlaylist(1).isFolder);
    EXPECT_EQ((std::vector<qint64>{1, 2, 4}), findPlaylist(1).trackIds);
    EXPECT_TRUE(findPlaylist(2).isFolder);
    EXPECT_EQ(2, findPlaylist(3).parentId);
    EXPECT_TRUE(findPlaylist(5).trackIds.empty());
}

// Shortened to the columns that have a meaning for us
const QStringList kMasterDbSchema = {
        QStringLiteral("CREATE TABLE djmdContent (ID VARCHAR(255) PRIMARY KEY, "
                       "FolderPath VARCHAR(255), Title VARCHAR(255), ArtistID VARCHAR(255), "
                       "AlbumID VARCHAR(255), GenreID VARCHAR(255), BPM INTEGER, "
                       "Length INTEGER, TrackNo INTEGER, BitRate INTEGER, Commnt TEXT, "
                       "Rating INTEGER, ReleaseYear INTEGER, KeyID VARCHAR(255), "
                       "ColorID VARCHAR(255), AnalysisDataPath VARCHAR(255), "
                       "OrgFolderPath VARCHAR(255), rb_local_deleted TINYINT(1) DEFAULT 0)"),
        QStringLiteral("CREATE TABLE djmdArtist (ID VARCHAR(255) PRIMARY KEY, Name VARCHAR(255))"),
        QStringLiteral("CREATE TABLE djmdAlbum (ID VARCHAR(255) PRIMARY KEY, Name VARCHAR(255))"),
        QStringLiteral("CREATE TABLE djmdGenre (ID VARCHAR(255) PRIMARY KEY, Name VARCHAR(255))"),
        QStringLiteral("CREATE TABLE djmdKey (ID VARCHAR(255) PRIMARY KEY, "
                       "ScaleName VARCHAR(255))"),
        QStringLiteral("CREATE TABLE djmdCue (ID VARCHAR(255) PRIMARY KEY, "
                       "ContentID VARCHAR(255), InMsec INTEGER, OutMsec INTEGER, Kind INTEGER, "
                       "Color INTEGER, ColorTableIndex INTEGER, Comment VARCHAR(255), "
                       "ActiveLoop INTEGER, "
                       "rb_local_deleted TINYINT(1) DEFAULT 0)"),
        QStringLiteral("CREATE TABLE djmdPlaylist (ID VARCHAR(255) PRIMARY KEY, Seq INTEGER, "
                       "Name VARCHAR(255), Attribute INTEGER, ParentID VARCHAR(255), "
                       "rb_local_deleted TINYINT(1) DEFAULT 0)"),
        QStringLiteral("CREATE TABLE djmdSongPlaylist (ID VARCHAR(255) PRIMARY KEY, "
                       "PlaylistID VARCHAR(255), ContentID VARCHAR(255), TrackNo INTEGER, "
                       "rb_local_deleted TINYINT(1) DEFAULT 0)"),
};

TEST_F(RekordboxSqlTest, MasterDb) {
    sqlcipher::createPlainDatabase(path("plain.db"));
    execute(path("plain.db"),
            kMasterDbSchema +
                    QStringList{
                            QStringLiteral("INSERT INTO djmdArtist VALUES ('77','Someone')"),
                            QStringLiteral("INSERT INTO djmdKey VALUES ('5','8A')"),
                            QStringLiteral("INSERT INTO djmdContent (ID,FolderPath,Title,"
                                           "ArtistID,BPM,Rating,KeyID,ColorID,AnalysisDataPath) "
                                           "VALUES ('123456789','C:/Music/a.mp3','First','77',"
                                           "12850,3,'5','2',"
                                           "'/PIONEER/USBANLZ/016/a/ANLZ0000.DAT')"),
                            QStringLiteral("INSERT INTO djmdContent (ID,FolderPath,OrgFolderPath) "
                                           "VALUES ('2','/cloud/b.mp3','/music/b.mp3')"),
                            QStringLiteral("INSERT INTO djmdContent (ID,rb_local_deleted) "
                                           "VALUES ('3',1)"),
                            // Memory cue with and without color, hot cues A and D, deleted cue
                            QStringLiteral("INSERT INTO djmdCue VALUES "
                                           "('1','123456789',1000,-1,0,-1,NULL,'Intro',NULL,0),"
                                           "('2','123456789',2000,-1,0,1,NULL,NULL,0,0),"
                                           "('3','123456789',3000,-1,1,-1,22,'Drop',NULL,0),"
                                           "('4','123456789',4000,8000,5,-1,0,NULL,1,0),"
                                           "('5','123456789',5000,-1,2,-1,NULL,NULL,NULL,1)"),
                            // Folder, playlist and smart playlist
                            QStringLiteral("INSERT INTO djmdPlaylist VALUES "
                                           "('10',1,'Folder',1,'root',0),"
                                           "('11',1,'List',0,'10',0),"
                                           "('12',2,'Smart',4,'10',0)"),
                            QStringLiteral("INSERT INTO djmdSongPlaylist VALUES "
                                           "('a','11','123456789',2,0),"
                                           "('b','11','2',1,0),"
                                           "('c','11','2',3,1)"),
                    });
    sqlcipher::encryptDatabase(
            path("plain.db"), path("master.db"), rekordbox::kMasterDbPassphrase);

    const auto library = rekordbox::readMasterDb(path("master.db"));
    ASSERT_EQ(2u, library.tracks.size());
    const auto& track = library.tracks[0];
    EXPECT_EQ(123456789, track.id);
    EXPECT_EQ(QStringLiteral("Someone"), track.artist);
    EXPECT_EQ(QStringLiteral("8A"), track.key);
    EXPECT_EQ(128.5, track.bpm);
    EXPECT_EQ(3, track.rating);
    EXPECT_EQ(rekordbox::colorFromId(2), track.color);
    EXPECT_EQ(QStringLiteral("C:/Music/a.mp3"), track.location);
    EXPECT_EQ(path("share/PIONEER/USBANLZ/016/a/ANLZ0000.DAT"), track.analyzePath);
    EXPECT_EQ(QStringLiteral("/music/b.mp3"), library.tracks[1].location);

    ASSERT_TRUE(track.analysis);
    const auto& cues = track.analysis->cues;
    ASSERT_EQ(4u, cues.size());
    EXPECT_FALSE(cues[0].hotCueIndex);
    EXPECT_FALSE(cues[0].endMillis);
    EXPECT_FALSE(cues[0].isActiveLoop);
    EXPECT_TRUE(cues[3].isActiveLoop);
    EXPECT_FALSE(cues[0].color);
    EXPECT_EQ(QStringLiteral("Intro"), cues[0].label);
    EXPECT_EQ(rekordbox::colorFromId(2), cues[1].color);
    EXPECT_EQ(0, cues[2].hotCueIndex);
    EXPECT_EQ(rekordbox::hotCueColorFromIndex(22), cues[2].color);
    EXPECT_EQ(3, cues[3].hotCueIndex);
    EXPECT_EQ(8000, cues[3].endMillis);

    ASSERT_EQ(2u, library.playlists.size());
    EXPECT_TRUE(library.playlists[0].isFolder);
    EXPECT_EQ(0, library.playlists[0].parentId);
    EXPECT_EQ(10, library.playlists[1].parentId);
    EXPECT_EQ((std::vector<qint64>{2, 123456789}), library.playlists[1].trackIds);
}

TEST(RekordboxSettingsTest, MasterDbDirectory) {
    EXPECT_EQ(QStringLiteral("D:/Music/rekordbox"),
            rekordbox::masterDbDirectoryFromSettings(
                    "<?xml version=\"1.0\"?><PROPERTIES>"
                    "<VALUE name=\"other\" val=\"1\"/>"
                    "<VALUE name=\"masterDbDirectory\" val=\"D:/Music/rekordbox\"/>"
                    "</PROPERTIES>"));
    EXPECT_EQ(QString(), rekordbox::masterDbDirectoryFromSettings("<PROPERTIES/>"));
    EXPECT_EQ(QString(), rekordbox::masterDbDirectoryFromSettings("not XML"));
}

TEST_F(RekordboxSqlTest, WriteOneLibrary) {
    rekordbox::Track track;
    track.id = 5;
    track.title = QString::fromUtf8("東京");
    track.artist = QStringLiteral("Someone");
    track.album = QStringLiteral("Album");
    track.genre = QStringLiteral("House");
    track.comment = QStringLiteral("Comment");
    track.key = QStringLiteral("Am");
    track.year = 2020;
    track.trackNumber = 3;
    track.durationSeconds = 200;
    track.bitrate = 320;
    track.rating = 5;
    track.bpm = 123.45;
    track.color = rekordbox::colorFromId(7);
    track.location = QStringLiteral("/Contents/a.mp3");
    track.analyzePath = QStringLiteral("/PIONEER/USBANLZ/P000/1/ANLZ0000.DAT");
    rekordbox::Playlist folder;
    folder.id = 1;
    folder.isFolder = true;
    folder.name = QStringLiteral("Folder");
    rekordbox::Playlist playlist;
    playlist.id = 2;
    playlist.parentId = 1;
    playlist.sortOrder = 4;
    playlist.name = QStringLiteral("List");
    playlist.trackIds = {5, 5};
    rekordbox::writeOneLibrary({{track}, {folder, playlist}},
            path("exportLibrary.db"),
            QStringLiteral("STICK"));

    const auto library = rekordbox::readOneLibrary(
            path("exportLibrary.db"), QStringLiteral("/stick"));
    ASSERT_EQ(1u, library.tracks.size());
    const auto& read = library.tracks[0];
    EXPECT_EQ(track.id, read.id);
    EXPECT_EQ(track.title, read.title);
    EXPECT_EQ(track.artist, read.artist);
    EXPECT_EQ(track.album, read.album);
    EXPECT_EQ(track.genre, read.genre);
    EXPECT_EQ(track.comment, read.comment);
    EXPECT_EQ(track.key, read.key);
    EXPECT_EQ(track.year, read.year);
    EXPECT_EQ(track.trackNumber, read.trackNumber);
    EXPECT_EQ(track.durationSeconds, read.durationSeconds);
    EXPECT_EQ(track.bitrate, read.bitrate);
    EXPECT_EQ(track.rating, read.rating);
    EXPECT_DOUBLE_EQ(track.bpm, read.bpm);
    EXPECT_EQ(track.color, read.color);
    EXPECT_EQ(QStringLiteral("/stick/Contents/a.mp3"), read.location);
    EXPECT_EQ(QStringLiteral("/stick") + track.analyzePath, read.analyzePath);
    ASSERT_EQ(2u, library.playlists.size());
    EXPECT_TRUE(library.playlists[0].isFolder);
    EXPECT_EQ(1, library.playlists[1].parentId);
    EXPECT_EQ(playlist.trackIds, library.playlists[1].trackIds);
}

} // namespace
