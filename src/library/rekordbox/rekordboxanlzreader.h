#pragma once

#include <QByteArray>
#include <QString>

#include "library/rekordbox/rekordboxlibrary.h"

namespace mixxx {
namespace rekordbox {

/// Decodes the beat grid and the cues from the contents of the ANLZ files
/// that belong to a track.
///
/// The .DAT file holds the beat grid, the memory cues and the first three hot
/// cues. The optional .EXT file, written for nxs2 and later players, repeats
/// the cues with labels and colors and adds the remaining hot cues.
///
/// Throws an exception derived from std::exception if the data is malformed.
Analysis readAnlz(const QByteArray& datFile, const QByteArray& extFile);

/// Reads the ANLZ .DAT file at the given path and its .EXT companion. Missing
/// or malformed files are skipped.
Analysis readAnlzFiles(const QString& datPath);

} // namespace rekordbox
} // namespace mixxx
