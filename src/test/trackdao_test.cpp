#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <QScopeGuard>
#include <QSignalSpy>
#include <QTemporaryDir>

#include "test/librarytest.h"
#include "track/globaltrackcache.h"
#include "track/track.h"

using ::testing::UnorderedElementsAre;

class TrackDAOTest : public LibraryTest {
};

TEST_F(TrackDAOTest, BatchImportAcknowledgesOnlyCommittedTrackRevisions) {
    auto& dao = internalCollection()->getTrackDAO();
    const auto path = getTestDir().filePath(QStringLiteral("sine-30.wav"));
    const auto pTrack = getOrAddTrackByLocation(path);
    ASSERT_TRUE(pTrack);
    trackCollectionManager()->purgeTracks({TrackRef::fromFilePath(path, pTrack->getId())});
    ASSERT_FALSE(pTrack->getId().isValid());
    const auto previousDate = pTrack->getDateAdded();
    pTrack->setTitle("pending");
    QSignalSpy cleaned(pTrack.get(), &Track::clean);
    QSignalSpy added(&dao, &TrackDAO::tracksAdded);
    QSqlQuery query(dbConnection());
    ASSERT_TRUE(query.exec(
            "CREATE TEMP TRIGGER fail_second BEFORE INSERT ON library "
            "WHEN (SELECT count(*) FROM library)=1 "
            "BEGIN SELECT RAISE(ROLLBACK,'second track'); END"));

    // Keep a reference as a loaded deck would across both import attempts.
    dao.addTracksPrepare();
    ASSERT_EQ(dao.addTracksAddFile(path, false), pTrack);
    EXPECT_FALSE(pTrack->getId().isValid());
    EXPECT_TRUE(GlobalTrackCacheLocker().getCachedTrackIds().isEmpty());
    EXPECT_TRUE(pTrack->isDirty());
    EXPECT_FALSE(dao.addTracksAddFile(
            getTestDir().filePath(QStringLiteral("stems/stem01/01-drum.wav")), false));
    ASSERT_FALSE(dao.addTracksFinish());
    EXPECT_FALSE(pTrack->getId().isValid());
    EXPECT_EQ(pTrack->getDateAdded(), previousDate);
    EXPECT_TRUE(pTrack->isDirty());
    EXPECT_EQ(cleaned.size(), 0);
    EXPECT_EQ(added.size(), 0);
    ASSERT_TRUE(query.exec("SELECT count(*) FROM track_locations"));
    ASSERT_TRUE(query.next());
    EXPECT_EQ(query.value(0).toInt(), 0);
    query.finish();
    ASSERT_TRUE(query.exec("DROP TRIGGER fail_second"));

    dao.addTracksPrepare();
    ASSERT_EQ(dao.addTracksAddFile(path, false), pTrack);
    pTrack->setTitle("later edit");
    ASSERT_TRUE(dao.addTracksFinish());
    EXPECT_EQ(added.size(), 1);
    EXPECT_EQ(cleaned.size(), 0);
    EXPECT_TRUE(pTrack->isDirty());
    ASSERT_TRUE(query.exec("SELECT title FROM library"));
    ASSERT_TRUE(query.next());
    EXPECT_EQ(query.value(0).toString(), "pending");
    query.finish();
    ASSERT_TRUE(dao.saveTrack(pTrack.get()));
    EXPECT_EQ(cleaned.size(), 1);
    ASSERT_TRUE(query.exec("SELECT title FROM library"));
    ASSERT_TRUE(query.next());
    EXPECT_EQ(query.value(0).toString(), "later edit");
}

