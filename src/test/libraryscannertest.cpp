#include <gtest/gtest.h>
#include <gmock/gmock.h>

#include "test/librarytest.h"

#include "library/scanner/libraryscanner.h"

class LibraryScannerTest : public LibraryTest {
  protected:
    LibraryScannerTest()
            : m_libraryScanner(dbConnectionPooler(), config()) {
    }
    LibraryScanner m_libraryScanner;
};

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
