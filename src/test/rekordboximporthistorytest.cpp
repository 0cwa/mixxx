#include <gtest/gtest.h>

#include "library/rekordbox/rekordboximporthistory.h"
#include "test/librarytest.h"
#include "track/beats.h"
#include "track/cue.h"
#include "track/track.h"

using namespace mixxx;
using rekordbox::ImportHistory;
using Result = ImportHistory::Result;

namespace {

rekordbox::Cue makeCue(double startMillis, std::optional<int> hotCueIndex = std::nullopt) {
    rekordbox::Cue cue;
    cue.startMillis = startMillis;
    cue.hotCueIndex = hotCueIndex;
    return cue;
}

class RekordboxImportHistoryTest : public LibraryTest {
  protected:
    RekordboxImportHistoryTest()
            : m_history(dbConnection()) {
        m_analysis.beatMillis = {10.3, 510.7, 1010.1, 1510.9};
        m_analysis.cues = {makeCue(100.7, 0), makeCue(200.3, 1), makeCue(300.1)};
    }

    /// Reads the track from the database if nothing else refers to it
    TrackPointer track(const QString& file = QStringLiteral("cover-test-øé~ł€˚.flac")) const {
        return getOrAddTrackByLocation(
                getTestDir().filePath(QStringLiteral("id3-test-data/") + file));
    }

    static int cueCount(const Track& track) {
        int count = 0;
        const auto cues = track.getCuePoints();
        for (const auto& pCue : cues) {
            count += pCue->getHotCue() != Cue::kNoHotCue || pCue->getType() == CueType::Memory;
        }
        return count;
    }

    Result import() const {
        const auto pTrack = track();
        return m_history.importTrack(pTrack.get(), m_analysis, 0);
    }

    const ImportHistory m_history;
    rekordbox::Analysis m_analysis;
};

TEST_F(RekordboxImportHistoryTest, UpdatesUneditedTracks) {
    EXPECT_EQ(import(), Result::Imported);
    ASSERT_EQ(cueCount(*track()), 3);
    EXPECT_EQ(import(), Result::Unchanged);

    // A hot cue was removed and the grid moved
    m_analysis.cues.erase(m_analysis.cues.begin() + 1);
    m_analysis.beatMillis = {20.3, 520.7, 1020.1, 1520.9};
    EXPECT_EQ(import(), Result::Updated);
    EXPECT_EQ(cueCount(*track()), 2);
    EXPECT_FALSE(track()->findHotcueByIndex(1));
    const auto pTrack = track();
    EXPECT_NEAR(pTrack->getBeats()->firstBeat().value(),
            20.3 * pTrack->getSampleRate() / 1000,
            1);
}

TEST_F(RekordboxImportHistoryTest, KeepsEdits) {
    EXPECT_EQ(import(), Result::Imported);
    track()->findHotcueByIndex(0)->setLabel(QStringLiteral("Mine"));
    // Nothing to do, so this isn't reported
    EXPECT_EQ(import(), Result::Unchanged);

    m_analysis.cues.push_back(makeCue(400, 2));
    m_analysis.beatMillis = {20, 520, 1020, 1520};
    EXPECT_EQ(import(), Result::KeptEdited);
    EXPECT_EQ(cueCount(*track()), 3);
    EXPECT_EQ(track()->findHotcueByIndex(0)->getLabel(), "Mine");
    // The beat grid was not edited
    const auto pTrack = track();
    EXPECT_NEAR(pTrack->getBeats()->firstBeat().value(),
            20 * pTrack->getSampleRate() / 1000,
            1);

    // Still edited in the next import
    m_analysis.cues.push_back(makeCue(500, 3));
    EXPECT_EQ(import(), Result::KeptEdited);
    EXPECT_EQ(cueCount(*track()), 3);
}

TEST_F(RekordboxImportHistoryTest, KeepsCuesFromBeforeTheFirstImport) {
    track()->createAndAddCue(
            CueType::HotCue, 5, audio::FramePos(1000), audio::kInvalidFramePos);
    EXPECT_EQ(import(), Result::Imported);
    // Only the memory cue was missing
    EXPECT_EQ(cueCount(*track()), 2);

    m_analysis.cues.push_back(makeCue(400, 2));
    EXPECT_EQ(import(), Result::KeptEdited);
    EXPECT_EQ(cueCount(*track()), 2);
    EXPECT_TRUE(track()->findHotcueByIndex(5));
}

TEST_F(RekordboxImportHistoryTest, Playlists) {
    const TrackId a = track()->getId();
    const TrackId b = track(QStringLiteral("cover-test-øé~ł€˚-png.mp3"))->getId();
    const TrackId c = track(QStringLiteral("cover-test-øé~ł€˚-jpg.mp3"))->getId();
    ASSERT_TRUE(a.isValid() && b.isValid() && c.isValid());
    auto& playlistDao = internalCollection()->getPlaylistDAO();
    const auto import = [&](const QList<TrackId>& trackIds) {
        return m_history.importPlaylist(&playlistDao,
                QStringLiteral("usb-->Set"),
                QStringLiteral("Set"),
                trackIds);
    };
    // Not from rekordbox
    const int ownId = playlistDao.createPlaylist(QStringLiteral("Set"));

    EXPECT_EQ(import({}), Result::Unchanged);
    EXPECT_EQ(import({a, b, a}), Result::Imported);
    const int id = playlistDao.getPlaylistIdFromName(QStringLiteral("Set(2)"));
    ASSERT_NE(id, kInvalidPlaylistId);
    EXPECT_EQ(import({a, b, a}), Result::Unchanged);

    playlistDao.renamePlaylist(id, QStringLiteral("Renamed"));
    EXPECT_EQ(import({c, a}), Result::Updated);
    EXPECT_EQ(playlistDao.getTrackIdsInPlaylistOrder(id), (QList<TrackId>{c, a}));
    EXPECT_EQ(playlistDao.getPlaylistName(id), "Renamed");

    playlistDao.appendTrackToPlaylist(b, id);
    EXPECT_EQ(import({c}), Result::KeptEdited);
    EXPECT_EQ(playlistDao.getTrackIdsInPlaylistOrder(id), (QList<TrackId>{c, a, b}));

    playlistDao.deletePlaylist(id);
    EXPECT_EQ(import({c}), Result::Imported);
    EXPECT_TRUE(playlistDao.getTrackIds(ownId).isEmpty());
}

} // namespace