TEST_F(TrackDAOTest, UnloadEditedTrackDuringBatchImport) {
    auto& dao = internalCollection()->getTrackDAO();
    const auto path = getTestDir().filePath(QStringLiteral("sine-30.wav"));

    // A scanner-only import doesn't need a global cache entry.
    dao.addTracksPrepare();
    auto pTrack = dao.addTracksAddFile(path, false);
    ASSERT_TRUE(pTrack);
    EXPECT_TRUE(GlobalTrackCacheLocker().isEmpty());
    EXPECT_FALSE(pTrack->getDateAdded().isValid());
    EXPECT_EQ(trackCollectionManager()->saveTrack(pTrack),
            TrackCollectionManager::SaveTrackResult::Skipped);
    TrackWeakPointer weakTrack = pTrack;
    pTrack.reset();
    EXPECT_TRUE(weakTrack.expired());
    ASSERT_FALSE(dao.addTracksFinish(true));

    // A previously loaded deck, on the other hand, may edit a track after
    // the INSERT and unload while the scanner is still processing files.
    pTrack = getOrAddTrackByLocation(path);
    ASSERT_TRUE(pTrack);
    trackCollectionManager()->purgeTracks({TrackRef::fromFilePath(path, pTrack->getId())});
    dao.addTracksPrepare();
    ASSERT_EQ(dao.addTracksAddFile(path, false), pTrack);
    pTrack->setTitle("edit before unload");
    pTrack.reset();
    QSignalSpy added(&dao, &TrackDAO::tracksAdded);
    ASSERT_TRUE(dao.addTracksFinish());
    ASSERT_EQ(added.size(), 1);
    const auto ids = qvariant_cast<QSet<TrackId>>(added.front().front());
    ASSERT_EQ(ids.size(), 1);
    const auto id = *ids.begin();
    ASSERT_TRUE(id.isValid());
    EXPECT_TRUE(GlobalTrackCacheLocker().isEmpty());

    // Another scan of the same path must recognize the committed row.
    dao.addTracksPrepare();
    const auto existing = dao.addTracksAddFile(path, false);
    ASSERT_TRUE(existing);
    EXPECT_EQ(existing->getId(), id);
    EXPECT_TRUE(existing->getDateAdded().isValid());
    ASSERT_TRUE(dao.addTracksFinish());
    EXPECT_EQ(added.size(), 1);
    QSqlQuery query(dbConnection());
    ASSERT_TRUE(query.exec("SELECT title FROM library"));
    ASSERT_TRUE(query.next());
    EXPECT_EQ(query.value(0).toString(), "edit before unload");
}

TEST_F(TrackDAOTest, detectMovedTracks) {
    TrackDAO& trackDAO = internalCollection()->getTrackDAO();

    QString filename = QStringLiteral("file.mp3");

    mixxx::FileInfo oldFile(QDir(QDir::tempPath() + QStringLiteral("/old/dir1")), filename);
    mixxx::FileInfo newFile(QDir(QDir::tempPath() + QStringLiteral("/new/dir1")), filename);
    mixxx::FileInfo otherFile(QDir(QDir::tempPath() + QStringLiteral("/new")), filename);

    TrackPointer pOldTrack = Track::newTemporary(mixxx::FileAccess(oldFile));
    TrackPointer pNewTrack = Track::newTemporary(mixxx::FileAccess(newFile));
    TrackPointer pOtherTrack = Track::newTemporary(mixxx::FileAccess(otherFile));

    // Arbitrary duration
    pOldTrack->setDuration(135);
    pNewTrack->setDuration(135.7);
    pOtherTrack->setDuration(135.7);

    TrackId oldId = internalCollection()->addTrack(pOldTrack, false);

    // Mark as missing
    QSqlQuery query(dbConnection());
    query.prepare("UPDATE track_locations SET fs_deleted=1 WHERE location=:location");
    query.bindValue(":location", oldFile.location());
    query.exec();

    // Both files arrive during the same scan. Only the surviving new
    // track may be announced to consumers after move detection.
    QSignalSpy added(&trackDAO, &TrackDAO::tracksAdded);
    trackDAO.addTracksPrepare();
    const auto newId = trackDAO.addTracksAddTrack(
            pNewTrack, false, TrackDAO::ImportSource::Temporary);
    const auto otherId = trackDAO.addTracksAddTrack(
            pOtherTrack, false, TrackDAO::ImportSource::Temporary);
    ASSERT_TRUE(newId.isValid() && otherId.isValid());
    QList<RelocatedTrack> relocatedTracks;
    QStringList addedTracks(newFile.location());
    bool cancel = false;
    ASSERT_TRUE(trackDAO.detectMovedTracks(&relocatedTracks, addedTracks, &cancel));
    EXPECT_TRUE(added.isEmpty());
    ASSERT_TRUE(trackDAO.addTracksFinish());
    ASSERT_EQ(added.size(), 1);
    EXPECT_THAT(qvariant_cast<QSet<TrackId>>(added.front().front()), UnorderedElementsAre(otherId));

    QSet<TrackId> updatedTrackIds;
    QSet<TrackId> removedTrackIds;
    for (const auto& relocatedTrack : std::as_const(relocatedTracks)) {
        updatedTrackIds.insert(relocatedTrack.updatedTrackRef().getId());
        removedTrackIds.insert(relocatedTrack.deletedTrackId());
    }

    EXPECT_THAT(updatedTrackIds, UnorderedElementsAre(oldId));
    EXPECT_THAT(removedTrackIds, UnorderedElementsAre(newId));

    QSet<QString> trackLocations = trackDAO.getAllTrackLocations();
    EXPECT_THAT(trackLocations, UnorderedElementsAre(newFile.location(), otherFile.location()));
}

