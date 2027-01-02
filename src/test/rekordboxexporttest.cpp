#include <gtest/gtest.h>

#include <QEventLoop>
#include <QFile>
#include <QTemporaryDir>

#include "library/export/rekordboxexportjob.h"
#include "library/rekordbox/rekordboxanlzreader.h"
#include "library/rekordbox/rekordboxconverter.h"
#include "library/rekordbox/rekordboxdevicewriter.h"
#include "library/rekordbox/rekordboximporter.h"
#include "library/rekordbox/rekordboxpdbreader.h"
#include "library/rekordbox/rekordboxxmlreader.h"
#include "test/librarytest.h"
#include "track/beats.h"
#include "track/cue.h"
#include "track/track.h"
#include "util/color/predefinedcolorpalettes.h"
#include "waveform/waveform.h"

using namespace mixxx;

namespace {

constexpr auto kSampleRate = audio::SampleRate(44100);

const QString kPdbPath = QStringLiteral("PIONEER/rekordbox/export.pdb");

QByteArray readFile(const QString& path) {
    QFile file(path);
    EXPECT_TRUE(file.open(QIODevice::ReadOnly)) << qPrintable(path);
    return file.readAll();
}

void writeFile(const QString& path, const QByteArray& content) {
    QDir().mkpath(QFileInfo(path).path());
    QFile file(path);
    EXPECT_TRUE(file.open(QIODevice::WriteOnly));
    EXPECT_EQ(content.size(), file.write(content));
}

TrackPointer makeTrack() {
    auto pTrack = Track::newTemporary(FileAccess(FileInfo(QStringLiteral("/music/a.mp3"))));
    pTrack->setAudioProperties(audio::ChannelCount(2),
            kSampleRate,
            audio::Bitrate(320),
            mixxx::Duration::fromSeconds(10));
    return pTrack;
}

TEST(RekordboxConverterTest, MemoryCues) {
    const auto pTrack = makeTrack();
    const auto addCue = [&](CueType type, int index, double start, double end = 0) {
        return pTrack->createAndAddCue(type,
                index,
                audio::FramePos(start),
                end > 0 ? audio::FramePos(end) : audio::kInvalidFramePos,
                PredefinedColorPalettes::kDefaultMemoryCueColor);
    };
    pTrack->setMainCuePosition(audio::FramePos(44100));
    addCue(CueType::Loop, Cue::kNoHotCue, 100, 200);
    addCue(CueType::HotCue, 20, 300);
    addCue(CueType::HotCue, 21, 400);
    for (int i = 1; i < 9; ++i) {
        addCue(CueType::Memory, Cue::kNoHotCue, i * 44100);
    }
    const auto pLoop = addCue(CueType::Memory, Cue::kNoHotCue, 22050, 44100);
    pLoop->setLabel(QStringLiteral("Loop"));
    pLoop->setActiveLoop(true);
    pLoop->setColor(*rekordbox::colorFromId(7));

    const auto cues = rekordbox::convertTrack(*pTrack, 0).analysis->cues;
    EXPECT_EQ(1,
            std::count_if(cues.cbegin(), cues.cend(), [](const auto& cue) {
                return cue.isActiveLoop && cue.label == QStringLiteral("Loop");
            }));
    // 9 memory cues leave room for one of the hot cues. The main cue and the
    // temporary loop are not exported.
    ASSERT_EQ(10u, cues.size());
    EXPECT_NEAR(300 / 44.1, cues[0].startMillis, 0.001);
    EXPECT_EQ("Loop", cues[1].label);
    EXPECT_EQ(rekordbox::colorFromId(7), cues[1].color);
    EXPECT_DOUBLE_EQ(1000, cues[1].endMillis.value_or(0));
    for (int i = 1; i < 9; ++i) {
        EXPECT_FALSE(cues[i + 1].hotCueIndex);
        EXPECT_FALSE(cues[i + 1].color);
        EXPECT_DOUBLE_EQ(i * 1000, cues[i + 1].startMillis);
    }

    // The import restores the same memory cues
    const auto pImported = makeTrack();
    rekordbox::applyAnalysis(pImported.get(), {{}, {}, cues}, 0);
    const auto exportedAgain = rekordbox::convertTrack(*pImported, 0).analysis->cues;
    ASSERT_EQ(cues.size(), exportedAgain.size());
    for (std::size_t i = 0; i < cues.size(); ++i) {
        EXPECT_NEAR(cues[i].startMillis, exportedAgain[i].startMillis, 0.001);
        EXPECT_EQ(cues[i].endMillis.has_value(), exportedAgain[i].endMillis.has_value());
        EXPECT_EQ(cues[i].label, exportedAgain[i].label);
    }
}

TEST(RekordboxConverterTest, MainCueAtDefault) {
    const auto pTrack = makeTrack();
    pTrack->createAndAddCue(CueType::N60dBSound,
            Cue::kNoHotCue,
            audio::FramePos(500),
            audio::FramePos(44100));
    pTrack->setMainCuePosition(audio::FramePos(500));
    EXPECT_TRUE(rekordbox::convertTrack(*pTrack, 0).analysis->cues.empty());
    pTrack->setMainCuePosition(audio::FramePos(600));
    EXPECT_EQ(1u, rekordbox::convertTrack(*pTrack, 0).analysis->cues.size());
}

TEST(RekordboxConverterTest, CuesAndBeats) {
    const auto pTrack = makeTrack();
    pTrack->setMainCuePosition(audio::FramePos(44100));
    pTrack->createAndAddCue(CueType::Loop,
            3,
            audio::FramePos(88200),
            audio::FramePos(176400),
            RgbColor(0x112233));
    pTrack->createAndAddCue(CueType::HotCue,
            20,
            audio::FramePos(22050),
            audio::kInvalidFramePos,
            RgbColor(0x445566));
    // One beat every 0.5 seconds, starting at 0.25 seconds
    ASSERT_TRUE(pTrack->trySetBeats(
            Beats::fromConstTempo(kSampleRate, audio::FramePos(11025), Bpm(120))));

    const auto track = rekordbox::convertTrack(*pTrack, 10);
    EXPECT_EQ(120, track.bpm);
    ASSERT_TRUE(track.analysis);
    const auto& cues = track.analysis->cues;
    ASSERT_EQ(3u, cues.size());
    // Beyond the 16 pads, so it becomes a memory cue
    EXPECT_FALSE(cues[0].hotCueIndex);
    EXPECT_DOUBLE_EQ(510, cues[0].startMillis);
    EXPECT_FALSE(cues[1].hotCueIndex);
    EXPECT_DOUBLE_EQ(1010, cues[1].startMillis);
    EXPECT_EQ(3, cues[2].hotCueIndex);
    EXPECT_DOUBLE_EQ(2010, cues[2].startMillis);
    EXPECT_DOUBLE_EQ(4010, cues[2].endMillis.value_or(0));

    const auto beats = rekordbox::convertBeats(*pTrack, 10);
    ASSERT_EQ(20u, beats.size());
    EXPECT_NEAR(260, beats[0].millis, 0.1);
    EXPECT_NEAR(760, beats[1].millis, 0.1);
    EXPECT_NEAR(120, beats[0].bpm, 0.01);
    // The beats at 0.75 and 1.25 seconds are both next to the main cue
    EXPECT_EQ(1, beats[1].numberInBar);
    EXPECT_EQ(4, beats[0].numberInBar);
    EXPECT_EQ(1, beats[5].numberInBar);
}

TEST(RekordboxConverterTest, TempoMarkers) {
    std::vector<rekordbox::GridBeat> beats;
    // Rounding 128.004 BPM to two decimals deviates by 5 ms after 341 beats
    for (int i = 0; i < 300; ++i) {
        beats.push_back({100 + i * 60000 / 128.004, i % 4 + 1, 128.004});
    }
    auto markers = rekordbox::toTempoMarkers(beats);
    ASSERT_EQ(1u, markers.size());
    EXPECT_EQ(100, markers[0].startMillis);
    EXPECT_EQ(128, markers[0].bpm);
    EXPECT_EQ(1, markers[0].numberInBar);

    // The interval after the last beat of the old tempo is already different
    const double start = beats.back().millis;
    beats.back().bpm = 60;
    for (int i = 1; i <= 10; ++i) {
        beats.push_back({start + i * 1000, (299 + i) % 4 + 1, 60});
    }
    markers = rekordbox::toTempoMarkers(beats);
    ASSERT_EQ(2u, markers.size());
    EXPECT_EQ(start + 1000, markers[1].startMillis);
    EXPECT_EQ(60, markers[1].bpm);
    EXPECT_EQ(1, markers[1].numberInBar);
    EXPECT_TRUE(rekordbox::toTempoMarkers({}).empty());
}

TEST(RekordboxConverterTest, Waveform) {
    // 441 frames per second for 2 seconds
    const Waveform waveform(44100, 2 * 44100, 441, -1, 0);
    ASSERT_GT(waveform.getDataSize(), 0);
    const auto columns = rekordbox::convertWaveform(waveform, 44100, 2, 0);
    EXPECT_EQ(300u, columns.size());
    EXPECT_TRUE(rekordbox::convertWaveform(Waveform(), 44100, 2, 0).empty());
}

class RekordboxDeviceWriterTest : public testing::Test {
  protected:
    RekordboxDeviceWriterTest() {
        writeFile(m_source.filePath(QStringLiteral("a.mp3")), "first");
        writeFile(m_source.filePath(QStringLiteral("other/a.mp3")), "second");
    }

