#include <gtest/gtest.h>

#include <QBuffer>

#include "library/rekordbox/rekordboximporter.h"
#include "library/rekordbox/rekordboxxmlreader.h"
#include "library/rekordbox/rekordboxxmlwriter.h"
#include "library/treeitem.h"
#include "test/mixxxdbtest.h"
#include "track/beats.h"
#include "track/cue.h"
#include "track/track.h"

using namespace mixxx;

namespace {

const QByteArray kXml = R"(<?xml version="1.0" encoding="UTF-8"?>
<DJ_PLAYLISTS Version="1.0.0">
  <PRODUCT Name="rekordbox" Version="7.0.0" Company="AlphaTheta"/>
  <COLLECTION Entries="2">
    <TRACK TrackID="17" Name="Caf&#233; &amp; Bar" Artist="Someone" Album="Album" Genre="House"
           TotalTime="10" TrackNumber="3" Year="2021" AverageBpm="120.00" BitRate="320"
           Comments="A comment" Rating="204" Colour="0xFF007F" Tonality="Abm"
           Location="file://localhost/Users/me/Music/Caf%C3%A9%20%26%20Bar.mp3">
      <TEMPO Inizio="0.500" Bpm="120.00" Metro="4/4" Battito="1"/>
      <TEMPO Inizio="4.600" Bpm="60.00" Metro="4/4" Battito="1"/>
      <POSITION_MARK Name="Drop" Type="0" Start="2.000" Num="2" Red="40" Green="226" Blue="20"/>
      <POSITION_MARK Name="" Type="0" Start="0.500" Num="-1"/>
      <POSITION_MARK Name="Loop" Type="4" Start="3.000" End="5.000" Num="0"/>
      <POSITION_MARK Name="Fade" Type="1" Start="1.000" Num="-1"/>
    </TRACK>
    <TRACK TrackID="18" Name="Second" Location="file://localhost/C:/Music/b.flac"/>
  </COLLECTION>
  <PLAYLISTS>
    <NODE Type="0" Name="ROOT" Count="2">
      <NODE Name="Folder" Type="0" Count="1">
        <NODE Name="By location" Type="1" KeyType="1" Entries="2">
          <TRACK Key="file://localhost/C:/Music/b.flac"/>
          <TRACK Key="file://localhost/C:/Music/unknown.flac"/>
        </NODE>
      </NODE>
      <NODE Name="By id" Type="1" KeyType="0" Entries="2">
        <TRACK Key="18"/>
        <TRACK Key="17"/>
      </NODE>
    </NODE>
  </PLAYLISTS>
</DJ_PLAYLISTS>
)";

constexpr int kSampleRate = 8000;

audio::FramePos atMillis(int millis) {
    return audio::FramePos(millis * kSampleRate / 1000);
}

rekordbox::Library readXml(QByteArray xml) {
    QBuffer buffer(&xml);
    buffer.open(QIODevice::ReadOnly);
    return rekordbox::readXml(&buffer);
}

TEST(RekordboxXmlReaderTest, Tracks) {
    const auto library = readXml(kXml);
    ASSERT_EQ(2u, library.tracks.size());
    const auto& track = library.tracks[0];
    EXPECT_EQ(17, track.id);
    EXPECT_EQ(QString::fromUtf8("Café & Bar"), track.title);
    EXPECT_EQ(QString::fromUtf8("/Users/me/Music/Café & Bar.mp3"), track.location);
    EXPECT_EQ(4, track.rating);
    EXPECT_EQ(QStringLiteral("Abm"), track.key);
    EXPECT_EQ(RgbColor::optional(0xFF007F), track.color);
    EXPECT_EQ(QStringLiteral("C:/Music/b.flac"), library.tracks[1].location);

    ASSERT_TRUE(track.analysis);
    const auto& cues = track.analysis->cues;
    ASSERT_EQ(3u, cues.size()); // The fade-in mark is ignored
    EXPECT_FALSE(cues[0].hotCueIndex);
    EXPECT_EQ(2, cues[1].hotCueIndex);
    EXPECT_EQ(QStringLiteral("Drop"), cues[1].label);
    EXPECT_EQ(RgbColor::optional(0x28E214), cues[1].color);
    EXPECT_EQ(0, cues[2].hotCueIndex);
    EXPECT_EQ(5000, cues[2].endMillis);
}

