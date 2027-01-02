#include <gtest/gtest.h>

#include <QSqlQuery>
#include <QtEndian>

#include "library/rekordbox/rekordboxanlzreader.h"
#include "library/rekordbox/rekordboximporter.h"
#include "library/treeitem.h"
#include "test/mixxxdbtest.h"
#include "track/beats.h"
#include "track/cue.h"
#include "track/track.h"
#include "util/color/predefinedcolorpalettes.h"

using namespace mixxx;

namespace {

constexpr int kMemoryCues = 0;
constexpr int kHotCues = 1;

template<typename T>
QByteArray be(T value) {
    QByteArray bytes(sizeof(T), 0);
    qToBigEndian(value, bytes.data());
    return bytes;
}

QByteArray u32(quint32 value) {
    return be(value);
}

QByteArray u16(quint16 value) {
    return be(value);
}

QByteArray section(const char* tag, const QByteArray& header, const QByteArray& body) {
    return QByteArray(tag) + u32(static_cast<quint32>(12 + header.size())) +
            u32(static_cast<quint32>(12 + header.size() + body.size())) + header + body;
}

QByteArray anlzFile(const QByteArray& sections) {
    return QByteArray("PMAI") + u32(28) + u32(static_cast<quint32>(28 + sections.size())) +
            QByteArray(16, 0) + sections;
}

QByteArray beatGrid(qint16 offset, const std::vector<quint32>& beats) {
    QByteArray body;
    for (const quint32 beat : beats) {
        body += u16(1) + u16(12000) + u32(beat);
    }
    return section("PQTZ",
            u32(0) + u16(8) + u16(static_cast<quint16>(offset)) +
                    u32(static_cast<quint32>(beats.size())),
            body);
}

QByteArray basicCue(quint32 slot, quint32 start, quint32 end = 0, quint32 status = 0) {
    return QByteArray("PCPT") + u32(28) + u32(56) + u32(slot) + u32(status) +
            u32(0x10000) + u16(0xFFFF) + u16(0xFFFF) +
            QByteArray(1, end ? 2 : 1) + QByteArray(3, 0) + u32(start) +
            u32(end) + QByteArray(16, 0);
}

QByteArray basicCues(int type, const QList<QByteArray>& cues) {
    return section("PCOB",
            u32(type) + u16(0) + u16(static_cast<quint16>(cues.size())) + u32(0),
            cues.join());
}

/// `tail` starts with the length of the comment. It may be empty.
QByteArray extendedCue(quint32 slot,
        quint32 start,
        quint8 colorId,
        const QByteArray& tail,
        quint32 end = 0) {
    return QByteArray("PCP2") + u32(16) + u32(static_cast<quint32>(40 + tail.size())) + u32(slot) +
            QByteArray(1, end ? 2 : 1) + QByteArray(3, 0) + u32(start) + u32(end) +
            QByteArray(1, static_cast<char>(colorId)) + QByteArray(7, 0) +
            u16(0) + u16(0) + tail;
}

QByteArray extendedCues(int type, const QList<QByteArray>& cues) {
    return section("PCO2",
            u32(type) + u16(static_cast<quint16>(cues.size())) + u16(0),
            cues.join());
}

TrackPointer newTrack() {
    auto pTrack = Track::newTemporary();
    pTrack->setAudioProperties(audio::ChannelCount(2),
            audio::SampleRate(44100),
            audio::Bitrate(),
            mixxx::Duration::fromSeconds(300));
    return pTrack;
}

CuePointer findHotCue(const TrackPointer& pTrack, int index) {
    const auto cues = pTrack->getCuePoints();
    for (const auto& pCue : cues) {
        if (pCue->getHotCue() == index) {
            return pCue;
        }
    }
    return {};
}

TEST(RekordboxAnlzReaderTest, BeatGridOffsetIsSigned) {
    const auto analysis = rekordbox::readAnlz(
            anlzFile(beatGrid(-250, {1000, 1500})), {});
    EXPECT_EQ(analysis.beatMillis, (std::vector<double>{750, 1250}));
}

TEST(RekordboxAnlzReaderTest, ExtWithoutCuesKeepsDatCues) {
    const auto dat = anlzFile(basicCues(kHotCues, {basicCue(1, 100), basicCue(2, 200, 400)}) +
            basicCues(kMemoryCues, {basicCue(0, 50)}));
    const auto ext = anlzFile(extendedCues(kHotCues, {}) + extendedCues(kMemoryCues, {}));

    const auto analysis = rekordbox::readAnlz(dat, ext);
    ASSERT_EQ(analysis.cues.size(), 3u);
    EXPECT_EQ(analysis.cues[0].hotCueIndex, 0);
    EXPECT_EQ(analysis.cues[1].hotCueIndex, 1);
    EXPECT_EQ(analysis.cues[1].endMillis, 400);
    EXPECT_EQ(analysis.cues[2].hotCueIndex, std::nullopt);
    EXPECT_EQ(analysis.cues[2].startMillis, 50);
}

TEST(RekordboxAnlzReaderTest, ExtendedCuesReplaceBasicCues) {
    const auto dat = anlzFile(basicCues(kHotCues, {basicCue(1, 100)}) +
            basicCues(kMemoryCues, {basicCue(0, 50)}));
    const QByteArray label("\0A\0\0", 4);
    const auto ext = anlzFile(
            extendedCues(kHotCues,
                    {extendedCue(1, 100, 0, u32(4) + label + QByteArray("\x01\x10\x20\x30", 4)),
                            extendedCue(4, 900, 0, u32(0)),
                            extendedCue(5, 950, 0, {})}) +
            extendedCues(kMemoryCues, {extendedCue(0, 50, 5, u32(4) + label)}));

    const auto analysis = rekordbox::readAnlz(dat, ext);
    ASSERT_EQ(analysis.cues.size(), 4u);
    EXPECT_EQ(analysis.cues[0].label, "A");
    EXPECT_EQ(analysis.cues[0].color, RgbColor::optional(0x102030));
    // An empty label and missing color bytes
    EXPECT_EQ(analysis.cues[1].label, QString());
    EXPECT_EQ(analysis.cues[1].color, RgbColor::nullopt());
    EXPECT_EQ(analysis.cues[2].hotCueIndex, 4);
    EXPECT_EQ(analysis.cues[2].color, RgbColor::nullopt());
    EXPECT_EQ(analysis.cues[3].color, rekordbox::colorFromId(5));
}

TEST(RekordboxAnlzReaderTest, ActiveLoops) {
    // Only the basic cues contain the status, only the extended ones the label
    constexpr quint32 kActive = 4;
    const auto dat = anlzFile(
            basicCues(kHotCues, {basicCue(1, 100, 200, kActive), basicCue(2, 300, 400)}) +
            basicCues(kMemoryCues,
                    {basicCue(0, 500, 600), basicCue(0, 700, 800, kActive)}));
    const auto ext = anlzFile(
            extendedCues(kHotCues,
                    {extendedCue(1, 100, 0, u32(0), 200), extendedCue(2, 300, 0, u32(0), 400)}) +
            extendedCues(kMemoryCues,
                    {extendedCue(0, 700, 0, u32(0), 800), extendedCue(0, 500, 0, u32(0), 600)}));

    for (const auto& extended : {QByteArray(), ext}) {
        const auto cues = rekordbox::readAnlz(dat, extended).cues;
        ASSERT_EQ(cues.size(), 4u);
        EXPECT_TRUE(cues[0].isActiveLoop);
        EXPECT_FALSE(cues[1].isActiveLoop);
        EXPECT_FALSE(cues[2].isActiveLoop);
        EXPECT_TRUE(cues[3].isActiveLoop);
    }
}

TEST(RekordboxAnlzReaderTest, MalformedDataThrows) {
    EXPECT_ANY_THROW(rekordbox::readAnlz("not an ANLZ file", {}));
    const auto dat = anlzFile(beatGrid(0, {1000, 1500}));
    EXPECT_ANY_THROW(rekordbox::readAnlz(dat.chopped(3), {}));
}

rekordbox::Cue makeCue(double startMillis,
        std::optional<double> endMillis = std::nullopt,
        std::optional<int> hotCueIndex = std::nullopt) {
    rekordbox::Cue cue;
    cue.startMillis = startMillis;
    cue.endMillis = endMillis;
    cue.hotCueIndex = hotCueIndex;
    return cue;
}

QList<CuePointer> findMemoryCues(const TrackPointer& pTrack) {
    QList<CuePointer> memoryCues;
    const auto cues = pTrack->getCuePoints();
    for (const auto& pCue : cues) {
        if (pCue->getType() == CueType::Memory) {
            memoryCues.append(pCue);
        }
    }
    return memoryCues;
}

audio::FramePos atMillis(double millis) {
    return audio::FramePos(44.1 * millis);
}

TEST(RekordboxApplyAnalysisTest, MemoryCues) {
    rekordbox::Analysis analysis;
    analysis.beatMillis = {5, 10, 510, 1010};
    analysis.cues = {makeCue(1000, 2000, 2), makeCue(300, 400), makeCue(3000), makeCue(500)};
    analysis.cues[0].isActiveLoop = true;
    analysis.cues[1].isActiveLoop = true;
    analysis.cues[2].label = QStringLiteral("Drop");
    analysis.cues[2].color = rekordbox::colorFromId(5);

    const auto pTrack = newTrack();
    rekordbox::applyAnalysis(pTrack.get(), analysis, 100);

    // The first one that is not a loop
    EXPECT_EQ(pTrack->getMainCuePosition(), atMillis(400));
    const auto pLoop = findHotCue(pTrack, 2);
    ASSERT_TRUE(pLoop);
    EXPECT_EQ(pLoop->getType(), CueType::Loop);
    EXPECT_EQ(pLoop->getPosition(), atMillis(900));
    EXPECT_EQ(pLoop->getEndPosition(), atMillis(1900));
    EXPECT_TRUE(pLoop->isActiveLoop());
    EXPECT_FALSE(findHotCue(pTrack, 3));

    const auto memoryCues = findMemoryCues(pTrack);
    ASSERT_EQ(memoryCues.size(), 3);
    EXPECT_EQ(memoryCues[0]->getPosition(), atMillis(200));
    EXPECT_EQ(memoryCues[0]->getEndPosition(), atMillis(300));
    EXPECT_EQ(memoryCues[0]->getColor(), PredefinedColorPalettes::kDefaultMemoryCueColor);
    EXPECT_TRUE(memoryCues[0]->isActiveLoop());
    EXPECT_FALSE(memoryCues[1]->isActiveLoop());
    EXPECT_EQ(memoryCues[1]->getPosition(), atMillis(2900));
    EXPECT_FALSE(memoryCues[1]->getEndPosition().isValid());
    EXPECT_EQ(memoryCues[1]->getLabel(), "Drop");
    EXPECT_EQ(memoryCues[1]->getColor(), *rekordbox::colorFromId(5));
    EXPECT_EQ(memoryCues[2]->getPosition(), atMillis(400));
    // The first two beats fall together at the start of the track
    ASSERT_TRUE(pTrack->getBeats());

    // Removing the temporary loop must not affect memory loops
    pTrack->removeTempLoopCue();
    EXPECT_EQ(findMemoryCues(pTrack).size(), 3);
}

TEST(RekordboxApplyAnalysisTest, RepeatedImport) {
    rekordbox::Analysis analysis;
    analysis.cues = {makeCue(500), makeCue(500, 900), makeCue(3000)};
    const auto pTrack = newTrack();
    rekordbox::applyAnalysis(pTrack.get(), analysis, 0);
    pTrack->setMainCuePosition(atMillis(700));

    analysis.cues[2].label = QStringLiteral("Drop");
    rekordbox::applyAnalysis(pTrack.get(), analysis, 0);
    const auto memoryCues = findMemoryCues(pTrack);
    ASSERT_EQ(memoryCues.size(), 3);
    EXPECT_EQ(memoryCues[0]->getPosition(), atMillis(500));
    EXPECT_EQ(memoryCues[2]->getLabel(), "Drop");
    EXPECT_EQ(pTrack->getMainCuePosition(), atMillis(700));

    // A source without memory cues keeps them
    rekordbox::applyAnalysis(pTrack.get(), {}, 0);
    EXPECT_EQ(findMemoryCues(pTrack).size(), 3);
}

TEST(RekordboxApplyAnalysisTest, MainCueAtFirstSound) {
    rekordbox::Analysis analysis;
    analysis.cues = {makeCue(500)};
    const auto pTrack = newTrack();
    pTrack->createAndAddCue(CueType::N60dBSound, Cue::kNoHotCue, atMillis(20), atMillis(5000));

    // Moved to the start by the user
    pTrack->setMainCuePosition(audio::kStartFramePos);
    rekordbox::applyAnalysis(pTrack.get(), analysis, 0);
    EXPECT_EQ(pTrack->getMainCuePosition(), audio::kStartFramePos);

    pTrack->setMainCuePosition(atMillis(20));
    rekordbox::applyAnalysis(pTrack.get(), analysis, 0);
    EXPECT_EQ(pTrack->getMainCuePosition(), atMillis(500));
}

class RekordboxImporterTest : public MixxxDbTest {
  protected:
    RekordboxImporterTest()
            : m_database(dbConnection()),
              m_root("Root") {
        EXPECT_TRUE(rekordbox::recreateTables(m_database));
    }

