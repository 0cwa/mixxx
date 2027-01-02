#pragma once

#include <QDate>
#include <QString>
#include <QtGlobal>
#include <optional>
#include <vector>

#include "util/color/rgbcolor.h"

/// Plain records shared by all rekordbox readers. Positions are kept in the
/// milliseconds rekordbox stores, because converting them to frames requires
/// the sample rate and decoder delay of the audio file.
namespace mixxx {
namespace rekordbox {

struct Cue {
    /// Hot cue slot starting at 0 for "A", or nullopt for a memory cue.
    std::optional<int> hotCueIndex;
    double startMillis = 0;
    /// Only set for loops.
    std::optional<double> endMillis;
    /// The player starts this loop by itself when it is reached.
    bool isActiveLoop = false;
    QString label;
    RgbColor::optional_t color;
};

/// Start of a section with constant tempo.
struct TempoMarker {
    double startMillis = 0;
    double bpm = 0;
    /// 1 to 4, with 1 being the downbeat
    int numberInBar = 1;
};

/// Performance data that rekordbox attaches to a track.
struct Analysis {
    /// Position of every beat in ascending order.
    std::vector<double> beatMillis;
    /// Describes the beats instead of beatMillis, in ascending order.
    std::vector<TempoMarker> tempoMarkers;
    std::vector<Cue> cues;
};

struct Track {
    qint64 id = 0;
    QString title;
    QString artist;
    QString album;
    QString genre;
    QString comment;
    QString key;
    int year = 0;
    int trackNumber = 0;
    int durationSeconds = 0;
    int bitrate = 0;
    /// The following are only used for exporting
    int sampleRate = 0;
    int bitDepth = 16;
    qint64 fileSize = 0;
    int playCount = 0;
    QDate dateAdded;
    /// 0 to 5 stars
    int rating = 0;
    double bpm = 0;
    RgbColor::optional_t color;
    /// Absolute path of the audio file.
    QString location;
    /// Absolute path of the ANLZ .DAT file. Empty if there is none.
    QString analyzePath;
    /// Takes precedence over the file at analyzePath, which is only used for
    /// the beats if they are missing here.
    std::optional<Analysis> analysis;
};

struct Playlist {
    qint64 id = 0;
    /// 0 for playlists on the top level
    qint64 parentId = 0;
    qint64 sortOrder = 0;
    bool isFolder = false;
    QString name;
    /// Ids of the tracks in playlist order. A track may appear repeatedly.
    std::vector<qint64> trackIds;
};

struct Library {
    std::vector<Track> tracks;
    std::vector<Playlist> playlists;
};

/// One of the 8 colors that can be assigned to tracks and memory cues.
RgbColor::optional_t colorFromId(int colorId);

constexpr int kMaxHotCueColorIndex = 64;

/// One of the colors that can be assigned to hot cues. The index is stored
/// next to the actual color on devices, and instead of it in master.db.
RgbColor::optional_t hotCueColorFromIndex(int index);

} // namespace rekordbox
} // namespace mixxx
