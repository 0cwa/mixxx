#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <QEventLoop>
#include <QFile>
#include <QSignalSpy>
#include <QTimer>
#include <optional>

#include "library/library_decl.h"
#include "library/scanner/libraryscanner.h"
#include "test/librarytest.h"

class LibraryScannerTest : public LibraryTest {
  protected:
    LibraryScannerTest()
            : m_libraryScanner(dbConnectionPooler(), config()) {
    }
    LibraryScanner m_libraryScanner;
};

TEST_F(LibraryScannerTest, FailedImportRetriesAnUnchangedDirectory) {
    const auto source = getTestDir().filePath(QStringLiteral("sine-30.wav"));
    const auto directory = getTestDataDir();
    // Keep the directory hash from being pruned as an orphan on retry.
    const auto existing = directory.filePath(QStringLiteral("existing.wav"));
    ASSERT_TRUE(QFile::copy(source, existing));
    ASSERT_TRUE(getOrAddTrackByLocation(existing));
    ASSERT_TRUE(QFile::copy(source, directory.filePath(QStringLiteral("first.wav"))));
    ASSERT_TRUE(QFile::copy(source, directory.filePath(QStringLiteral("second.wav"))));
    ASSERT_EQ(internalCollection()->getDirectoryDAO().addDirectory(
                      mixxx::FileInfo(directory.absolutePath())),
            DirectoryDAO::AddResult::Ok);

    QSignalSpy added(&m_libraryScanner, &LibraryScanner::tracksAdded);
    m_libraryScanner.start();
    const auto scan = [this] {
        std::optional<LibraryScanResultSummary> summary;
        QEventLoop loop;
        QObject::connect(&m_libraryScanner,
                &LibraryScanner::scanSummary,
                &loop,
                [&](const LibraryScanResultSummary& result) {
                    summary = result;
                    loop.quit();
                });
        QTimer::singleShot(10000, &loop, &QEventLoop::quit);
        m_libraryScanner.scan();
        loop.exec();
        return summary;
    };

    // The scanner receives the directory hash after both new files. Saving it
    // after SQLite rolls back would make the next scan skip both tracks.
    QSqlQuery query(dbConnection());
    ASSERT_TRUE(query.exec(
            "CREATE TRIGGER fail_second BEFORE INSERT ON library "
            "WHEN (SELECT count(*) FROM library)=2 "
            "BEGIN SELECT RAISE(ROLLBACK,'second track'); END"));
    const auto failed = scan();
    ASSERT_TRUE(failed);
    EXPECT_EQ(failed->numNewTracks, 0);
    EXPECT_EQ(failed->tracksTotal, 1);
    EXPECT_TRUE(added.empty());

    ASSERT_TRUE(query.exec("DROP TRIGGER fail_second"));
    const auto retry = scan();
    ASSERT_TRUE(retry);
    EXPECT_EQ(retry->numNewTracks, 2);
    EXPECT_EQ(retry->tracksTotal, 3);
    EXPECT_EQ(added.size(), 1);
}

TEST_F(LibraryScannerTest, DirectoryRollbackKeepsVerifiedTrackPresent) {
    const auto directory = getTestDir().absolutePath();
    const auto path = getTestDir().absoluteFilePath(QStringLiteral("sine-30.wav"));
    ASSERT_TRUE(getOrAddTrackByLocation(path));
    auto& scanner = m_libraryScanner;
    scanner.m_trackDao.initialize(dbConnection());
    scanner.m_libraryHashDao.initialize(dbConnection());
    scanner.m_libraryRootDirs = {mixxx::FileInfo(directory)};
    scanner.m_scannerGlobal.reset(new ScannerGlobal({path}, {}, {}, {}, {}));
    scanner.slotDirectoryUnchanged(directory, {path});

    QSqlQuery query(dbConnection());
    ASSERT_TRUE(scanner.m_libraryHashDao.saveDirectoryHash(directory, 1));
    ASSERT_TRUE(query.exec("UPDATE track_locations SET needs_verification=1"));
    ASSERT_TRUE(query.exec(
            "CREATE TEMP TRIGGER fail_status BEFORE UPDATE ON LibraryHashes "
            "BEGIN SELECT RAISE(ROLLBACK,'directory status'); END"));
    ASSERT_TRUE(query.exec("BEGIN"));
    QList<RelocatedTrack> moved;
    EXPECT_FALSE(scanner.cleanUpScan(&moved));

    // The trigger rolled back the verification above. Any subsequent
    // cleanup write would run outside the transaction and hide this file.
    ASSERT_TRUE(query.exec("SELECT fs_deleted, needs_verification FROM track_locations"));
    ASSERT_TRUE(query.next());
    EXPECT_EQ(query.value(0).toInt(), 0);
    EXPECT_EQ(query.value(1).toInt(), 1);
}

TEST_F(LibraryScannerTest, ScannerRoundtrip) {
    // Normal flow:
    EXPECT_EQ(m_libraryScanner.m_state, LibraryScanner::IDLE);
    m_libraryScanner.changeScannerState(LibraryScanner::STARTING);
    EXPECT_EQ(m_libraryScanner.m_state, LibraryScanner::STARTING);
    m_libraryScanner.changeScannerState(LibraryScanner::SCANNING);
    EXPECT_EQ(m_libraryScanner.m_state, LibraryScanner::SCANNING);
    m_libraryScanner.changeScannerState(LibraryScanner::FINISHED);
    EXPECT_EQ(m_libraryScanner.m_state, LibraryScanner::IDLE);

    // No Tracks:
    EXPECT_EQ(m_libraryScanner.m_state, LibraryScanner::IDLE);
    m_libraryScanner.changeScannerState(LibraryScanner::STARTING);
    EXPECT_EQ(m_libraryScanner.m_state, LibraryScanner::STARTING);
    m_libraryScanner.changeScannerState(LibraryScanner::IDLE);
    EXPECT_EQ(m_libraryScanner.m_state, LibraryScanner::IDLE);

    // Cancel during scanning:
    EXPECT_EQ(m_libraryScanner.m_state, LibraryScanner::IDLE);
    m_libraryScanner.changeScannerState(LibraryScanner::STARTING);
    EXPECT_EQ(m_libraryScanner.m_state, LibraryScanner::STARTING);
    m_libraryScanner.changeScannerState(LibraryScanner::SCANNING);
    EXPECT_EQ(m_libraryScanner.m_state, LibraryScanner::SCANNING);
    m_libraryScanner.changeScannerState(LibraryScanner::CANCELING);
    EXPECT_EQ(m_libraryScanner.m_state, LibraryScanner::CANCELING);
    m_libraryScanner.changeScannerState(LibraryScanner::FINISHED);
    EXPECT_EQ(m_libraryScanner.m_state, LibraryScanner::IDLE);
    m_libraryScanner.changeScannerState(LibraryScanner::IDLE);
    EXPECT_EQ(m_libraryScanner.m_state, LibraryScanner::IDLE);

    // restart during canceling :
    EXPECT_EQ(m_libraryScanner.m_state, LibraryScanner::IDLE);
    m_libraryScanner.changeScannerState(LibraryScanner::CANCELING);
    EXPECT_EQ(m_libraryScanner.m_state, LibraryScanner::CANCELING);
    m_libraryScanner.changeScannerState(LibraryScanner::STARTING);
    EXPECT_EQ(m_libraryScanner.m_state, LibraryScanner::CANCELING);
    m_libraryScanner.changeScannerState(LibraryScanner::IDLE);
    EXPECT_EQ(m_libraryScanner.m_state, LibraryScanner::IDLE);
}