    QStringList playlistTitles(const QString& path) const {
        QSqlQuery query(m_database);
        query.prepare(
                "SELECT l.title FROM rekordbox_playlist_tracks t "
                "JOIN rekordbox_playlists p ON p.id=t.playlist_id "
                "LEFT JOIN rekordbox_library l ON l.id=t.track_id "
                "WHERE p.name=:name ORDER BY t.position");
        query.bindValue(":name", path);
        EXPECT_TRUE(query.exec());
        QStringList titles;
        while (query.next()) {
            titles << query.value(0).toString();
        }
        return titles;
    }

    int countRows(const QString& table) const {
        QSqlQuery query("SELECT count(*) FROM " + table, m_database);
        return query.next() ? query.value(0).toInt() : -1;
    }

    static rekordbox::Library makeLibrary() {
        rekordbox::Library library;
        for (int id : {10, 20}) {
            rekordbox::Track track;
            track.id = id;
            track.title = QString::number(id);
            track.location = QStringLiteral("/stick/%1.mp3").arg(id);
            library.tracks.push_back(track);
        }
        library.playlists = {
                {1, 0, 7, true, "Folder", {}},
                {2, 1, 9, false, "Same", {20, 99, 10, 20}},
                {3, 1, 4, false, "Same", {10}},
                {4, 1234, 0, false, "Orphan", {}},
                {5, 0, 8, true, "Empty", {}},
        };
        return library;
    }