TEST_F(TrackDAOTest, LoadMovedTrackBeforeRelocationNotification) {
    auto& dao = internalCollection()->getTrackDAO();
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const auto name = QStringLiteral("sine-30.wav");
    const auto previous = directory.filePath(name);
    const auto current = getTestDir().filePath(name);
    ASSERT_TRUE(QFile::copy(current, previous));
    const auto loaded = getOrAddTrackByLocation(previous);
    ASSERT_TRUE(loaded);
    loaded->setTitle(QStringLiteral("Deck edit"));
    ASSERT_TRUE(QFile::remove(previous));
    QSqlQuery query(dbConnection());
    ASSERT_TRUE(query.exec("UPDATE track_locations SET fs_deleted=1"));

    dao.addTracksPrepare();
    ASSERT_TRUE(dao.addTracksAddFile(current, false));
    QList<RelocatedTrack> moved;
    bool cancel = false;
    ASSERT_TRUE(dao.detectMovedTracks(&moved, {current}, &cancel));
    ASSERT_EQ(moved.size(), 1);
    ASSERT_TRUE(dao.addTracksFinish());

    // Load another deck from the library table before the scanner's
    // queued notification reaches the GUI thread. The table only has an ID.
    EXPECT_EQ(trackCollectionManager()->getTrackById(loaded->getId()), loaded);
    EXPECT_EQ(loaded->getLocation(), current);
    EXPECT_EQ(loaded->getTitle(), QStringLiteral("Deck edit"));
    EXPECT_EQ(GlobalTrackCacheLocker().lookupTrackByRef(TrackRef::fromFilePath(current)), loaded);
    EXPECT_EQ(getOrAddTrackByLocation(current), loaded);
}

TEST_F(TrackDAOTest, LoadCachedTrackOnSecondDeckWhileDatabaseIsLocked) {
    const auto loaded = getOrAddTrackByLocation(
            getTestDir().filePath(QStringLiteral("sine-30.wav")));
    ASSERT_TRUE(loaded);
    const auto name = QStringLiteral("scanner-exclusive");
    const auto remove = qScopeGuard([&] { QSqlDatabase::removeDatabase(name); });
    auto scanner = QSqlDatabase::cloneDatabase(dbConnection(), name);
    ASSERT_TRUE(scanner.open());
    QSqlQuery lock(scanner);
    ASSERT_TRUE(lock.exec("BEGIN EXCLUSIVE"));
    const auto rollback = qScopeGuard([&] { scanner.rollback(); });
    QSqlQuery reader(dbConnection());
    ASSERT_FALSE(reader.exec("SELECT location FROM library"));
    EXPECT_EQ(trackCollectionManager()->getTrackById(loaded->getId()), loaded);
}