TEST(RekordboxXmlReaderTest, Playlists) {
    const auto library = readXml(kXml);
    ASSERT_EQ(3u, library.playlists.size());
    EXPECT_TRUE(library.playlists[0].isFolder);
    EXPECT_EQ(library.playlists[0].id, library.playlists[1].parentId);
    EXPECT_EQ(18, library.playlists[1].trackIds.at(0));
    EXPECT_EQ(0, library.playlists[2].parentId);
    EXPECT_EQ((std::vector<qint64>{18, 17}), library.playlists[2].trackIds);
}

TEST(RekordboxXmlReaderTest, InvalidFilesThrow) {
    EXPECT_THROW(readXml("<html/>"), std::runtime_error);
    EXPECT_THROW(readXml("not XML"), std::runtime_error);
    EXPECT_THROW(readXml(kXml.left(kXml.size() / 2)), std::runtime_error);
}

class RekordboxXmlImportTest : public MixxxDbTest {
  protected:
    RekordboxXmlImportTest()
            : MixxxDbTest(true) {
    }

    TrackPointer importFirstTrack(const rekordbox::Library& library) {
        const auto database = dbConnection();
        const QString path = QStringLiteral("/tmp/rekordbox.xml");
        TreeItem* pItem = m_rootItem.appendChild(path);
        EXPECT_TRUE(rekordbox::recreateTables(database));
        EXPECT_TRUE(rekordbox::importLibrary(
                database, library, path, QStringLiteral("playlist"), pItem));
        const auto importedTrack = rekordbox::loadImportedTrack(database, 1);
        EXPECT_EQ(path, importedTrack.rootPath);
        EXPECT_TRUE(importedTrack.analysis);

        auto pTrack = Track::newTemporary();
        pTrack->setAudioProperties(audio::ChannelCount(2),
                audio::SampleRate(kSampleRate),
                audio::Bitrate(),
                mixxx::Duration::fromSeconds(10));
        rekordbox::applyAnalysis(pTrack.get(), *importedTrack.analysis, 0);
        return pTrack;
    }

  private:
    TreeItem m_rootItem{QStringLiteral("Root")};
};

TEST_F(RekordboxXmlImportTest, TempoChange) {
    const auto pTrack = importFirstTrack(readXml(kXml));
    const auto pBeats = pTrack->getBeats();
    ASSERT_TRUE(pBeats);
    // Every 500 ms up to 4500, which is replaced by the marker at 4600
    EXPECT_EQ(atMillis(500), pBeats->findNextBeat(atMillis(100)));
    EXPECT_EQ(atMillis(4000), pBeats->findNextBeat(atMillis(3900)));
    EXPECT_EQ(atMillis(4600), pBeats->findNextBeat(atMillis(4100)));
    EXPECT_EQ(atMillis(5600), pBeats->findNextBeat(atMillis(4700)));

    EXPECT_EQ(atMillis(500), pTrack->getMainCuePosition());
    const CuePointer pLoop = pTrack->findHotcueByIndex(0);
    ASSERT_TRUE(pLoop);
    EXPECT_EQ(CueType::Loop, pLoop->getType());
    EXPECT_EQ(atMillis(5000), pLoop->getEndPosition());
    const CuePointer pHotCue = pTrack->findHotcueByIndex(2);
    ASSERT_TRUE(pHotCue);
    EXPECT_EQ(QStringLiteral("Drop"), pHotCue->getLabel());
    const CuePointer pMemoryCue = pTrack->findCueByType(CueType::Memory);
    ASSERT_TRUE(pMemoryCue);
    EXPECT_EQ(atMillis(500), pMemoryCue->getPosition());
}

