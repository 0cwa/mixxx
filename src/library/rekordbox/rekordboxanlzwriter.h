#pragma once

#include <QByteArray>
#include <QString>
#include <vector>

#include "library/rekordbox/rekordboxlibrary.h"

namespace mixxx {
namespace rekordbox {

struct GridBeat {
    double millis;
    /// 1 to 4, with 1 being the downbeat
    int numberInBar;
    double bpm;
};

/// The peaks in one column of the waveform, 0 to 255.
struct WaveformColumn {
    quint8 low = 0;
    quint8 mid = 0;
    quint8 high = 0;
    quint8 all = 0;
};

constexpr int kWaveformColumnsPerSecond = 150;

struct AnlzFiles {
    /// Read by all players.
    QByteArray dat;
    /// Colors and more hot cues for nxs2 and later players.
    QByteArray ext;
    /// The 3-band waveforms of the CDJ-3000 and later players.
    QByteArray twoEx;
};

/// Encodes the analysis files that players load together with a track.
/// audioPath is relative to the device, starting with a slash.
AnlzFiles writeAnlz(const QString& audioPath,
        const std::vector<GridBeat>& beats,
        const std::vector<Cue>& cues,
        const std::vector<WaveformColumn>& waveform);

} // namespace rekordbox
} // namespace mixxx
