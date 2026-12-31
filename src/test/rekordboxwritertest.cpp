#include <gtest/gtest.h>

#include <QtEndian>

#include "library/rekordbox/rekordboxanlzreader.h"
#include "library/rekordbox/rekordboxanlzwriter.h"
#include "library/rekordbox/rekordboxexport.h"
#include "library/rekordbox/rekordboxpdbreader.h"
#include "library/rekordbox/rekordboxpdbwriter.h"

using namespace mixxx;

namespace {

rekordbox::Track makeTrack(qint64 id) {
    rekordbox::Track track;
    track.id = id;
    track.title = QStringLiteral("Title %1").arg(id);
    track.artist = QStringLiteral("Artist %1").arg(id % 50);
    track.album = QStringLiteral("Album %1").arg(id % 70);
    track.location = QStringLiteral("/Contents/Artist/Album/%1.mp3").arg(id);
    track.analyzePath = QStringLiteral("/PIONEER/USBANLZ/P000/%1/ANLZ0000.DAT").arg(id);
    return track;
}

TEST(RekordboxPdbWriterTest, RoundTrip) {
    rekordbox::Library library;
    auto track = makeTrack(7);
    track.title = QString::fromUtf8("Café 東京 🎵");
    track.artist = QStringLiteral("Someone");
    track.album = QString(200, QChar('a')); // long ASCII string
    track.genre = QStringLiteral("House");
    track.comment = QString(1000, QChar(0xe9)); // too long
    track.key = QStringLiteral("F#m");
    track.year = 2021;
    track.trackNumber = 12;
    track.durationSeconds = 321;
    track.bitrate = 320;
    track.rating = 4;
    track.bpm = 128.53;
    track.color = rekordbox::colorFromId(5);
    library.tracks = {track, makeTrack(8)};

    rekordbox::Playlist folder;
    folder.id = 1;
    folder.isFolder = true;
    folder.name = QStringLiteral("Folder");
    rekordbox::Playlist playlist;
    playlist.id = 2;
    playlist.parentId = 1;
    playlist.sortOrder = 3;
    playlist.name = QString::fromUtf8("Плейлист");
    playlist.trackIds = {8, 7, 8};
    library.playlists = {folder, playlist};

    const auto result = rekordbox::readPdb(rekordbox::writePdb(library), QStringLiteral("/stick"));
    ASSERT_EQ(2u, result.tracks.size());
    const auto& read = result.tracks[0];
    EXPECT_EQ(track.id, read.id);
    EXPECT_EQ(track.title, read.title);
    EXPECT_EQ(track.artist, read.artist);
    EXPECT_EQ(track.album, read.album);
    EXPECT_EQ(track.genre, read.genre);
    EXPECT_EQ(track.comment.left(255), read.comment);
    EXPECT_EQ(track.key, read.key);
    EXPECT_EQ(track.year, read.year);
    EXPECT_EQ(track.trackNumber, read.trackNumber);
    EXPECT_EQ(track.durationSeconds, read.durationSeconds);
    EXPECT_EQ(track.bitrate, read.bitrate);
    EXPECT_EQ(track.rating, read.rating);
    EXPECT_DOUBLE_EQ(track.bpm, read.bpm);
    EXPECT_EQ(track.color, read.color);
    EXPECT_EQ(QStringLiteral("/stick") + track.location, read.location);
    EXPECT_EQ(QStringLiteral("/stick") + track.analyzePath, read.analyzePath);

    ASSERT_EQ(2u, result.playlists.size());
    EXPECT_TRUE(result.playlists[0].isFolder);
    EXPECT_EQ(1, result.playlists[1].parentId);
    EXPECT_EQ(3, result.playlists[1].sortOrder);
    EXPECT_EQ(playlist.name, result.playlists[1].name);
    EXPECT_EQ(playlist.trackIds, result.playlists[1].trackIds);
}

TEST(RekordboxPdbWriterTest, ManyPages) {
    rekordbox::Library library;
    rekordbox::Playlist playlist;
    playlist.id = 1;
    for (qint64 id = 1; id <= 3000; ++id) {
        library.tracks.push_back(makeTrack(id));
        playlist.trackIds.push_back(3001 - id);
    }
    library.playlists = {playlist};

    const auto bytes = rekordbox::writePdb(library);
    EXPECT_EQ(0, bytes.size() % 4096);
    const auto result = rekordbox::readPdb(bytes, QString());
    ASSERT_EQ(library.tracks.size(), result.tracks.size());
    for (std::size_t i = 0; i < library.tracks.size(); ++i) {
        ASSERT_EQ(library.tracks[i].id, result.tracks[i].id);
        ASSERT_EQ(library.tracks[i].title, result.tracks[i].title);
        ASSERT_EQ(library.tracks[i].artist, result.tracks[i].artist);
        ASSERT_EQ(library.tracks[i].album, result.tracks[i].album);
    }
    ASSERT_EQ(1u, result.playlists.size());
    EXPECT_EQ(playlist.trackIds, result.playlists[0].trackIds);
}

TEST(RekordboxPdbWriterTest, EmptyLibrary) {
    const auto result = rekordbox::readPdb(rekordbox::writePdb({}), QString());
    EXPECT_TRUE(result.tracks.empty());
    EXPECT_TRUE(result.playlists.empty());
}

TEST(RekordboxAnlzWriterTest, RoundTrip) {
    rekordbox::Cue memoryCue;
    memoryCue.startMillis = 500;
    memoryCue.label = QStringLiteral("Intro");
    memoryCue.color = rekordbox::colorFromId(3);
    rekordbox::Cue hotCue;
    hotCue.hotCueIndex = 0;
    hotCue.startMillis = 1000;
    hotCue.label = QString::fromUtf8("Дроп");
    hotCue.color = rekordbox::hotCueColorFromIndex(22);
    rekordbox::Cue loop;
    loop.hotCueIndex = 5;
    loop.startMillis = 2000;
    loop.endMillis = 4000;
    rekordbox::Cue activeLoop;
    activeLoop.startMillis = 5000.6;
    activeLoop.endMillis = 6000.4;
    activeLoop.isActiveLoop = true;
    rekordbox::Cue tooManyCues = hotCue;
    tooManyCues.hotCueIndex = 16;

    const auto files = rekordbox::writeAnlz(QStringLiteral("/Contents/a.mp3"),
            {{100, 4, 120}, {600, 1, 120}, {1100, 2, 120}},
            {memoryCue, hotCue, loop, activeLoop, tooManyCues},
            std::vector<rekordbox::WaveformColumn>(1500, {200, 100, 50, 220}));

    const auto analysis = rekordbox::readAnlz(files.dat, files.ext);
    EXPECT_EQ((std::vector<double>{100, 600, 1100}), analysis.beatMillis);
    ASSERT_EQ(4u, analysis.cues.size());
    EXPECT_EQ(hotCue.hotCueIndex, analysis.cues[0].hotCueIndex);
    EXPECT_EQ(hotCue.startMillis, analysis.cues[0].startMillis);
    EXPECT_EQ(hotCue.label, analysis.cues[0].label);
    EXPECT_EQ(hotCue.color, analysis.cues[0].color);
    EXPECT_FALSE(analysis.cues[0].endMillis);
    EXPECT_EQ(loop.hotCueIndex, analysis.cues[1].hotCueIndex);
    EXPECT_EQ(loop.endMillis, analysis.cues[1].endMillis);
    EXPECT_FALSE(analysis.cues[2].hotCueIndex);
    EXPECT_EQ(memoryCue.label, analysis.cues[2].label);
    EXPECT_EQ(memoryCue.color, analysis.cues[2].color);

    EXPECT_FALSE(analysis.cues[1].isActiveLoop);
    EXPECT_TRUE(analysis.cues[3].isActiveLoop);

    // Players that don't know the .EXT file only support the first hot cues
    EXPECT_EQ(3u, rekordbox::readAnlz(files.dat, {}).cues.size());
}

TEST(RekordboxAnlzWriterTest, ExtendedCueMatchesRekordbox) {
    rekordbox::Cue cue;
    cue.hotCueIndex = 0;
    cue.startMillis = 83032;
    cue.color = rekordbox::hotCueColorFromIndex(46);
    const auto files = rekordbox::writeAnlz(QStringLiteral("/a.mp3"), {}, {cue}, {});
    // Taken from a file written by rekordbox
    const QByteArray expected = QByteArray::fromHex(
                                        "50435032000000100000005800000001010003e8"
                                        "00014458ffffffff000100000000000000000000"
                                        "000000002eff005c") +
            QByteArray(40, '\0');
    EXPECT_TRUE(files.ext.contains(expected));
}

TEST(RekordboxAnlzWriterTest, EmptyTrack) {
    const auto files = rekordbox::writeAnlz(QStringLiteral("/a.mp3"), {}, {}, {});
    const auto analysis = rekordbox::readAnlz(files.dat, files.ext);
    EXPECT_TRUE(analysis.beatMillis.empty());
    EXPECT_TRUE(analysis.cues.empty());
    for (const auto& file : {files.dat, files.ext, files.twoEx}) {
        EXPECT_EQ(static_cast<quint32>(file.size()),
                qFromBigEndian<quint32>(file.constData() + 8));
    }
}

TEST(RekordboxExportTest, AnalysisDirectory) {
    // Taken from a device prepared by rekordbox
    EXPECT_EQ(QStringLiteral("/PIONEER/USBANLZ/P002/0002583E"),
            rekordbox::analysisDirectory(
                    QStringLiteral("/Contents/Hosanna, Westend/Drum Death - Extended Mix/"
                                   "20130688_drum_death_(extended_mix).mp3")));
}

TEST(RekordboxExportTest, FatNames) {
    EXPECT_EQ(QStringLiteral("AC_DC"), rekordbox::toFatName(QStringLiteral("AC/DC"), 48));
    EXPECT_EQ(QStringLiteral("What_"), rekordbox::toFatName(QStringLiteral("What?"), 48));
    EXPECT_EQ(QStringLiteral("etc"), rekordbox::toFatName(QStringLiteral("etc..."), 48));
    EXPECT_EQ(QStringLiteral("_con.mp3"), rekordbox::toFatName(QStringLiteral("con.mp3"), 48));
    EXPECT_EQ(QStringLiteral("Unknown"), rekordbox::toFatName(QStringLiteral(" ."), 48));
    EXPECT_EQ(QStringLiteral("aaaa.mp3"),
            rekordbox::toFatName(QString(20, QChar('a')) + QStringLiteral(".mp3"), 8));
}

TEST(RekordboxExportTest, Colors) {
    for (int id = 0; id <= 8; ++id) {
        EXPECT_EQ(id, rekordbox::colorToId(rekordbox::colorFromId(id)));
    }
    EXPECT_EQ(2, rekordbox::colorToId(RgbColor::optional(0xF01010)));
    EXPECT_EQ(22, rekordbox::hotCueColorToIndex(rekordbox::hotCueColorFromIndex(22)));
}

} // namespace
