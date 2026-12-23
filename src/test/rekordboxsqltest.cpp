#include <gtest/gtest.h>

#include <QFile>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QtDebug>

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

} // namespace