// Regression test for the bug where a BPM-locked track without a beatgrid
// loses its lock when reloaded from the database.
// https://github.com/mixxxdj/mixxx/issues/15196
TEST_F(TrackDAOTest, bpmLockPreservedForTrackWithoutBeats) {
    const mixxx::FileInfo fileInfo(
            QDir(QDir::tempPath()), QStringLiteral("bpmlocked-no-beats.mp3"));
    TrackPointer pTrack = Track::newTemporary(mixxx::FileAccess(fileInfo));
    pTrack->setDuration(135);
    // Lock the BPM although the track has no beatgrid at all.
    pTrack->setBpmLocked(true);
    ASSERT_FALSE(pTrack->getBeats());
    ASSERT_TRUE(pTrack->isBpmLocked());

    const TrackId trackId = internalCollection()->addTrack(pTrack, false);
    ASSERT_TRUE(trackId.isValid());

    // Dropping the last reference evicts the track from the cache
    // synchronously (eviction runs as a direct call on this thread), so the
    // lookup below reloads it from the database instead of returning the
    // cached in-memory object whose lock flag was never lost.
    pTrack.reset();
    ASSERT_TRUE(GlobalTrackCacheLocker().isEmpty());

    const TrackPointer pReloaded = internalCollection()->getTrackById(trackId);
    ASSERT_TRUE(pReloaded);
    EXPECT_FALSE(pReloaded->getBeats());
    EXPECT_TRUE(pReloaded->isBpmLocked());
}

TEST_F(TrackDAOTest, markTrackLocationsAsVerifiedRecoversPresentFilesOnly) {
    // Regression cover for both directions of mixxxdj/mixxx#13533:
    //   1. A track erroneously flagged fs_deleted=1 must be revived when the
    //      file is still present in an unchanged-hash directory (the original
    //      bug).
    //   2. A track legitimately flagged fs_deleted=1 because the file was
    //      removed before the saved directory hash was last updated must NOT
    //      be revived on a subsequent unchanged-hash rescan.
    //
    // markTrackLocationsAsVerified is the cleanup-phase entry point that the
    // scanner uses for every verified location, including those collected
    // from unchanged-hash directories. It should clear fs_deleted /
    // needs_verification for exactly the locations passed in, and leave
    // unrelated rows untouched.
    TrackDAO& trackDAO = internalCollection()->getTrackDAO();

    QDir dir(QDir::tempPath() + QStringLiteral("/verified_dir"));
    mixxx::FileInfo presentFile(dir, QStringLiteral("present.mp3"));
    mixxx::FileInfo deletedFile(dir, QStringLiteral("deleted.mp3"));

    TrackPointer pPresent = Track::newTemporary(mixxx::FileAccess(presentFile));
    TrackPointer pDeleted = Track::newTemporary(mixxx::FileAccess(deletedFile));
    pPresent->setDuration(180);
    pDeleted->setDuration(180);

    TrackId presentId = internalCollection()->addTrack(pPresent, false);
    TrackId deletedId = internalCollection()->addTrack(pDeleted, false);
    ASSERT_TRUE(presentId.isValid());
    ASSERT_TRUE(deletedId.isValid());

    // Both rows simulate the post-`invalidateTrackLocationsInLibrary` state at
    // the start of a scan. The "deleted" row additionally carries the
    // fs_deleted=1 that the previous scan's verifyRemainingTracks set when
    // the file disappeared from disk between scans.
    QSqlQuery setQuery(dbConnection());
    setQuery.prepare(
            "UPDATE track_locations "
            "SET fs_deleted=:fs_deleted, needs_verification=1 "
            "WHERE location=:location");
    setQuery.bindValue(":fs_deleted", 1);
    setQuery.bindValue(":location", presentFile.location());
    ASSERT_TRUE(setQuery.exec());
    setQuery.bindValue(":fs_deleted", 1);
    setQuery.bindValue(":location", deletedFile.location());
    ASSERT_TRUE(setQuery.exec());

    // The recursive scanner only feeds locations whose file is currently
    // present in the directory into markTrackLocationsAsVerified. Simulate
    // that for a delete-then-rescan: only `presentFile` is in the list.
    ASSERT_TRUE(trackDAO.markTrackLocationsAsVerified(QStringList{presentFile.location()}));

    QSqlQuery readQuery(dbConnection());
    readQuery.prepare(
            "SELECT fs_deleted, needs_verification FROM track_locations "
            "WHERE location=:location");

    readQuery.bindValue(":location", presentFile.location());
    ASSERT_TRUE(readQuery.exec());
    ASSERT_TRUE(readQuery.next());
    EXPECT_EQ(0, readQuery.value(0).toInt())
            << "fs_deleted should be cleared for a still-present file";
    EXPECT_EQ(0, readQuery.value(1).toInt())
            << "needs_verification should be cleared for a still-present file";

    readQuery.bindValue(":location", deletedFile.location());
    ASSERT_TRUE(readQuery.exec());
    ASSERT_TRUE(readQuery.next());
    EXPECT_EQ(1, readQuery.value(0).toInt())
            << "fs_deleted must be preserved for a file no longer in the directory";
    EXPECT_EQ(1, readQuery.value(1).toInt())
            << "needs_verification must remain set so verifyRemainingTracks can confirm deletion";
}