TEST_F(RekordboxXmlImportTest, ConstantTempo) {
    auto library = readXml(kXml);
    library.tracks[0].analysis->tempoMarkers.pop_back();
    const auto pBeats = importFirstTrack(library)->getBeats();
    ASSERT_TRUE(pBeats);
    EXPECT_TRUE(pBeats->hasConstantTempo());
    EXPECT_EQ(atMillis(4500), pBeats->findNextBeat(atMillis(4100)));

    // Between two samples
    library.tracks[0].analysis->tempoMarkers[0].startMillis += 0.3;
    const auto position = importFirstTrack(library)->getBeats()->findNextBeat(atMillis(4100));
    EXPECT_NEAR(position.value(), 4500.3 * kSampleRate / 1000, 1);
}

TEST(RekordboxXmlWriterTest, RoundTrip) {
    auto library = readXml(kXml);
    library.tracks[0].comment = QStringLiteral("a\u0001<b>\"c\"");
    QByteArray xml;
    QBuffer buffer(&xml);
    ASSERT_TRUE(buffer.open(QIODevice::WriteOnly));
    rekordbox::writeXml(&buffer, library);
    buffer.close();

    const auto result = readXml(xml);
    ASSERT_EQ(library.tracks.size(), result.tracks.size());
    const auto& track = library.tracks[0];
    const auto& read = result.tracks[0];
    EXPECT_EQ(track.id, read.id);
    EXPECT_EQ(track.title, read.title);
    EXPECT_EQ(track.artist, read.artist);
    EXPECT_EQ(track.album, read.album);
    EXPECT_EQ(track.genre, read.genre);
    EXPECT_EQ(QStringLiteral("a<b>\"c\""), read.comment);
    EXPECT_EQ(track.key, read.key);
    EXPECT_EQ(track.year, read.year);
    EXPECT_EQ(track.trackNumber, read.trackNumber);
    EXPECT_EQ(track.durationSeconds, read.durationSeconds);
    EXPECT_EQ(track.bitrate, read.bitrate);
    EXPECT_EQ(track.rating, read.rating);
    EXPECT_EQ(track.bpm, read.bpm);
    EXPECT_EQ(track.color, read.color);
    EXPECT_EQ(track.location, read.location);
    EXPECT_EQ(library.tracks[1].location, result.tracks[1].location);

    ASSERT_TRUE(read.analysis);
    ASSERT_EQ(2u, read.analysis->tempoMarkers.size());
    EXPECT_EQ(4600, read.analysis->tempoMarkers[1].startMillis);
    EXPECT_EQ(60, read.analysis->tempoMarkers[1].bpm);
    ASSERT_EQ(track.analysis->cues.size(), read.analysis->cues.size());
    for (std::size_t i = 0; i < track.analysis->cues.size(); ++i) {
        const auto& cue = track.analysis->cues[i];
        const auto& readCue = read.analysis->cues[i];
        EXPECT_EQ(cue.hotCueIndex, readCue.hotCueIndex);
        EXPECT_EQ(cue.startMillis, readCue.startMillis);
        EXPECT_EQ(cue.endMillis, readCue.endMillis);
        EXPECT_EQ(cue.label, readCue.label);
        EXPECT_EQ(cue.color, readCue.color);
    }

    ASSERT_EQ(library.playlists.size(), result.playlists.size());
    for (std::size_t i = 0; i < library.playlists.size(); ++i) {
        EXPECT_EQ(library.playlists[i].name, result.playlists[i].name);
        EXPECT_EQ(library.playlists[i].isFolder, result.playlists[i].isFolder);
        EXPECT_EQ(library.playlists[i].parentId, result.playlists[i].parentId);
        EXPECT_EQ(library.playlists[i].trackIds, result.playlists[i].trackIds);
    }
}

} // namespace