    const QSqlDatabase m_database;
    TreeItem m_root;
};

TEST_F(RekordboxImporterTest, PlaylistTree) {
    ASSERT_TRUE(rekordbox::importLibrary(
            m_database, makeLibrary(), "/stick", "marker", &m_root));

    EXPECT_EQ(playlistTitles("/stick"), QStringList({"10", "20"}));
    ASSERT_EQ(m_root.childRows(), 3);
    EXPECT_EQ(m_root.child(0)->getLabel(), "Orphan");
    TreeItem* pFolder = m_root.child(1);
    EXPECT_EQ(pFolder->getLabel(), "Folder");
    ASSERT_EQ(pFolder->childRows(), 2);

    // Ordered by the sparse sort order. Playlists with the same name are
    // kept apart.
    const auto first = pFolder->child(0)->getData().toStringList();
    const auto second = pFolder->child(1)->getData().toStringList();
    EXPECT_EQ(pFolder->child(1)->getLabel(), "Same");
    EXPECT_EQ(playlistTitles(first[0]), QStringList({"10"}));
    // The unknown track is dropped, the repeated one isn't
    EXPECT_EQ(playlistTitles(second[0]), QStringList({"20", "10", "20"}));
    EXPECT_EQ(second[1], "marker");
}

TEST_F(RekordboxImporterTest, CyclicFoldersTerminate) {
    rekordbox::Library library;
    library.playlists = {
            {1, 0, 0, true, "A", {}},
            {1, 1, 0, true, "A", {}},
    };
    EXPECT_TRUE(rekordbox::importLibrary(m_database, library, "/stick", "marker", &m_root));
}

TEST_F(RekordboxImporterTest, ClearLibraryKeepsOtherDevices) {
    TreeItem otherRoot("Other");
    ASSERT_TRUE(rekordbox::importLibrary(
            m_database, makeLibrary(), "/stick", "marker", &m_root));
    ASSERT_TRUE(rekordbox::importLibrary(
            m_database, makeLibrary(), "/stick2", "marker", &otherRoot));

    rekordbox::clearLibrary(m_database, "/stick");
    EXPECT_EQ(countRows("rekordbox_library"), 2);
    EXPECT_EQ(countRows("rekordbox_playlists"), 6);
    EXPECT_EQ(playlistTitles("/stick2"), QStringList({"10", "20"}));

    // The device can be loaded again
    TreeItem newRoot("New");
    EXPECT_TRUE(rekordbox::importLibrary(
            m_database, makeLibrary(), "/stick", "marker", &newRoot));
}

} // namespace