TEST_F(TrackDAOTest, deletingHistoryPlaylistsUpdatesPlayCounter) {
    const TrackPointer pTrack = getOrAddTrackByLocation(
            getTestDir().filePath(QStringLiteral("id3-test-data/cover-test-png.mp3")));
    ASSERT_TRUE(pTrack);
    const TrackId trackId = pTrack->getId();
    ASSERT_TRUE(trackId.isValid());

    PlaylistDAO& playlistDao = internalCollection()->getPlaylistDAO();
    const int historyId = playlistDao.createPlaylist(
            QStringLiteral("history"), PlaylistDAO::PLHT_SET_LOG);
    ASSERT_NE(kInvalidPlaylistId, historyId);
    ASSERT_TRUE(playlistDao.appendTrackToPlaylist(trackId, historyId));

    QSqlQuery query(dbConnection());
    ASSERT_TRUE(query.prepare("UPDATE library SET timesplayed=1 WHERE id=:id"));
    query.bindValue(":id", trackId.toVariant());
    ASSERT_TRUE(query.exec());

    ASSERT_TRUE(playlistDao.deletePlaylists(QStringList{QString::number(historyId)}));

    ASSERT_TRUE(query.prepare("SELECT timesplayed FROM library WHERE id=:id"));
    query.bindValue(":id", trackId.toVariant());
    ASSERT_TRUE(query.exec());
    ASSERT_TRUE(query.next());
    EXPECT_EQ(0, query.value(0).toInt());
}

TEST_F(TrackDAOTest, swappedHotcuesAreSaved) {
    TrackPointer pTrack = getOrAddTrackByLocation(
            getTestDir().filePath(QStringLiteral("id3-test-data/artist.mp3")));
    ASSERT_TRUE(pTrack);
    const TrackId trackId = pTrack->getId();
    pTrack->createAndAddCue(mixxx::CueType::HotCue,
            0,
            mixxx::audio::FramePos(1000),
            mixxx::audio::kInvalidFramePos);
    pTrack->createAndAddCue(mixxx::CueType::HotCue,
            1,
            mixxx::audio::FramePos(5000),
            mixxx::audio::kInvalidFramePos);
    pTrack.reset();
    ASSERT_TRUE(GlobalTrackCacheLocker().isEmpty());

    // cues loaded from the db are clean the swap has to mark them dirty
    pTrack = trackCollectionManager()->getTrackById(trackId);
    ASSERT_TRUE(pTrack);
    pTrack->swapHotcues(0, 1);
    pTrack.reset();
    ASSERT_TRUE(GlobalTrackCacheLocker().isEmpty());

    pTrack = trackCollectionManager()->getTrackById(trackId);
    ASSERT_TRUE(pTrack);
    ASSERT_TRUE(pTrack->findHotcueByIndex(0));
    ASSERT_TRUE(pTrack->findHotcueByIndex(1));
    EXPECT_EQ(mixxx::audio::FramePos(5000), pTrack->findHotcueByIndex(0)->getPosition());
    EXPECT_EQ(mixxx::audio::FramePos(1000), pTrack->findHotcueByIndex(1)->getPosition());
}