    QString devicePath(const QString& path) const {
        return m_device.filePath(path);
    }

    rekordbox::Track makeRecord(qint64 id, const QString& name) const {
        rekordbox::Track track;
        track.id = id;
        track.title = name;
        track.artist = QStringLiteral("AC/DC");
        track.location = m_source.filePath(name);
        return track;
    }

    void exportTracks(const std::vector<rekordbox::Track>& tracks) const {
        rekordbox::DeviceWriter writer(m_device.path());
        std::vector<qint64> ids;
        for (const auto& track : tracks) {
            writer.addTrack(track, {}, {});
            ids.push_back(track.id);
        }
        ids.push_back(999); // not exported
        writer.addPlaylist(QStringLiteral("Set"), ids);
        writer.finish();
    }

    rekordbox::Library readDevice() const {
        return rekordbox::readPdb(readFile(devicePath(kPdbPath)), m_device.path());
    }

    QStringList databaseFiles() const {
        return QDir(devicePath(QStringLiteral("PIONEER/rekordbox"))).entryList(QDir::Files);
    }

    const QTemporaryDir m_source;
    const QTemporaryDir m_device;
};

TEST_F(RekordboxDeviceWriterTest, SameNamesAndRepeatedExport) {
    exportTracks({makeRecord(1, QStringLiteral("a.mp3")),
            makeRecord(2, QStringLiteral("other/a.mp3"))});
    auto library = readDevice();
    ASSERT_EQ(2u, library.tracks.size());
    EXPECT_EQ(devicePath(QStringLiteral("Contents/AC_DC/UnknownAlbum/a.mp3")),
            library.tracks[0].location);
    EXPECT_EQ("first", readFile(library.tracks[0].location));
    EXPECT_EQ("second", readFile(library.tracks[1].location));
    EXPECT_TRUE(QFile::exists(library.tracks[0].analyzePath));
    ASSERT_EQ(1u, library.playlists.size());
    EXPECT_EQ((std::vector<qint64>{1, 2}), library.playlists[0].trackIds);
    EXPECT_FALSE(rekordbox::DeviceWriter::hasForeignLibrary(m_device.path()));

    // The file has changed and the other track is gone
    writeFile(m_source.filePath(QStringLiteral("a.mp3")), "changed");
    exportTracks({makeRecord(1, QStringLiteral("a.mp3"))});
    library = readDevice();
    ASSERT_EQ(1u, library.tracks.size());
    EXPECT_EQ(devicePath(QStringLiteral("Contents/AC_DC/UnknownAlbum/a.mp3")),
            library.tracks[0].location);
    EXPECT_EQ("changed", readFile(library.tracks[0].location));
    EXPECT_EQ((QStringList{QStringLiteral("export.pdb"),
                      QStringLiteral("exportLibrary.db"),
                      QStringLiteral("mixxx-export.json")}),
            databaseFiles());
}

TEST_F(RekordboxDeviceWriterTest, ForeignLibraryIsKept) {
    const QString audioPath = devicePath(QStringLiteral("Contents/AC_DC/UnknownAlbum/a.mp3"));
    writeFile(audioPath, "somebody else's");
    writeFile(devicePath(kPdbPath), "old database");
    writeFile(devicePath(QStringLiteral("PIONEER/rekordbox/exportExt.pdb")), "old extension");
    EXPECT_TRUE(rekordbox::DeviceWriter::hasForeignLibrary(m_device.path()));

    exportTracks({makeRecord(1, QStringLiteral("a.mp3"))});
    EXPECT_EQ("somebody else's", readFile(audioPath));
    const auto library = readDevice();
    ASSERT_EQ(1u, library.tracks.size());
    EXPECT_EQ("first", readFile(library.tracks[0].location));

    QStringList backups = databaseFiles().filter(QStringLiteral(".bak"));
    ASSERT_EQ(2, backups.size());
    EXPECT_EQ("old database",
            readFile(devicePath(QStringLiteral("PIONEER/rekordbox/") +
                    backups.filter(QStringLiteral("export.pdb")).value(0))));
    EXPECT_FALSE(QFile::exists(devicePath(QStringLiteral("PIONEER/rekordbox/exportExt.pdb"))));
    EXPECT_FALSE(rekordbox::DeviceWriter::hasForeignLibrary(m_device.path()));
}

TEST_F(RekordboxDeviceWriterTest, ForeignAnalysisIsKept) {
    exportTracks({makeRecord(1, QStringLiteral("a.mp3"))});
    const QString analyzePath = readDevice().tracks[0].analyzePath;
    // As if rekordbox had exported the same track
    writeFile(analyzePath, "old analysis");
    ASSERT_TRUE(QFile::remove(devicePath(QStringLiteral("PIONEER/rekordbox/mixxx-export.json"))));

    exportTracks({makeRecord(1, QStringLiteral("a.mp3"))});
    EXPECT_EQ(analyzePath, readDevice().tracks[0].analyzePath);
    EXPECT_NE("old analysis", readFile(analyzePath));
    EXPECT_EQ("old analysis", readFile(analyzePath + QStringLiteral(".bak")));
}

TEST_F(RekordboxDeviceWriterTest, OldLibraryRemainsUntilFinished) {
    exportTracks({makeRecord(1, QStringLiteral("a.mp3"))});
    const QByteArray before = readFile(devicePath(kPdbPath));
    {
        rekordbox::DeviceWriter writer(m_device.path());
        writer.addTrack(makeRecord(2, QStringLiteral("other/a.mp3")), {}, {});
        EXPECT_THROW(writer.addTrack(makeRecord(3, QStringLiteral("missing.mp3")), {}, {}),
                std::runtime_error);
    }
    EXPECT_EQ(before, readFile(devicePath(kPdbPath)));
}

class RekordboxExportJobTest : public LibraryTest {
  protected:
    /// Expects that one track is exported
    void runJob(const RekordboxExportRequest& request) {
        RekordboxExportJob job(nullptr, trackCollectionManager(), request);
        int numTracks = -1;
        int numSkipped = -1;
        QString error;
        QObject::connect(&job,
                &LibraryExportJob::completed,
                trackCollectionManager(),
                [&](int tracks, int, int, int skipped) {
                    numTracks = tracks;
                    numSkipped = skipped;
                });
        QObject::connect(&job,
                &LibraryExportJob::failed,
                trackCollectionManager(),
                [&](const QString& message) { error = message; });
        QEventLoop loop;
        QObject::connect(&job, &QThread::finished, &loop, &QEventLoop::quit);
        job.start();
        loop.exec();
        ASSERT_TRUE(job.wait());
        EXPECT_EQ(QString(), error);
        EXPECT_EQ(1, numTracks);
        EXPECT_EQ(0, numSkipped);
    }
};

TEST_F(RekordboxExportJobTest, ExportPlaylistAndCrate) {
    const QTemporaryDir device;
    const auto pTrack = getOrAddTrackByLocation(
            getTestDir().filePath(QStringLiteral("sine-30.wav")));
    ASSERT_TRUE(pTrack);
    pTrack->setTitle(QStringLiteral("Sine"));
    pTrack->setArtist(QStringLiteral("Mixxx"));
    pTrack->setRating(4);
    pTrack->createAndAddCue(CueType::HotCue,
            2,
            audio::FramePos(44100),
            audio::kInvalidFramePos,
            RgbColor(0xE62828));
    ASSERT_TRUE(pTrack->trySetBeats(Beats::fromConstTempo(
            pTrack->getSampleRate(), audio::FramePos(0), Bpm(120))));
    trackCollectionManager()->saveTrack(pTrack);

    RekordboxExportRequest request;
    request.path = device.path();
    const int playlistId = internalCollection()->getPlaylistDAO().createPlaylist(
            QStringLiteral("My Set"));
    internalCollection()->getPlaylistDAO().appendTrackToPlaylist(pTrack->getId(), playlistId);
    request.playlistIdsToExport.insert(playlistId);
    Crate crate;
    crate.setName(QStringLiteral("My Crate"));
    CrateId crateId;
    ASSERT_TRUE(internalCollection()->insertCrate(crate, &crateId));
    ASSERT_TRUE(internalCollection()->addCrateTracks(crateId, {pTrack->getId()}));
    request.crateIdsToExport.insert(crateId);

    runJob(request);

    const auto library = rekordbox::readPdb(
            readFile(device.filePath(kPdbPath)), device.path());
    ASSERT_EQ(1u, library.tracks.size());
    const auto& track = library.tracks[0];
    EXPECT_EQ(QStringLiteral("Sine"), track.title);
    EXPECT_EQ(QStringLiteral("Mixxx"), track.artist);
    EXPECT_EQ(4, track.rating);
    EXPECT_EQ(120, track.bpm);
    EXPECT_EQ(QFileInfo(pTrack->getLocation()).size(), QFileInfo(track.location).size());

    ASSERT_EQ(3u, library.playlists.size());
    EXPECT_EQ(QStringLiteral("My Set"), library.playlists[0].name);
    EXPECT_EQ(std::vector<qint64>{track.id}, library.playlists[0].trackIds);
    EXPECT_TRUE(library.playlists[1].isFolder);
    EXPECT_EQ(QStringLiteral("My Crate"), library.playlists[2].name);
    EXPECT_EQ(library.playlists[1].id, library.playlists[2].parentId);
    EXPECT_EQ(std::vector<qint64>{track.id}, library.playlists[2].trackIds);

    const auto analysis = rekordbox::readAnlzFiles(track.analyzePath);
    ASSERT_GE(analysis.beatMillis.size(), 60u);
    EXPECT_EQ(0, analysis.beatMillis[0]);
    EXPECT_EQ(29500, analysis.beatMillis[59]);
    ASSERT_FALSE(analysis.cues.empty());
    EXPECT_EQ(2, analysis.cues[0].hotCueIndex);
    EXPECT_NEAR(44100 * 1000.0 / pTrack->getSampleRate(), analysis.cues[0].startMillis, 1);
}

TEST_F(RekordboxExportJobTest, ExportXml) {
    const QTemporaryDir directory;
    const auto pTrack = getOrAddTrackByLocation(
            getTestDir().filePath(QStringLiteral("sine-30.wav")));
    ASSERT_TRUE(pTrack);
    pTrack->setMainCuePosition(audio::FramePos(44100));
    ASSERT_TRUE(pTrack->trySetBeats(Beats::fromConstTempo(
            pTrack->getSampleRate(), audio::FramePos(0), Bpm(120))));
    trackCollectionManager()->saveTrack(pTrack);

    RekordboxExportRequest request;
    request.format = RekordboxExportRequest::Format::Xml;
    request.path = directory.filePath(QStringLiteral("rekordbox.xml"));
    const int playlistId = internalCollection()->getPlaylistDAO().createPlaylist(
            QStringLiteral("My Set"));
    internalCollection()->getPlaylistDAO().appendTrackToPlaylist(pTrack->getId(), playlistId);
    request.playlistIdsToExport.insert(playlistId);
    runJob(request);

    QFile file(request.path);
    ASSERT_TRUE(file.open(QIODevice::ReadOnly));
    const auto library = rekordbox::readXml(&file);
    ASSERT_EQ(1u, library.tracks.size());
    const auto& track = library.tracks[0];
    EXPECT_EQ(pTrack->getLocation(), track.location);
    ASSERT_TRUE(track.analysis);
    ASSERT_EQ(1u, track.analysis->tempoMarkers.size());
    EXPECT_EQ(120, track.analysis->tempoMarkers[0].bpm);
    ASSERT_EQ(1u, track.analysis->cues.size());
    EXPECT_EQ(1000, track.analysis->cues[0].startMillis);
    ASSERT_EQ(1u, library.playlists.size());
    EXPECT_EQ(QStringLiteral("My Set"), library.playlists[0].name);
    EXPECT_EQ(std::vector<qint64>{track.id}, library.playlists[0].trackIds);
}

} // namespace
